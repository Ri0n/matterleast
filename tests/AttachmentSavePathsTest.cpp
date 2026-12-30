#include <QtTest>

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QStandardPaths>

#include "chat-area/post/attachments/AttachmentSavePaths.h"
#include "backend/AttachmentDownloadIndex.h"
#include "options/DownloadLocation.h"
#include <QCryptographicHash>
#include <QSqlQuery>
#include <QUuid>

using namespace Mattermost;

class AttachmentSavePathsTest : public QObject
{
    Q_OBJECT

private slots:
    void preventsPathTraversalAndWindowsDeviceNames()
    {
        using AttachmentSavePaths::safeName;
        QCOMPARE(safeName(QStringLiteral("../../report.pdf")),
                 QStringLiteral("report.pdf"));
        QCOMPARE(safeName(QStringLiteral("folder\\secrets.txt")),
                 QStringLiteral("secrets.txt"));
        QCOMPARE(safeName(QStringLiteral("a:b?c*.txt")),
                 QStringLiteral("a_b_c_.txt"));
        QCOMPARE(safeName(QStringLiteral("CON.txt")),
                 QStringLiteral("_CON.txt"));
        QCOMPARE(safeName(QStringLiteral("LPT1")),
                 QStringLiteral("_LPT1"));
        QCOMPARE(safeName(QStringLiteral("  .  ")),
                 QStringLiteral("attachment"));
        QCOMPARE(safeName(QStringLiteral("image.png")),
                 QStringLiteral("image.png"));
    }

    void managedDownloadsSurviveRestartAndNeverGuessIdentity()
    {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const QString database = root.filePath(QStringLiteral("index.sqlite3"));
        const QString directory = root.filePath(QStringLiteral("downloads"));
        const QString a = AttachmentDownloadIndex::scope(QStringLiteral("https://a.example.invalid/"), QStringLiteral("user-a"));
        const QString b = AttachmentDownloadIndex::scope(QStringLiteral("https://b.example.invalid/"), QStringLiteral("user-a"));
        const QString id = QStringLiteral("file-a");
        QString path;
        QString error;
        const QByteArray bytes("test");
        const QByteArray digest = QCryptographicHash::hash(bytes, QCryptographicHash::Sha256);
        {
            AttachmentDownloadIndex index(database);
            auto first = index.reserve(directory, QStringLiteral("../report.txt"), 4, 8, error);
            QVERIFY2(first, qPrintable(error));
            auto second = index.reserve(directory, QStringLiteral("report.txt"), 4, 8, error);
            QVERIFY2(second, qPrintable(error));
            QCOMPARE(QFileInfo(first->destination).fileName(), QStringLiteral("report.txt"));
            QCOMPARE(QFileInfo(second->destination).fileName(), QStringLiteral("report (1).txt"));
            QVERIFY(!index.reserve(directory, QStringLiteral("third.txt"), 1, 8, error));
            second.reset();
            QSaveFile output(first->staging.filePath(QStringLiteral("payload")));
            QVERIFY(output.open(QIODevice::WriteOnly));
            QCOMPARE(output.write(bytes), qint64(4));
            QVERIFY(output.commit());
            path = index.publish(first, a, id, QStringLiteral("report.txt"), digest, error);
            QVERIFY2(!path.isEmpty(), qPrintable(error));
            first.reset();
            QCOMPARE(index.managedBytes(), qint64(4));
            QCOMPARE(index.lookup(a, id, 4), path);
            QVERIFY(index.lookup(b, id, 4).isEmpty());
            QVERIFY(index.lookup(a, QStringLiteral("unrelated"), 4).isEmpty());
        }
        {
            AttachmentDownloadIndex index(database);
            QCOMPARE(index.lookup(a, id, 4), path);
            QVERIFY(index.lookup(b, id, 4).isEmpty());
            QCOMPARE(index.managedBytes(), qint64(4));
            auto duplicate = index.reserve(directory, QStringLiteral("report.txt"), 4, 8, error);
            QVERIFY2(duplicate, qPrintable(error));
            QFile output(duplicate->staging.filePath(QStringLiteral("payload")));
            QVERIFY(output.open(QIODevice::WriteOnly));
            QCOMPARE(output.write(bytes), qint64(4));
            output.close();
            QCOMPARE(index.publish(duplicate, a, QStringLiteral("file-b"),
                                   QStringLiteral("report.txt"), digest, error), path);
            duplicate.reset();
            QCOMPARE(index.managedBytes(), qint64(4));
            QCOMPARE(index.managedPaths(), QStringList{path});
            const QString exportPath = root.filePath(QStringLiteral("explicit.txt"));
            QFile exported(exportPath);
            QVERIFY(exported.open(QIODevice::WriteOnly));
            QCOMPARE(exported.write("export"), qint64(6));
            exported.close();
            QVERIFY(index.recordExport(a, QStringLiteral("file-export"), exportPath));
            QCOMPARE(index.lookup(a, QStringLiteral("file-export"), 6), exportPath);
            QCOMPARE(index.managedBytes(), qint64(4));
            QCOMPARE(index.managedPaths(), QStringList{path});
            // An unrelated same-name/same-size file is never adopted or replaced.
            auto collision = index.reserve(directory, QStringLiteral("report.txt"), 4, 8, error);
            QVERIFY(collision);
            QFile external(collision->destination);
            QVERIFY(external.open(QIODevice::WriteOnly));
            QCOMPARE(external.write("user"), qint64(4));
            external.close();
            QFile staged(collision->staging.filePath(QStringLiteral("payload")));
            QVERIFY(staged.open(QIODevice::WriteOnly));
            QCOMPARE(staged.write("data"), qint64(4));
            staged.close();
            QVERIFY(index.publish(collision, a, QStringLiteral("file-c"), QStringLiteral("report.txt"),
                                  QCryptographicHash::hash("data", QCryptographicHash::Sha256), error).isEmpty());
            QVERIFY(external.open(QIODevice::ReadOnly));
            QCOMPARE(external.readAll(), QByteArray("user"));
            external.close();
            QFile changed(path);
            QVERIFY(changed.open(QIODevice::WriteOnly | QIODevice::Truncate));
            QCOMPARE(changed.write("different"), qint64(9));
            changed.close();
            QVERIFY(index.lookup(a, id, 4).isEmpty());
            QCOMPARE(index.managedBytes(), qint64(9));
            QVERIFY(QFile::remove(path));
            QVERIFY(index.lookup(a, id, 4).isEmpty());
            QCOMPARE(index.managedBytes(), qint64(0));
        }
        QVERIFY(defaultDownloadLocation().endsWith(QStringLiteral("/Matterleast")));
    }

    void interruptedPublicationRequiresMatchingContent_data()
    {
        QTest::addColumn<bool>("replaced");
        QTest::addColumn<bool>("beforeRename");
        QTest::newRow("original") << false << false;
        QTest::newRow("same-size-replacement") << true << false;
        QTest::newRow("identical-competing-file") << false << true;
    }

    void interruptedPublicationRequiresMatchingContent()
    {
        QFETCH(bool, replaced);
        QFETCH(bool, beforeRename);
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const QString database = root.filePath("index.sqlite3");
        const QString connection = QUuid::createUuid().toString();
        const QString scope = AttachmentDownloadIndex::scope("https://a.example.invalid", "user-a");
        const QString other = AttachmentDownloadIndex::scope("https://a.example.invalid", "user-b");
        const QString id = QStringLiteral("file-a");
        const QString name = QStringLiteral("report.txt");
        const QByteArray digest = QCryptographicHash::hash("test", QCryptographicHash::Sha256);
        QString path;
        {
            auto db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connection);
            db.setDatabaseName(database);
            QVERIFY(db.open());
            QSqlQuery query(db);
            {
                AttachmentDownloadIndex index(database);
                QString error;
                auto job = index.reserve(root.path(), name, 4, 4, error);
                QVERIFY2(job, qPrintable(error));
                path = job->destination;
                QFile staged(job->staging.filePath("payload"));
                QVERIFY(staged.open(QIODevice::WriteOnly));
                QCOMPARE(staged.write("test"), qint64(4));
                staged.close();
                QVERIFY(query.exec("CREATE TRIGGER reject_managed BEFORE INSERT ON downloads "
                                   "WHEN NEW.managed=1 BEGIN SELECT RAISE(ABORT,'test'); END"));
                QVERIFY(index.publish(job, scope, id, name, digest, error).isEmpty());
                QVERIFY(!error.isEmpty());
                job.reset();
                QVERIFY(QFile::exists(path));
                // Recreate the earlier crash boundary with both the staged
                // payload and an identical unrelated destination present.
                if (beforeRename)
                    QVERIFY(QFile::copy(path, staged.fileName()));
            }
            QVERIFY(query.exec("DROP TRIGGER reject_managed"));
        }
        QSqlDatabase::removeDatabase(connection);

        const QString unrelated = root.filePath("other.txt");
        QVERIFY(QFile::copy(path, unrelated));
        QFile visible(path);
        if (replaced) {
            QVERIFY(visible.open(QIODevice::WriteOnly | QIODevice::Truncate));
            QCOMPARE(visible.write("user"), qint64(4));
            visible.close();
        }
        if (beforeRename) {
            AttachmentDownloadIndex index(database);
            QCOMPARE(index.managedBytes(), qint64(0));
            QVERIFY(index.managedPaths().isEmpty());
        } else {
            AttachmentDownloadIndex index(database);
            QVERIFY(index.lookup(scope, id, 4).isEmpty());
            int notified = 0;
            QVERIFY(!index.awaitRecovery(other, id, [&] { ++notified; }));
            QVERIFY(index.awaitRecovery(scope, id, [&] { ++notified; }));
            QCOMPARE(index.managedBytes(), qint64(4));
            QString error;
            QVERIFY(!index.reserve(root.path(), name, 1, 4, error));
            QTRY_COMPARE(notified, 1);
            QVERIFY(!index.awaitRecovery(scope, id, [&] { ++notified; }));
            QCOMPARE(index.lookup(scope, id, 4), replaced ? QString() : path);
            QVERIFY(index.lookup(other, id, 4).isEmpty());
            QCOMPARE(index.managedBytes(), replaced ? qint64(0) : qint64(4));
        }
        AttachmentDownloadIndex restarted(database);
        QCOMPARE(restarted.lookup(scope, id, 4), replaced || beforeRename ? QString() : path);
        QCOMPARE(restarted.managedBytes(), replaced || beforeRename ? qint64(0) : qint64(4));
        QVERIFY(QFile::exists(unrelated));
        QVERIFY(visible.open(QIODevice::ReadOnly));
        QCOMPARE(visible.readAll(), replaced ? QByteArray("user") : QByteArray("test"));
    }

    void interruptedStagingRecoveryIsJournalScoped()
    {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const QString database = root.filePath(QStringLiteral("index.sqlite3"));
        const QString directory = root.filePath(QStringLiteral("downloads"));
        QVERIFY(QDir().mkpath(directory));
        const QString interrupted = QDir(directory).filePath(QStringLiteral(".matterleast-part-Ab12Cd"));
        const QString unrelated = QDir(directory).filePath(QStringLiteral(".matterleast-part-Xy34Zz"));
        QVERIFY(QDir().mkpath(interrupted));
        QVERIFY(QDir().mkpath(unrelated));
        for (const auto& folder : {interrupted, unrelated}) {
            QFile payload(QDir(folder).filePath(QStringLiteral("payload")));
            QVERIFY(payload.open(QIODevice::WriteOnly));
            QCOMPARE(payload.write("partial"), qint64(7));
        }
        {
            AttachmentDownloadIndex index(database);
            QCOMPARE(index.managedBytes(), qint64(0));
        }
        // Simulate the durable journal left behind by a process crash.
        const QString connection = QUuid::createUuid().toString();
        {
            auto db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connection);
            db.setDatabaseName(database);
            QVERIFY(db.open());
            QSqlQuery query(db);
            query.prepare(QStringLiteral("INSERT INTO download_staging(path,root) VALUES(?,?)"));
            query.addBindValue(QFileInfo(interrupted).canonicalFilePath());
            query.addBindValue(QFileInfo(directory).canonicalFilePath());
            QVERIFY(query.exec());
        }
        QSqlDatabase::removeDatabase(connection);
        {
            AttachmentDownloadIndex writer(database);
            AttachmentDownloadIndex other(database);
            QString error;
            auto job = writer.reserve(directory, QStringLiteral("file.txt"), 4, 8, error);
            QVERIFY2(job, qPrintable(error));
            QVERIFY(!QFileInfo::exists(interrupted));
            QVERIFY(QFileInfo::exists(unrelated));
            QVERIFY(!other.reserve(directory, QStringLiteral("other.txt"), 4, 8, error));
            const QString live = job->staging.path();
            QVERIFY(QFileInfo::exists(live));
            job.reset();
            QVERIFY(!QFileInfo::exists(live));
            QVERIFY(QFileInfo::exists(unrelated));
        }
        AttachmentDownloadIndex next(database);
        QString error;
        QVERIFY(next.reserve(directory, QStringLiteral("next.txt"), 4, 8, error));
        QVERIFY(QFileInfo::exists(unrelated));
    }

    void providerReferencesAreScopedAndCountedWithoutFakePaths_data()
    {
        QTest::addColumn<QString>("folder");
        QTest::addColumn<QString>("uri");
        QTest::newRow("document-tree")
            << QStringLiteral("content://example.invalid/tree/a")
            << QStringLiteral("content://example.invalid/tree/a/document/a");
        // A MediaStore-style collection has flat row IDs, not tree documents.
        QTest::newRow("downloads-collection")
            << QStringLiteral("content://example.invalid/primary/downloads")
            << QStringLiteral("content://example.invalid/primary/downloads/42");
    }

    void providerReferencesAreScopedAndCountedWithoutFakePaths()
    {
        QFETCH(QString, folder);
        QFETCH(QString, uri);
        QTemporaryDir root;
        const QString database = root.filePath(QStringLiteral("index.sqlite3"));
        const QString scope = QStringLiteral("synthetic-scope");
        const QString fileId = QStringLiteral("file-a");
        const QByteArray hash = QCryptographicHash::hash("test", QCryptographicHash::Sha256);
        QString error;
        {
            AttachmentDownloadIndex index(database);
            auto reservation = index.reserveProvider(scope, fileId, folder, 4, 6, error);
            QVERIFY2(reservation, qPrintable(error));
            QVERIFY(!index.reserveProvider(scope, fileId, folder, 4, 8, error));
            QVERIFY(!index.reserve(root.filePath("downloads"), QStringLiteral("file.txt"), 3, 6, error));
            QVERIFY(!index.recordProvider(reservation, scope, QStringLiteral("other"), folder, {uri, hash, 4}));
            QVERIFY(index.recordProvider(reservation, scope, fileId, folder, {uri, hash, 4}));
            reservation.reset();
            QCOMPARE(index.managedBytes(), qint64(4));
            QVERIFY(index.managedPaths().isEmpty());
            QVERIFY(index.lookup(scope, fileId, 4).isEmpty());
        }
        {
            AttachmentDownloadIndex index(database);
            const auto documents = index.providerDocuments(scope, fileId, folder, 4);
            QCOMPARE(documents.size(), 1);
            QCOMPARE(documents.first().uri, uri);
            QCOMPARE(documents.first().digest, hash);
            QVERIFY(index.providerDocuments(QStringLiteral("other-scope"), fileId, folder, 4).isEmpty());
            const QString otherFolder = folder + QStringLiteral("/other");
            QVERIFY(index.providerDocuments(scope, fileId, otherFolder, 4).isEmpty());
            QVERIFY(index.providerDocuments(scope, fileId, folder, 5).isEmpty());
            // Changing destination does not reset the global managed budget.
            QVERIFY(!index.reserveProvider(scope, fileId, otherFolder, 4, 6, error));
            QVERIFY(!index.reserveProvider(scope, QStringLiteral("file-b"), folder, 3, 6, error));
            bool ok = false;
            const QString otherUri = otherFolder + QStringLiteral("/42");
            auto job = index.reserveProvider(scope, fileId, otherFolder, 4, 8, error);
            QVERIFY(job);
            QVERIFY(index.recordProvider(job, scope, fileId, otherFolder, {otherUri, hash, 4}));
            job.reset();
            const auto snapshots = index.providerSnapshots(ok);
            QVERIFY(ok);
            QCOMPARE(snapshots.size(), 2);
            QVERIFY(snapshots.value(folder).contains(uri));
            QVERIFY(snapshots.value(otherFolder).contains(otherUri));
            // No complete listing for the old destination. A replacement
            // admitted during the new destination's listing must survive.
            job = index.reserveProvider(scope, fileId, otherFolder, 4, 12, error);
            QVERIFY(job);
            QVERIFY(index.recordProvider(job, scope, fileId, otherFolder, {otherUri, hash, 4}));
            job.reset();
            QVERIFY(index.reconcileProvider(otherFolder, snapshots.value(otherFolder), {}, error));
            QCOMPARE(index.managedBytes(), qint64(8));
            const auto refreshed = index.providerSnapshots(ok);
            QVERIFY(ok);
            QVERIFY(index.reconcileProvider(otherFolder, refreshed.value(otherFolder), {}, error));
            QVERIFY(index.reconcileProvider(folder, refreshed.value(folder), {uri}, error));
            QCOMPARE(index.managedBytes(), qint64(4));
            QVERIFY(index.reconcileProvider(folder, refreshed.value(folder), {}, error));
            QCOMPARE(index.managedBytes(), qint64(0));
            QVERIFY(index.providerDocuments(scope, fileId, folder, 4).isEmpty());
            QVERIFY(index.reserveProvider(scope, QStringLiteral("file-b"), folder, 3, 6, error));
        }
    }

    void applicationIndexClosesBeforeQtSqlShutdown()
    {
        QStandardPaths::setTestModeEnabled(true);
        auto& index = AttachmentDownloadIndex::instance();
        bool ok = false;
        index.managedPaths(&ok);
        QVERIFY(ok);
        // Leave the application-owned singleton open deliberately. This
        // fixture uses qExec, not app.exec(), so aboutToQuit is insufficient.
        // CTest also checks successful process exit after all slots finish.
        connect(&index, &QObject::destroyed, [](QObject*) {
            if (!QCoreApplication::instance())
                qFatal("Attachment index destroyed after QCoreApplication");
        });
    }

    void duplicateNamesNeverOverwrite()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        QDir folder(temp.path());

        QFile original(folder.filePath(QStringLiteral("record.txt")));
        QVERIFY(original.open(QIODevice::WriteOnly));
        QCOMPARE(original.write("original"), qint64(8));
        original.close();

        const QString second = AttachmentSavePaths::unusedPath(
            folder, QStringLiteral("record.txt"));
        QCOMPARE(QFileInfo(second).fileName(), QStringLiteral("record (1).txt"));

        QSet<QString> reserved;
        reserved.insert(QStringLiteral("RECORD (1).TXT"));
        const QString third = AttachmentSavePaths::unusedPath(
            folder, QStringLiteral("../record.txt"), reserved);
        QCOMPARE(QFileInfo(third).fileName(), QStringLiteral("record (2).txt"));
        QVERIFY(!QFileInfo::exists(third));

        QVERIFY(original.open(QIODevice::ReadOnly));
        QCOMPARE(original.readAll(), QByteArray("original"));
    }
};

QTEST_GUILESS_MAIN(AttachmentSavePathsTest)
#include "AttachmentSavePathsTest.moc"
