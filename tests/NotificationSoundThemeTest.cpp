// SPDX-License-Identifier: MIT
#include <QtTest>
#include <QFile>
#include <QTemporaryDir>
#include <QtEndian>
#include "notifications/SoundThemeFiles.h"

using namespace Mattermost;

class NotificationSoundThemeTest final : public QObject
{
    Q_OBJECT
private slots:
    void generatedTonesAndVolume()
    {
        const SoundChoice full{SoundChoice::File, QStringLiteral("builtin:message"), 100};
        const auto first = soundFileForChoice(full);
        QVERIFY(QFileInfo(first).isFile());
        QCOMPARE(soundFileForChoice(full), first);
        const auto favorite = soundFileForChoice({SoundChoice::File, QStringLiteral("builtin:favorite"), 100});
        const auto ktalk = soundFileForChoice({SoundChoice::File, QStringLiteral("builtin:ktalk"), 100});
        const auto minimal = soundFileForChoice({SoundChoice::File, QStringLiteral("builtin:minimal:message"), 100});
        QVERIFY(!favorite.isEmpty() && !ktalk.isEmpty() && !minimal.isEmpty());
        QVERIFY(first != favorite && favorite != ktalk && first != minimal);
        const auto sent = soundFileForChoice({SoundChoice::File, QStringLiteral("builtin:sent"), 100});
        const auto missed = soundFileForChoice({SoundChoice::File, QStringLiteral("builtin:missed"), 100});
        const auto declined = soundFileForChoice({SoundChoice::File, QStringLiteral("builtin:declined"), 100});
        const auto ring = soundFileForChoice({SoundChoice::File, QStringLiteral("builtin:incomingCall"), 100});
        QVERIFY(!sent.isEmpty() && !missed.isEmpty() && !declined.isEmpty() && !ring.isEmpty());
        QVERIFY(sent != missed && missed != declined && ring != declined);

        QFile a(first);
        QFile b(soundFileForChoice({SoundChoice::File, full.source, 50}));
        QVERIFY(a.open(QIODevice::ReadOnly));
        QVERIFY(b.open(QIODevice::ReadOnly));
        const auto loud = a.readAll();
        const auto quiet = b.readAll();
        QVERIFY(loud.size() > 44);
        QCOMPARE(loud.size(), quiet.size());
        QCOMPARE(loud.left(44), quiet.left(44));
        bool nonzero = false;
        for (int i = 44; i < loud.size(); i += 2) {
            const auto sample = qFromLittleEndian<qint16>(loud.constData() + i);
            QCOMPARE(qFromLittleEndian<qint16>(quiet.constData() + i), qint16(sample / 2));
            nonzero |= sample != 0;
        }
        QVERIFY(nonzero);
        QCOMPARE(soundFileForChoice({SoundChoice::File, first, 50}), b.fileName());
    }

    void rejectsInvalidAndSilentSounds()
    {
        QVERIFY(soundFileForChoice({SoundChoice::Silent, {}, 45}).isEmpty());
        QVERIFY(soundFileForChoice({SoundChoice::File, QStringLiteral("builtin:message"), 0}).isEmpty());
        QVERIFY(soundFileForChoice({SoundChoice::File, QStringLiteral("builtin:invalid"), 45}).isEmpty());
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        QFile invalid(directory.filePath(QStringLiteral("invalid.wav")));
        QVERIFY(invalid.open(QIODevice::WriteOnly));
        QCOMPARE(invalid.write("invalid"), qint64(7));
        invalid.close();
        QVERIFY(soundFileForChoice({SoundChoice::File, invalid.fileName(), 45}).isEmpty());
    }
};

QTEST_GUILESS_MAIN(NotificationSoundThemeTest)
#include "NotificationSoundThemeTest.moc"
