// SPDX-License-Identifier: MIT
#include "DesktopSoundOutput.h"
#include "options/MLOptions.h"

#include <QApplication>
#include <QCryptographicHash>
#include <QFile>
#include <QDir>
#include <QVector>
#include <QFileInfo>
#include <QPointer>
#include <QSaveFile>
#include <QUrl>
#include <QtEndian>
#include <QtMath>

#ifdef MATTERMOST_QT_FREEDESKTOP_NOTIFICATIONS
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusReply>
#include <QDBusVariant>
#endif

#ifdef MATTERLEAST_RINGTONE_MULTIMEDIA
#include <QSoundEffect>
#endif

namespace Mattermost {
namespace {

constexpr int SampleRate = 24000;
constexpr int MaxWavBytes = 10 * 1024 * 1024;
constexpr int MaxPreparedFiles = 128;

bool systemInhibited()
{
#ifdef MATTERMOST_QT_FREEDESKTOP_NOTIFICATIONS
    auto request = QDBusMessage::createMethodCall(QStringLiteral("org.freedesktop.Notifications"),
        QStringLiteral("/org/freedesktop/Notifications"), QStringLiteral("org.freedesktop.DBus.Properties"),
        QStringLiteral("Get"));
    request << QStringLiteral("org.freedesktop.Notifications") << QStringLiteral("Inhibited");
    const QDBusReply<QDBusVariant> reply = QDBusConnection::sessionBus().call(request, QDBus::Block, 150);
    return reply.isValid() && reply.value().variant().toBool();
#else
    return false;
#endif
}

template<typename T> void appendLE(QByteArray& bytes, T value)
{
    const auto little = qToLittleEndian(value);
    bytes.append(reinterpret_cast<const char*>(&little), sizeof(little));
}

// Original synthesized soft tones: short, gently ramped, no abrupt edges.
// Separate contours identify events without using third-party recordings.
QByteArray tone(const SoundChoice& choice)
{
    QVector<int> notes;
    switch (choice.event) {
    case SoundEvent::Favorite: notes = {660, 880}; break;
    case SoundEvent::Mention:
    case SoundEvent::PersonalMention: notes = {740, 990, 880}; break;
    case SoundEvent::KTalk: notes = {550, 660, 880}; break;
    case SoundEvent::Sent: notes = {660}; break;
    case SoundEvent::Ring: notes = {440, 660, 440, 660}; break;
    case SoundEvent::Missed: notes = {660, 440}; break;
    case SoundEvent::Declined: notes = {700, 510, 350}; break;
    default: notes = {520, 660}; break;
    }
    QByteArray pcm;
    const int length = SampleRate * (choice.event == SoundEvent::Ring ? 220 : 100) / 1000;
    for (const int frequency : notes) {
        for (int i = 0; i < length; ++i) {
            const double phase = double(i) / length;
            const double envelope = qMin(1.0, phase * 12) * qPow(1 - phase, 2);
            const double wave = qSin(6.283185307179586 * frequency * i / SampleRate
                                    * (choice.soft ? 0.75 : 1.0));
            appendLE<qint16>(pcm, qint16(wave * envelope * 8000 * choice.volume / 100.0));
        }
        pcm.append(QByteArray(SampleRate * 2 / 50, '\0'));
    }
    QByteArray wav("RIFF");
    appendLE<quint32>(wav, quint32(36 + pcm.size()));
    wav.append("WAVEfmt ", 8);
    appendLE<quint32>(wav, 16);
    appendLE<quint16>(wav, 1);
    appendLE<quint16>(wav, 1);
    appendLE<quint32>(wav, SampleRate);
    appendLE<quint32>(wav, SampleRate * 2);
    appendLE<quint16>(wav, 2);
    appendLE<quint16>(wav, 16);
    wav.append("data", 4);
    appendLE<quint32>(wav, quint32(pcm.size()));
    wav.append(pcm);
    return wav;
}

// Native notification daemons do not expose per-notification volume. Prepare
// a bounded PCM16 WAV with the configured gain; the OS still owns playback.
QByteArray scaledFile(const QString& path, int volume)
{
    QFile file(path);
    const QFileInfo info(path);
    if ((!path.startsWith(QLatin1String(":/sounds/")) && (!info.isAbsolute() || !info.isFile()))
        || !file.open(QIODevice::ReadOnly) || file.size() < 44 || file.size() > MaxWavBytes)
        return {};
    auto data = file.read(MaxWavBytes + 1);
    if (data.size() > MaxWavBytes || data.left(4) != "RIFF" || data.mid(8, 4) != "WAVE")
        return {};
    bool pcm16 = false;
    int payload = -1, length = 0;
    for (int pos = 12; pos <= data.size() - 8;) {
        const auto chunk = data.mid(pos, 4);
        const auto n = qFromLittleEndian<quint32>(data.constData() + pos + 4);
        const int start = pos + 8;
        if (n > quint32(data.size() - start)) return {};
        if (chunk == "fmt " && n >= 16) {
            const auto channels = qFromLittleEndian<quint16>(data.constData() + start + 2);
            const auto rate = qFromLittleEndian<quint32>(data.constData() + start + 4);
            pcm16 = qFromLittleEndian<quint16>(data.constData() + start) == 1
                && qFromLittleEndian<quint16>(data.constData() + start + 14) == 16
                && channels >= 1 && channels <= 2 && rate >= 8000 && rate <= 192000;
        } else if (chunk == "data") {
            payload = start;
            length = int(n);
        }
        pos = start + int(n) + int(n % 2);
    }
    if (!pcm16 || payload < 0 || length <= 0 || length % 2) return {};
    for (int i = payload; i < payload + length; i += 2) {
        const auto sample = qFromLittleEndian<qint16>(data.constData() + i);
        qToLittleEndian<qint16>(qint16(int(sample) * volume / 100), data.data() + i);
    }
    return data;
}

} // namespace

DesktopSoundOutput& DesktopSoundOutput::instance()
{
    static QPointer<DesktopSoundOutput> output;
    if (!output) output = new DesktopSoundOutput(qApp);
    return *output;
}

QVariantMap DesktopSoundOutput::savedSettings()
{
    auto* options = MLOptions::instance();
    QVariantMap values{{SoundThemeKey, options->value<QString>(SoundThemeKey, QStringLiteral("system"))},
                       {SoundVolumeKey, options->value<int>(SoundVolumeKey, 45)}};
    for (const auto& item : SoundEvents) {
        values.insert(item.key, options->value<QString>(item.key, QString::fromLatin1(item.defaultMode)));
        values.insert(item.pathKey, options->value<QString>(item.pathKey));
    }
    return values;
}

bool DesktopSoundOutput::canPreview()
{
#ifdef MATTERLEAST_RINGTONE_MULTIMEDIA
    return true;
#else
    return false;
#endif
}

DesktopSoundOutput::DesktopSoundOutput(QObject* parent) : QObject(parent)
{
    repeat_.setInterval(2600);
    connect(&repeat_, &QTimer::timeout, this, [this] {
#ifdef MATTERLEAST_RINGTONE_MULTIMEDIA
        if (systemInhibited()) { stop(); return; }
        if (effect_ && mode_ == Mode::Ring && effect_->status() == QSoundEffect::Ready
            && !effect_->isPlaying()) effect_->play();
#else
        if (systemInhibited()) { stop(); return; }
        QApplication::beep();
#endif
    });
#ifdef MATTERLEAST_RINGTONE_MULTIMEDIA
    effect_ = new QSoundEffect(this);
    connect(effect_, &QSoundEffect::statusChanged, this, [this] {
        if (!pending_) return;
        if (effect_->status() == QSoundEffect::Ready) {
            pending_ = false;
            effect_->play();
        } else if (effect_->status() == QSoundEffect::Error) {
            pending_ = false;
            if (mode_ == Mode::Ring) QApplication::beep();
            else stop();
        }
    });
    connect(effect_, &QSoundEffect::playingChanged, this, [this] {
        if (!pending_ && !effect_->isPlaying() && mode_ != Mode::Ring)
            mode_ = Mode::Idle;
    });
#endif
}

QString DesktopSoundOutput::nativeFile(const SoundChoice& choice)
{
    if (!files_.isValid()) return {};
    QByteArray wav;
    if (choice.kind == SoundChoice::Tone) wav = tone(choice);
    else if (choice.kind == SoundChoice::File) wav = scaledFile(choice.file, choice.volume);
    if (wav.isEmpty()) return {};
    const auto key = QString::fromLatin1(QCryptographicHash::hash(wav, QCryptographicHash::Sha256).toHex());
    const auto path = files_.filePath(key + QStringLiteral(".wav"));
    if (QFileInfo::exists(path)) return path;
    // Preserve already-advertised paths until exit: a notification daemon
    // may open the sound asynchronously. Bound disk use across previews.
    if (QDir(files_.path()).entryList(QDir::Files).size() >= MaxPreparedFiles) return {};
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(wav) != wav.size() || !file.commit())
        return {};
    return path;
}

bool DesktopSoundOutput::start(const SoundChoice& choice, Mode mode)
{
    stop();
    if (choice.kind == SoundChoice::Silent || choice.kind == SoundChoice::Native) return false;
    const auto path = nativeFile(choice);
    if (path.isEmpty()) return false;
#ifdef MATTERLEAST_RINGTONE_MULTIMEDIA
    mode_ = mode;
    pending_ = true;
    effect_->setVolume(1.0);
    effect_->setSource(QUrl::fromLocalFile(path));
    if (pending_ && effect_->status() == QSoundEffect::Ready) {
        pending_ = false;
        effect_->play();
    }
    if (mode == Mode::Ring && mode_ == Mode::Ring)
        repeat_.start();
    return mode_ != Mode::Idle;
#else
    if (mode != Mode::Ring) return false;
    mode_ = mode;
    QApplication::beep();
    repeat_.start();
    return true;
#endif
}

void DesktopSoundOutput::stop()
{
    repeat_.stop();
    mode_ = Mode::Idle;
    pending_ = false;
#ifdef MATTERLEAST_RINGTONE_MULTIMEDIA
    if (effect_) effect_->stop();
#endif
}

void DesktopSoundOutput::playEvent(SoundEvent event)
{
    if (ringing_ || mode_ == Mode::Preview) return;
    const auto choice = resolveSound(event, savedSettings());
    if (choice.kind == SoundChoice::Silent || choice.kind == SoundChoice::Native || systemInhibited()) return;
    start(choice, Mode::Event);
}

bool DesktopSoundOutput::preview(SoundEvent event, const QVariantMap& draft)
{
    if (ringing_ || !canPreview()) return false;
    auto choice = resolveSound(event, draft);
    // The OS owns its default notification sound; it cannot be reproduced
    // locally. Preview the original quiet tone instead, only for this action.
    if (choice.kind == SoundChoice::Native) choice.kind = SoundChoice::Tone;
    return start(choice, Mode::Preview);
}

void DesktopSoundOutput::stopPreview()
{
    if (mode_ == Mode::Preview) stop();
}

void DesktopSoundOutput::setRinging(bool ringing)
{
    if (ringing_ == ringing) return;
    ringing_ = ringing;
    if (ringing) {
        stopPreview();
        if (systemInhibited()) return;
        const auto choice = resolveSound(SoundEvent::Ring, savedSettings());
        if (!start(choice, Mode::Ring) && choice.kind != SoundChoice::Silent)
            QApplication::beep();
    } else if (mode_ == Mode::Ring) {
        stop();
    }
}

} // namespace Mattermost
