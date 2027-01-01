#include <QtTest>

#include <QClipboard>
#include <QJsonObject>
#include <QDesktopServices>
#include <QDialog>
#include <QPlainTextEdit>
#include <QScopeGuard>
#include <QUrl>
#include <QPushButton>
#include <QFile>
#include <QFileInfo>
#include <QLayout>
#include <QVBoxLayout>
#include <QTemporaryDir>
#include <QListWidget>
#include <QLabel>
#include "backend/PostCacheService.h"
#include <QToolButton>
#include <QMenu>
#include <QAction>

#include "build-config.h"
#include "Settings.h"

static_assert(BUILD_MULTIMEDIA == MATTERLEAST_EXPECT_MULTIMEDIA,
              "The generated configuration must belong to this build");
#include "backend/Backend.h"
#include "backend/AttachmentService.h"
#include "AccountTestSession.h"
#include "PreviewHttpServer.h"
#include "backend/types/BackendFile.h"
#include "backend/types/BackendPost.h"
#include "chat-area/AbstractPostSource.h"
#include "chat-area/post/attachments/PostAttachmentList.h"
#include "chat-area/post/attachments/AttachmentSaveFile.h"
#include "chat-area/post/attachments/AttachedBinaryFile.h"
#include "chat-area/post/attachments/AttachedImageFile.h"
#include "chat-area/post/attachments/CompactAttachmentRow.h"
#include "preview-window/MediaViewer.h"
#if BUILD_MULTIMEDIA
#include "chat-area/post/attachments/AttachedVideoFile.h"
#include "chat-area/post/attachments/AttachmentMediaOpener.h"
#include <qitemedia.h>
#include <QMediaPlayer>
#include <QPointer>
#endif

using namespace Mattermost;

class PostAttachmentListCompactTest : public QObject
{
    Q_OBJECT

    QUrl openedUrl;

private:
    static std::list<BackendFile> files(int count, bool images = true)
    {
        std::list<BackendFile> result;
        for (int i = 0; i < count; ++i) {
            QJsonObject json;
            json.insert(QStringLiteral("id"), QStringLiteral("id-%1").arg(i));
            json.insert(QStringLiteral("name"), QStringLiteral("file-%1.png").arg(i));
            json.insert(QStringLiteral("mime_type"), images ? QStringLiteral("image/png") : QStringLiteral("application/octet-stream"));
            json.insert(QStringLiteral("width"), 400);
            json.insert(QStringLiteral("height"), 300);
            json.insert(QStringLiteral("size"), 1024 * (i + 1));
            result.emplace_back(json);
        }
        return result;
    }

private slots:
    void captureLocalOpen(const QUrl& url)
    {
        openedUrl = url;
    }

    void largePreviewReusesBoundedRaster()
    {
        const QSize original(1920, 1080);
        Test::PreviewHttpServer server(original);
        QVERIFY(server.isListening());
        Backend backend;
        backend.networkSession().setHost(server.host());
        AttachmentService service;
        service.setBackend(&backend);
        BackendFile file(QJsonObject{{"id", "large-preview"}, {"name", "large.png"},
                                     {"mime_type", "image/png"}});
        AttachedImageFile card(service, file, QString());
        card.setAvailableWidth(240);
        card.show();
        QTRY_VERIFY(!card.displayedImage().isNull());
        QCOMPARE(card.previewAspectSize(), original);
        const auto bounds = QSize(DOWNLOAD_IMAGE_MAX_WIDTH_DEFAULT, DOWNLOAD_IMAGE_MAX_HEIGHT_DEFAULT)
            * card.devicePixelRatioF();
        QCOMPARE(card.displayedImage().size(), original.scaled(bounds, Qt::KeepAspectRatio).boundedTo(original));
        for (int width : {600, 160, 480, 240}) {
            card.setAvailableWidth(width);
            QCOMPARE(card.previewWidthHint(width), width);
            QCoreApplication::processEvents();
        }
        card.setTileSize(QSize(180, 120));
        QTest::qWait(30);
        QCOMPARE(server.requests, QStringList{QStringLiteral("/api/v4/files/large-preview/preview")});
    }

    void backgroundAttachmentPreviewWaitsForWindow()
    {
        Test::PreviewHttpServer server;
        QVERIFY(server.isListening());
        Backend backend;
        backend.networkSession().setHost(server.host());
        AttachmentService service;
        service.setBackend(&backend);
        QWidget window;
        window.resize(640, 480);
        PostAttachmentList attachments(service, &window);
        auto* layout = new QVBoxLayout(&window);
        layout->addWidget(&attachments);
        // Exercise the real QListWidget index-widget geometry, with no
        // server-supplied dimensions and without explicitly showing a card.
        const auto setImage = [&](const QString& id) -> AttachedImageFile* {
            const BackendFile file(QJsonObject{{"id", id}, {"name", "image.png"},
                {"mime_type", "image/png"}});
            attachments.setFiles({file}, QStringLiteral("User A"));
            for (auto* card : attachments.findChildren<AttachedImageFile*>()) {
                if (card->imageFileId() == id)
                    return card;
            }
            return nullptr;
        };
        const auto describe = [&](AttachedImageFile* card) {
            return QStringLiteral("visible=%1, size=%2x%3, requests=%4")
                .arg(card->isVisible()).arg(card->width()).arg(card->height())
                .arg(server.requests.join(QStringLiteral(", ")));
        };

        auto* first = setImage(QStringLiteral("preview-a"));
        QVERIFY(first);
        QTest::qWait(30);
        QVERIFY(server.requests.isEmpty());

        window.show();
        QTRY_VERIFY2(!first->displayedImage().isNull(), qPrintable(describe(first)));
        QCOMPARE(server.requests, QStringList{QStringLiteral("/api/v4/files/preview-a/preview")});

        window.showMinimized();
        QCoreApplication::processEvents();
        QVERIFY(window.isMinimized());
        auto* second = setImage(QStringLiteral("preview-b"));
        QVERIFY(second);
        QTest::qWait(30);
        QCOMPARE(server.requests.size(), 1);

        window.showNormal();
        QTRY_VERIFY2(!second->displayedImage().isNull(), qPrintable(describe(second)));
        QCOMPARE(server.requests.size(), 2);
        QCOMPARE(server.requests.last(), QStringLiteral("/api/v4/files/preview-b/preview"));
    }

    void savedAttachmentsOpenWithoutAnotherDownload_data()
    {
        QTest::addColumn<QString>("suffix");
        QTest::addColumn<QByteArray>("payload");
        QTest::addColumn<bool>("preview");
        QTest::newRow("plain-text") << QStringLiteral("txt") << QByteArray("batch saved attachment") << true;
        QTest::newRow("binary") << QStringLiteral("bin") << QByteArray("binary\0data", 11) << false;
        QTest::newRow("binary-with-text-extension") << QStringLiteral("txt") << QByteArray("binary\0data", 11) << false;
    }

    void savedAttachmentsOpenWithoutAnotherDownload()
    {
        QFETCH(QString, suffix);
        QFETCH(QByteArray, payload);
        QFETCH(bool, preview);
        AccountManager accountManager;
        Account& account = AccountTestSession::createAccount(accountManager, QStringLiteral("attachment-widget-test"));
        auto session = AccountTestSession::create(account);
        QTemporaryDir folder;
        QVERIFY(folder.isValid());
        const QString saved = folder.filePath(QStringLiteral("custom-name.") + suffix);
        QFile output(saved);
        QVERIFY(output.open(QIODevice::WriteOnly));
        QCOMPARE(output.write(payload), payload.size());
        output.close();

        const QString fileId = QStringLiteral("batch-file-id");
        QJsonObject json {
            {QStringLiteral("id"), fileId},
            {QStringLiteral("name"), QStringLiteral("original-name.") + suffix},
            {QStringLiteral("mime_type"), suffix == QLatin1String("txt")
                ? QStringLiteral("text/plain") : QStringLiteral("application/octet-stream")},
            {QStringLiteral("size"), payload.size()}
        };
        const BackendFile file(json);
        auto& service = account.attachments();

        // The row/card is created before the batch save finishes, then the
        // successful transfer registers a non-default destination.
        CompactAttachmentRow compact(service, file);
        AttachedBinaryFile regular(service, file);
        service.rememberLocalFile(fileId, saved);
        QCOMPARE(service.localFilePath(fileId, payload.size()), QFileInfo(saved).absoluteFilePath());
        QCOMPARE(service.localFilePath(fileId, payload.size() + 1), QString());
        session.reset();
        QVERIFY(!service.online());

        openedUrl.clear();
        QDesktopServices::setUrlHandler("file", this, "captureLocalOpen");
        const auto unregister = qScopeGuard([] { QDesktopServices::unsetUrlHandler("file"); });
        const auto findViewer = []() -> QDialog* {
            for (auto* window : QApplication::topLevelWidgets()) {
                if (window->isVisible() && window->objectName() == QStringLiteral("plainTextAttachmentViewer"))
                    return qobject_cast<QDialog*>(window);
            }
            return nullptr;
        };
        const auto closeViewer = qScopeGuard([&] {
            if (auto* viewer = findViewer()) viewer->close();
        });
        const auto openButton = [](QWidget& widget) -> QAbstractButton* {
            for (auto* button : widget.findChildren<QAbstractButton*>()) {
                if (button->toolTip() == QStringLiteral("Open file"))
                    return button;
            }
            return nullptr;
        };
        auto* compactOpen = openButton(compact);
        auto* regularOpen = openButton(regular);
        QVERIFY(compactOpen);
        QVERIFY(regularOpen);
        for (auto* button : {compactOpen, regularOpen}) {
            openedUrl.clear();
            button->click();
            if (preview) {
                QTRY_VERIFY(findViewer());
                auto* viewer = findViewer();
                const auto* edit = viewer->findChild<QPlainTextEdit*>(QStringLiteral("messageCodeBlock"));
                QVERIFY(edit);
                QVERIFY(edit->isReadOnly());
                QCOMPARE(edit->toPlainText(), QString::fromUtf8(payload));
                QCOMPARE(viewer->windowTitle(), QFileInfo(saved).fileName());
                QVERIFY(openedUrl.isEmpty());
                viewer->close();
                QTRY_VERIFY(!findViewer());
            } else {
                QCOMPARE(openedUrl, QUrl::fromLocalFile(QFileInfo(saved).absoluteFilePath()));
                QVERIFY(!findViewer());
            }
        }

        // Removing a saved file must not leave a stale path in the registry.
        QVERIFY(QFile::remove(saved));
        QCOMPARE(service.localFilePath(fileId, payload.size()), QString());
    }

    void savedFileLookupFallsBackToOlderValidCopy()
    {
        AccountManager accountManager;
        Account& account = AccountTestSession::createAccount(accountManager, QStringLiteral("attachment-test"));
        auto session = AccountTestSession::create(account);
        QTemporaryDir folder;
        QVERIFY(folder.isValid());
        auto& service = account.attachments();
        const QString id = QStringLiteral("same-attachment");
        const QByteArray data("same payload");
        const QString first = folder.filePath(QStringLiteral("first.txt"));
        const QString second = folder.filePath(QStringLiteral("second.txt"));
        for (const QString& path : {first, second}) {
            QFile file(path);
            QVERIFY(file.open(QIODevice::WriteOnly));
            QCOMPARE(file.write(data), data.size());
            file.close();
            service.rememberLocalFile(id, path);
        }
        QCOMPARE(service.localFilePath(id, data.size()), second);
        QVERIFY(QFile::remove(second));
        QCOMPARE(service.localFilePath(id, data.size()), first);
        QCOMPARE(service.localFilePath(QStringLiteral("different-id")), QString());
        session.reset();
        QVERIFY(!service.online());
        QCOMPARE(service.localFilePath(id, data.size()), first);
        session = AccountTestSession::create(account);
        QCOMPARE(&account.attachments(), &service);
        QCOMPARE(service.localFilePath(id, data.size()), first);
        service.clearSessionState();
        QCOMPARE(service.localFilePath(id), QString());
    }

    void galleryPagesByIdentityAndIgnoresRetiredRequests()
    {
        struct Timeline final : AbstractPostSource {
            QVector<BackendPost*> rows;
            int requested = -1;
            int requests = 0;
            int itemCount() const override { return int(rows.size()); }
            bool isAvailable(int i) const override { return rows.value(i) != nullptr; }
            BackendPost* postAt(int i) const override { return rows.value(i); }
            QString postIdAt(int i) const override { return postAt(i) ? postAt(i)->id : QString(); }
            int indexOfPost(const QString& id) const override
            {
                for (int i = 0; i < itemCount(); ++i)
                    if (postIdAt(i) == id) return i;
                return -1;
            }
            void requestRange(int first, int last, RequestReason reason, quint64) override
            {
                QCOMPARE(reason, RequestReason::Scroll);
                QCOMPARE(first, last);
                requested = first;
                ++requests;
            }
            void complete()
            {
                const int row = requested;
                requested = -1;
                emit rangeRequestFinished(row, row);
            }
        };
        Backend backend;
        AttachmentService service;
        Timeline thread, unrelated;
        std::list<BackendPost> posts;
        for (int i = 0; i < 260; ++i) {
            posts.emplace_back(QJsonObject{{"id", QStringLiteral("post-%1").arg(i)},
                {"channel_id", "channel"}, {"root_id", "thread"}}, backend.getStorage());
            thread.rows.append(&posts.back());
        }
        auto* first = thread.rows.front();
        auto* last = thread.rows.back();
        first->files = files(3);
        last->files.emplace_back(QJsonObject{{"id", "end"}, {"name", "end.png"},
                                              {"mime_type", "image/png"}});
        auto* missing = thread.rows[128];
        thread.rows[128] = nullptr;
        unrelated.rows = {last, nullptr, first};
        const auto gallery = [&](Timeline& source, BackendPost* post) {
            return std::unique_ptr<MediaNavigationSource>(AttachedImageFile::createGallery(
                service, &source, post, post->files.front(), nullptr, nullptr));
        };
        auto source = gallery(thread, first);
        MediaNavigationSource::View view;
        connect(source.get(), &MediaNavigationSource::changed, this,
                [&](const MediaNavigationSource::View& value) { view = value; });
        source->start();
        QCOMPARE(view.key, first->files.front().id);
        QVERIFY(!view.moreBefore && view.moreAfter);
        source->adjacent(-1);
        QCOMPARE(view.key, first->files.front().id);
        source->adjacent(2);
        QCOMPARE(view.key, first->files.back().id);
        source->adjacent(1);
        QTRY_COMPARE(thread.requested, 128);
        QVERIFY(view.navigating);
        QCOMPARE(unrelated.requests, 0);
        thread.complete(); // A failed request must stop, without skipping the gap.
        QTRY_VERIFY(!view.navigating);
        QCOMPARE(thread.requests, 1);
        QCOMPARE(view.key, first->files.back().id);
        source->adjacent(1);
        QTRY_COMPARE(thread.requested, 128);
        thread.rows[128] = missing;
        posts.emplace_front(QJsonObject{{"id", "earlier"}}, backend.getStorage());
        thread.rows.prepend(&posts.front());
        thread.complete();
        QTRY_COMPARE(view.key, QStringLiteral("end"));
        QVERIFY(!view.moreAfter);
        source->adjacent(1);
        QCOMPARE(view.key, QStringLiteral("end"));
        source->adjacent(-1);
        QTRY_COMPARE(view.key, first->files.back().id);

        auto other = gallery(unrelated, last);
        QString otherKey;
        connect(other.get(), &MediaNavigationSource::changed, this,
                [&](const MediaNavigationSource::View& value) { otherKey = value.key; });
        other->start();
        other->adjacent(1);
        QTRY_COMPARE(unrelated.requested, 1);
        service.clearSessionState();
        unrelated.rows[1] = missing;
        unrelated.complete();
        QCoreApplication::processEvents();
        QCOMPARE(otherKey, QStringLiteral("end"));
        QCOMPARE(thread.requests, 2);
    }

#if BUILD_MULTIMEDIA
    void galleryReturnsBorrowedPlayerWhenSelectingImage()
    {
        Backend backend;
        AttachmentService service;
        BackendPost post(QJsonObject{{"id", "mixed"}}, backend.getStorage());
        post.files.emplace_back(QJsonObject{{"id", "video"}, {"name", "clip.mp4"},
                                             {"mime_type", "video/mp4"}});
        post.files.emplace_back(QJsonObject{{"id", "image"}, {"name", "still.png"},
                                             {"mime_type", "image/png"}});
        QWidget origin;
        QPointer<QWidget> player = new QWidget(&origin);
        MediaViewer viewer(QImage{});
        auto* gallery = AttachedImageFile::createGallery(service, nullptr, &post,
            post.files.front(), player.data(), &origin);
        viewer.setNavigationSource(gallery);
        QVERIFY(player && viewer.isAncestorOf(player.data()));
        gallery->adjacent(1);
        QVERIFY(player && player->parentWidget() == &origin);
        QCOMPARE(viewer.windowTitle(), QStringLiteral("still.png"));
    }
#endif

    void savedImageOpensInInternalViewer()
    {
        AttachmentService service;
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto path = directory.filePath(QStringLiteral("example.png"));
        QImage image(320, 180, QImage::Format_RGB32);
        image.fill(Qt::red);
        QVERIFY(image.save(path));
        QJsonObject json{{"id", "saved-image"}, {"name", "example.png"},
                         {"mime_type", "image/png"}, {"size", int(QFileInfo(path).size())}};
        const BackendFile file(json);
        service.rememberLocalFile(file.id, path);
        CompactAttachmentRow row(service, file);
        QAbstractButton* open = nullptr;
        for (auto* button : row.findChildren<QAbstractButton*>())
            if (button->toolTip() == QStringLiteral("Open file"))
                open = button;
        QVERIFY(open);
        openedUrl.clear();
        QDesktopServices::setUrlHandler("file", this, "captureLocalOpen");
        open->click();
        const auto findViewer = []() -> MediaViewer* {
            for (auto* window : QApplication::topLevelWidgets())
                if (auto* preview = qobject_cast<MediaViewer*>(window))
                    return preview;
            return nullptr;
        };
        QTRY_VERIFY(findViewer());
        QVERIFY(openedUrl.isEmpty());
        findViewer()->close();
        QDesktopServices::unsetUrlHandler("file");
    }

    void pendingImagesAreLocalAndUpdateIndependently()
    {
        AttachmentService service;
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        std::list<BackendFile> localFiles;
        for (int i = 0; i < 2; ++i) {
            const auto id = QStringLiteral("local-pending-test-%1").arg(i);
            const auto name = QStringLiteral("file-%1.png").arg(i);
            const auto path = directory.filePath(name);
            QImage image(320, 180, QImage::Format_RGB32);
            image.fill(i == 0 ? Qt::red : Qt::blue);
            QVERIFY(image.save(path));
            localFiles.emplace_back(QJsonObject{{"id", id}, {"name", name},
                {"mime_type", "image/png"}, {"size", int(QFileInfo(path).size())}});
            service.rememberLocalFile(id, path);
        }
        PostAttachmentList attachments(service);
        attachments.resize(600, 1000);
        attachments.setFiles(localFiles, QStringLiteral("Test"));
        attachments.setUploadLabels({{localFiles.front().id, QStringLiteral("Uploading 12%")},
                                     {localFiles.back().id, QStringLiteral("Waiting for server…")}});
        attachments.show();
        const auto tiles = attachments.findChildren<AttachedImageFile*>();
        QCOMPARE(tiles.size(), 2);
        QTRY_VERIFY(!tiles.at(0)->displayedImage().isNull());
        QTRY_VERIFY(!tiles.at(1)->displayedImage().isNull());
        auto* first = tiles.at(0)->findChild<QLabel*>(QStringLiteral("attachmentUploadBadge"));
        auto* second = tiles.at(1)->findChild<QLabel*>(QStringLiteral("attachmentUploadBadge"));
        QVERIFY(first && second);
        QCOMPARE(first->text(), QStringLiteral("Uploading 12%"));
        QCOMPARE(second->text(), QStringLiteral("Waiting for server…"));
        QVERIFY(!first->isHidden() && !second->isHidden());
        attachments.setUploadLabels({{localFiles.front().id, QStringLiteral("Uploading 38%")}});
        QCOMPARE(attachments.findChildren<AttachedImageFile*>(), tiles);
        QCOMPARE(first->text(), QStringLiteral("Uploading 38%"));
        QVERIFY(second->isHidden());
    }

    void multipleImagesRemainIndividualTiles()
    {
        AttachmentService service;
        PostAttachmentList attachments(service);
        attachments.resize(600, 1000);
        attachments.setFiles(files(12), QStringLiteral("Test"));
        attachments.show();
        auto* grid = attachments.findChild<QWidget*>(QStringLiteral("attachmentImageGrid"));
        QVERIFY(grid);
        auto* list = attachments.findChild<QListWidget*>();
        QVERIFY(list);
        QCOMPARE(list->count(), 1);
        QVERIFY(!attachments.findChild<QToolButton*>(QStringLiteral("attachmentShowMore")));
        const auto tiles = grid->findChildren<AttachedImageFile*>();
        QCOMPARE(tiles.size(), 12);
        QTRY_VERIFY(grid->width() <= list->viewport()->width());
        for (int i = 0; i < tiles.size(); ++i) {
            QCOMPARE(tiles[i]->imageFileId(), QStringLiteral("id-%1").arg(i));
            QVERIFY(tiles[i]->width() >= 96);
            QVERIFY(tiles[i]->height() >= 96);
            QVERIFY(grid->rect().contains(tiles[i]->geometry()));
            for (int j = 0; j < i; ++j)
                QVERIFY(!tiles[i]->geometry().intersects(tiles[j]->geometry()));
        }
        const int wideHeight = grid->height();
        attachments.resize(250, 1000);
        QTRY_VERIFY(grid->width() <= list->viewport()->width());
        QTRY_VERIFY(grid->height() > wideHeight);
        QCOMPARE(grid->findChildren<AttachedImageFile*>(), tiles);

        // Disabling previews creates only metadata rows, without allocating
        // image widgets or requesting preview data. A later reveal restores
        // the same justified geometry and file order.
        attachments.setFiles(files(12), QStringLiteral("Test"), false);
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QVERIFY(!attachments.findChild<AttachedImageFile*>());
        QCOMPARE(attachments.findChildren<QWidget*>(QStringLiteral("compactAttachmentRow")).size(), 12);
        QCOMPARE(list->count(), 12);
        attachments.setFiles(files(12), QStringLiteral("Test"), true);
        QTRY_COMPARE(attachments.findChildren<AttachedImageFile*>().size(), 12);
        QVERIFY(attachments.findChild<QWidget*>(QStringLiteral("attachmentImageGrid")));
    }

    void fourAttachmentsUseCollapsedRowsWithoutPreviews()
    {
        AttachmentService service;
        PostAttachmentList attachments(service);
        attachments.setFiles(files(5, false), QStringLiteral("Test"));

        auto* list = attachments.findChild<QListWidget*>();
        auto* link = attachments.findChild<QToolButton*>(
            QStringLiteral("attachmentShowMore"));
        QVERIFY(list);
        QVERIFY(link);
        QCOMPARE(list->count(), 5);
        QCOMPARE(attachments.findChildren<QWidget*>(QStringLiteral("compactAttachmentRow")).size(), 5);
        QVERIFY(!list->item(0)->isHidden());
        QVERIFY(!list->item(2)->isHidden());
        QVERIFY(list->item(3)->isHidden());
        QVERIFY(list->item(4)->isHidden());
        QVERIFY(link->text().contains(QStringLiteral("2")));

        const int foldedHeight = list->sizeHint().height();
        link->click();
        QVERIFY(!list->item(3)->isHidden());
        QVERIFY(!list->item(4)->isHidden());
        QVERIFY(list->sizeHint().height() > foldedHeight);
        QCOMPARE(link->text(), attachments.tr("Show less"));

        link->click();
        QVERIFY(list->item(3)->isHidden());
        QCOMPARE(list->sizeHint().height(), foldedHeight);
    }

#if BUILD_MULTIMEDIA
    void savingAlreadyCachedMediaAvoidsNetwork()
    {
        AttachmentService service;
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const QString cached = directory.filePath(QStringLiteral("cached.mp4"));
        const QString destination = directory.filePath(QStringLiteral("saved.mp4"));
        const QByteArray payload("local media bytes from cache");
        QFile source(cached);
        QVERIFY(source.open(QIODevice::WriteOnly));
        QCOMPARE(source.write(payload), payload.size());
        source.close();

        // The nonexistent remote ID must never be requested. Both the
        // thumbnail and the full original belong to the application cache.
        AttachmentSaveFile::saveToPath(
            service, QStringLiteral("not-on-the-server"), destination,
            nullptr, cached);
        QTRY_VERIFY(QFileInfo::exists(destination));
        QFile saved(destination);
        QVERIFY(saved.open(QIODevice::ReadOnly));
        QCOMPARE(saved.readAll(), payload);
    }

    void inlineVideoResizesAttachmentListAndDestroysWithoutCallbacks()
    {
        AttachmentService service;
        auto* attachments = new PostAttachmentList(service);
        QJsonObject video {
            {QStringLiteral("id"), QStringLiteral("inline-video")},
            {QStringLiteral("name"), QStringLiteral("inline.mp4")},
            {QStringLiteral("mime_type"), QStringLiteral("video/mp4")},
            {QStringLiteral("size"), 4096},
        };
        attachments->setFiles({BackendFile(video)}, QStringLiteral("Test"));
        auto* list = attachments->findChild<QListWidget*>();
        auto* card = attachments->findChild<AttachedVideoFile*>();
        QVERIFY(list && card);
        const int originalRowHeight = list->item(0)->sizeHint().height();
        const int originalListHeight = list->height();
        const int originalPostHeight = attachments->sizeHint().height();
        QSignalSpy resized(attachments, &PostAttachmentList::dimensionsChanged);

        auto* launch = card->findChild<QToolButton*>(
            QStringLiteral("attachmentMediaLaunch"));
        QVERIFY(launch);
        launch->click();
        QPointer<QWidget> player = card->findChild<QWidget*>(
            QStringLiteral("qite-video-player"));
        QVERIFY(player);
        QVERIFY(list->item(0)->sizeHint().height() > originalRowHeight);
        QVERIFY(list->height() > originalListHeight);
        QVERIFY(attachments->sizeHint().height() > originalPostHeight);
        QVERIFY(resized.count() > 0);

        // An inline player dies with its post. No destroyed() callback can
        // touch the already-destroyed button from QWidget's child teardown.
        delete attachments;
        QVERIFY(player.isNull());
    }

    void inlineAudioOnlyReservesArtworkSpaceWhenCoverExists()
    {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        PostCacheService cache(directory.filePath(QStringLiteral("posts.sqlite3")), QByteArray(32, 'k'));
        const auto server = QStringLiteral("https://example.invalid");
        const auto user = QStringLiteral("alice");
        const auto fileId = QStringLiteral("inline-audio");
        cache.updateAttachmentMetadata(server, user, fileId, {{QStringLiteral("durationMs"), 24000}});
        AttachmentService service;
        service.setCacheScope(cache, server, user);
        PostAttachmentList attachments(service);
        QJsonObject audio {
            {QStringLiteral("id"), QStringLiteral("inline-audio")},
            {QStringLiteral("name"), QStringLiteral("voice.mp3")},
            {QStringLiteral("mime_type"), QStringLiteral("audio/mpeg")},
            {QStringLiteral("size"), 4096},
        };
        attachments.setFiles({BackendFile(audio)}, QStringLiteral("Test"));
        auto* card = attachments.findChild<AttachedVideoFile*>();
        auto* list = attachments.findChild<QListWidget*>();
        QVERIFY(card && list);
        auto* launch = card->findChild<QToolButton*>(
            QStringLiteral("attachmentMediaLaunch"));
        QVERIFY(launch && launch->isHidden());
        auto* player = card->findChild<QWidget*>(
            QStringLiteral("qite-video-player"));
        QVERIFY(player);
        auto* duration = player->findChild<QLabel*>(QStringLiteral("qite-video-duration"));
        QVERIFY(duration);
        QTRY_COMPARE(duration->text(), QStringLiteral("0:24"));
        QVERIFY(!player->findChild<QMediaPlayer*>());
        // A decoder observation updates the shared store without a second
        // player or a structural message-list update.
        auto* state = AttachmentMediaOpener::instance(service)
            .mediaState(AttachmentMediaOpener::sourceFor(BackendFile(audio)));
        QVERIFY(state);
        state->setDuration(27000);
        QCOMPARE(duration->text(), QStringLiteral("0:27"));
        qint64 persisted = -1;
        cache.loadAttachmentMetadata(server, user, fileId, [&](QJsonObject fields) {
            persisted = fields.value(QStringLiteral("durationMs")).toInt();
        });
        QTRY_COMPARE(persisted, qint64(27000));
        auto* art = player->findChild<QWidget*>(
            QStringLiteral("qite-audio-artwork"));
        auto* controls = player->findChild<QWidget*>(
            QStringLiteral("qite-video-controls"));
        QVERIFY(art && controls);
        QVERIFY(art->isHidden());
        QTRY_COMPARE(player->height(), controls->sizeHint().height());
        const int compactHeight = list->item(0)->sizeHint().height();
        QSignalSpy changed(&attachments, &PostAttachmentList::dimensionsChanged);

        // Simulate Qite's asynchronous metadata notification. The attachment
        // must resize synchronously without pruning/rebuilding its rows.
        player->setProperty("qite-audio-artwork-visible", true);
        QTRY_VERIFY(list->item(0)->sizeHint().height() > compactHeight);
        QTRY_COMPARE(player->height(), controls->sizeHint().height() + 120);
        player->setProperty("qite-audio-artwork-visible", false);
        QTRY_COMPARE(list->item(0)->sizeHint().height(), compactHeight);
        QTRY_COMPARE(player->height(), controls->sizeHint().height());
        QVERIFY(changed.count() >= 2);
    }

    void inlineVideoActionsReusePlayer()
    {
        Test::PreviewHttpServer server;
        QVERIFY(server.isListening());
        Backend backend;
        backend.networkSession().setHost(server.host());
        AttachmentService service;
        service.setBackend(&backend);
        const BackendFile file(QJsonObject{{"id", "video-a"}, {"name", "clip.mp4"},
                                           {"mime_type", "video/mp4"}, {"size", 4096}});
        AttachedVideoFile card(service, file, false);
        card.setAvailableWidth(320);
        card.show();
        auto* launch = card.findChild<QToolButton*>(QStringLiteral("attachmentMediaLaunch"));
        QVERIFY(launch);
        launch->click();
        QPointer<QWidget> player = card.findChild<QWidget*>(QStringLiteral("qite-video-player"));
        QVERIFY(player);
        auto* full = player->findChild<QToolButton*>(QStringLiteral("inlineVideoFullscreen"));
        auto* more = player->findChild<QToolButton*>(QStringLiteral("qite-video-more-button"));
        QVERIFY(full && more && more->menu());
        QTRY_VERIFY(full->isVisible() && more->isVisible());
        QVERIFY(!full->icon().isNull());
        QVERIFY(full->parentWidget()->rect().contains(full->geometry()));
        QVERIFY(!full->geometry().intersects(more->geometry()));

        auto* menu = more->menu();
        menu->popup(more->mapToGlobal(QPoint()));
        QAction* copy = nullptr;
        QAction* window = nullptr;
        for (auto* action : menu->actions()) {
            if (action->text() == AttachedVideoFile::tr("Copy video link")) copy = action;
            if (action->text() == AttachedVideoFile::tr("Open in separate window")) window = action;
        }
        QVERIFY(copy && window);
        menu->hide();
        copy->trigger();
        QCOMPARE(QGuiApplication::clipboard()->text(), server.host() + QStringLiteral("api/v4/files/video-a"));
        window->trigger();
        QTRY_VERIFY(player && qobject_cast<MediaViewer*>(player->window()));
        QVERIFY(!player->window()->isFullScreen());
        QTRY_VERIFY(!player->findChild<QToolButton*>(QStringLiteral("inlineVideoFullscreen")));
        player->window()->close();
        QTRY_VERIFY(player && player->parentWidget() == &card);
        QTRY_COMPARE(player->findChildren<QToolButton*>(QStringLiteral("inlineVideoFullscreen")).size(), 1);
        player->findChild<QToolButton*>(QStringLiteral("inlineVideoFullscreen"))->click();
        QTRY_VERIFY(player && player->window()->isFullScreen());
        player->window()->close();
        QTRY_VERIFY(player && player->parentWidget() == &card);
    }

    void detachedMediaPlayerSurvivesOriginalAttachmentDestruction()
    {
        AttachmentService service;
        auto* attachments = new PostAttachmentList(service);
        QJsonObject video {
            {QStringLiteral("id"), QStringLiteral("test-video")},
            {QStringLiteral("name"), QStringLiteral("test.mp4")},
            {QStringLiteral("mime_type"), QStringLiteral("video/mp4")},
            {QStringLiteral("size"), 4096},
        };
        attachments->setFiles({BackendFile(video)}, QStringLiteral("Test"));
        auto* card = attachments->findChild<AttachedVideoFile*>();
        auto* list = attachments->findChild<QListWidget*>();
        QVERIFY(card);
        QVERIFY(list);

        auto* launch = card->findChild<QToolButton*>(
            QStringLiteral("attachmentMediaLaunch"));
        QVERIFY(launch);
        launch->click();

        QPointer<QWidget> player = card->findChild<QWidget*>(
            QStringLiteral("qite-video-player"));
        QVERIFY(player);
        QVERIFY(!player->testAttribute(Qt::WA_NativeWindow));
        QVERIFY(player->findChild<QWidget*>(
            QStringLiteral("qite-video-frame")));

        // The shared gallery now owns fullscreen and window presentation.
        // Open it using the inline video's actual double-click gesture.
        auto* frame = player->findChild<QWidget*>(QStringLiteral("qite-video-frame"));
        QVERIFY(frame);
        QTest::mouseDClick(frame, Qt::LeftButton);
        QVERIFY(player);
        QTRY_VERIFY(qobject_cast<MediaViewer*>(player->window()));
        QWidget* floating = player->window();
        QVERIFY(floating != attachments->window());
        QVERIFY(floating->isWindow());
        QVERIFY(floating->findChild<QToolButton*>(QStringLiteral("mediaFullscreen")));
        QTRY_VERIFY(floating->isFullScreen());
        QTest::mouseDClick(frame, Qt::LeftButton);
        QTRY_VERIFY(!floating->isFullScreen());
        QTest::mouseDClick(frame, Qt::LeftButton);
        QTRY_VERIFY(floating->isFullScreen());
        QCOMPARE(player->window(), floating);
        QCoreApplication::processEvents();
        const int floatingRowHeight = list->item(0)->sizeHint().height();

        // Closing the gallery returns the same decoder to the chat layout.
        floating->close();
        QTRY_VERIFY(player);
        QTRY_COMPARE(player->parentWidget(), static_cast<QWidget*>(card));
        QVERIFY(card->layout()->indexOf(player) >= 0);
        QVERIFY(list->item(0)->sizeHint().height() > floatingRowHeight);
        QTest::mouseDClick(frame, Qt::LeftButton);
        QTRY_VERIFY(player && qobject_cast<MediaViewer*>(player->window()));
        floating = player->window();

        // The QListWidget/ChatArea may discard the original post. The popup
        // must now be the owner and keep the same player alive.
        delete attachments;
        QVERIFY(player);
        QCOMPARE(player->window(), floating);
        floating->close();
        QTRY_VERIFY(player.isNull());
    }

    void videoAndAudioPreviewsStayLazyAndNonNative()
    {
        AttachmentService service;
        PostAttachmentList attachments(service);
        std::list<BackendFile> media;
        for (const auto& spec : {
                 QPair<QString, QString>{QStringLiteral("sample.mp4"), QStringLiteral("video/mp4")},
                 QPair<QString, QString>{QStringLiteral("voice.ogg"), QStringLiteral("application/octet-stream")},
                 QPair<QString, QString>{QStringLiteral("ADAT-FAIL.wav"), QStringLiteral("audio/vnd.wave")}}) {
            QJsonObject json {
                {QStringLiteral("id"), spec.first},
                {QStringLiteral("name"), spec.first},
                {QStringLiteral("mime_type"), spec.second},
                {QStringLiteral("size"), 4096},
            };
            media.emplace_back(json);
        }
        attachments.setFiles(media, QStringLiteral("Test"), true);

        const auto cards = attachments.findChildren<AttachedVideoFile*>();
        QCOMPARE(cards.size(), 3);
        QCoreApplication::processEvents();
        int idlePlayers = 0;
        for (auto* card : cards) {
            QVERIFY(!card->isWindow());
            QVERIFY(!card->testAttribute(Qt::WA_NativeWindow));
            QVERIFY(card->findChildren<QMediaPlayer*>().isEmpty());
            auto* launch = card->findChild<QToolButton*>(
                QStringLiteral("attachmentMediaLaunch"));
            QVERIFY(launch);
            auto* player = card->findChild<QWidget*>(
                QStringLiteral("qite-video-player"));
            if (player) {
                ++idlePlayers;
                QVERIFY(launch->isHidden());
                QVERIFY(player->findChild<QToolButton*>(
                    QStringLiteral("qite-video-play")));
            } else {
                QVERIFY(!launch->isHidden());
            }
        }
        QCOMPARE(idlePlayers, 2);
        attachments.setFiles(media, QStringLiteral("Test"), false);
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QVERIFY(attachments.findChildren<AttachedVideoFile*>().isEmpty());
        QCOMPARE(attachments.findChildren<QWidget*>(QStringLiteral("compactAttachmentRow")).size(), 3);
    }
#endif

    void threeFilesKeepExistingCards()
    {
        AttachmentService service;
        PostAttachmentList attachments(service);
        // Non-image files avoid attempting network previews in this test.
        auto data = files(3);
        std::list<BackendFile> binaries;
        for (const auto& value : data) {
            QJsonObject json {
                {QStringLiteral("id"), value.id},
                {QStringLiteral("name"), value.name + QStringLiteral(".txt")},
                {QStringLiteral("mime_type"), QStringLiteral("text/plain")},
                {QStringLiteral("size"), 1024},
            };
            binaries.emplace_back(json);
        }
        attachments.setFiles(binaries, QStringLiteral("Test"));

        auto* list = attachments.findChild<QListWidget*>();
        QVERIFY(list);
        QCOMPARE(list->count(), 3);
        QVERIFY(!attachments.findChild<QToolButton*>(
            QStringLiteral("attachmentShowMore")));
        QCOMPARE(attachments.findChildren<QWidget*>(QStringLiteral("compactAttachmentRow")).size(), 0);
    }
};

QTEST_MAIN(PostAttachmentListCompactTest)
#include "PostAttachmentListCompactTest.moc"
