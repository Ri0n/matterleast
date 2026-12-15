// SPDX-License-Identifier: MIT
#include "SoundThemeFiles.h"

#include <cmath>
#include <QCryptographicHash>
#include <QDataStream>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QList>
#include <QDateTime>
#include <QSaveFile>
#include <QTemporaryDir>
#include <QtEndian>

namespace Mattermost {
namespace {

constexpr int Rate = 24000;
constexpr int MaxWavBytes = 8 * 1024 * 1024;

// Original, short, soft sine/chime motifs. These are not sampled system or
// third-party sounds. Synthesize only when a theme sound is first requested.
QByteArray tone(QString name)
{
    const bool minimal = name.startsWith(QLatin1String("minimal:"));
    if (minimal) name.remove(0, 8);
    struct Note { double hz; int startMs; int lengthMs; };
    QList<Note> notes;
    if (name == QLatin1String("message")) notes = {{660, 0, 150}};
    else if (name == QLatin1String("favorite")) notes = {{660, 0, 120}, {880, 95, 155}};
    else if (name == QLatin1String("mention")) notes = {{784, 0, 140}, {1046.5, 125, 165}};
    else if (name == QLatin1String("personalMention"))
        notes = {{784, 0, 105}, {988, 100, 105}, {1318.5, 200, 165}};
    else if (name == QLatin1String("ktalk"))
        notes = {{523.25, 0, 140}, {783.99, 0, 140}, {659.25, 180, 220}, {1046.5, 180, 220}};
    else if (name == QLatin1String("incomingCall"))
        notes = {{440, 0, 250}, {660, 250, 250}, {440, 550, 250}, {660, 800, 300}};
    else if (name == QLatin1String("sent")) notes = {{880, 0, 95}};
    else if (name == QLatin1String("missed")) notes = {{660, 0, 160}, {440, 160, 220}};
    else if (name == QLatin1String("declined"))
        notes = {{784, 0, 130}, {587, 125, 140}, {440, 260, 220}};
    else return {};
    if (minimal) {
        for (auto& note : notes) {
            note.hz *= 0.8;
            note.startMs = note.startMs * 2 / 3;
            note.lengthMs = note.lengthMs * 2 / 3;
        }
    }
    int duration = 0;
    for (const auto& note : notes)
        duration = qMax(duration, note.startMs + note.lengthMs);
    const int samples = (duration + 25) * Rate / 1000;
    QByteArray wav;
    wav.reserve(44 + samples * 2);
    QDataStream stream(&wav, QIODevice::WriteOnly);
    stream.setByteOrder(QDataStream::LittleEndian);
    stream.writeRawData("RIFF", 4);
    stream << quint32(36 + samples * 2);
    stream.writeRawData("WAVEfmt ", 8);
    stream << quint32(16) << quint16(1) << quint16(1) << quint32(Rate)
           << quint32(Rate * 2) << quint16(2) << quint16(16);
    stream.writeRawData("data", 4);
    stream << quint32(samples * 2);
    constexpr double Tau = 6.283185307179586;
    for (int i = 0; i < samples; ++i) {
        const double ms = double(i) * 1000 / Rate;
        double value = 0;
        for (const auto& note : notes) {
            const double t = ms - note.startMs;
            if (t < 0 || t >= note.lengthMs)
                continue;
            const double envelope = qMin(1.0, t / 12) * qMin(1.0, (note.lengthMs - t) / 45)
                * std::exp(-t / 140);
            const double phase = Tau * note.hz * t / 1000;
            value += envelope * (0.28 * std::sin(phase) + 0.045 * std::sin(2 * phase));
        }
        stream << qint16(std::lround(std::clamp(value, -1.0, 1.0) * 32767));
    }
    return wav;
}

// Accept bounded uncompressed 16-bit PCM mono/stereo WAV. Parse chunk
// boundaries rather than assuming a 44-byte header (metadata chunks occur
// in ordinary exported WAV files). Reject inconsistent lengths and formats.
bool scaleWav(QByteArray& wav, int volume)
{
    if (wav.size() < 44 || wav.size() > MaxWavBytes || wav.left(4) != "RIFF"
        || wav.mid(8, 4) != "WAVE")
        return false;
    const int size = int(wav.size());
    const auto* bytes = wav.constData();
    if (qFromLittleEndian<quint32>(bytes + 4) != quint32(size - 8))
        return false;
    int formatOffset = -1, dataOffset = -1, dataSize = 0;
    int pos = 12;
    for (; pos <= size - 8;) {
        const quint32 length = qFromLittleEndian<quint32>(bytes + pos + 4);
        const int start = pos + 8;
        if (length > quint32(size - start))
            return false;
        const int end = start + int(length);
        if ((length & 1u) && end == size)
            return false;
        if (wav.mid(pos, 4) == "fmt ") {
            if (formatOffset >= 0 || length < 16) return false;
            formatOffset = start;
        } else if (wav.mid(pos, 4) == "data") {
            if (dataOffset >= 0) return false;
            dataOffset = start;
            dataSize = int(length);
        }
        pos = end + int(length & 1u);
    }
    if (pos != size || formatOffset < 0 || dataOffset < 0 || dataSize == 0)
        return false;
    const auto* fmt = bytes + formatOffset;
    const auto channels = qFromLittleEndian<quint16>(fmt + 2);
    const auto rate = qFromLittleEndian<quint32>(fmt + 4);
    const auto align = qFromLittleEndian<quint16>(fmt + 12);
    if (qFromLittleEndian<quint16>(fmt) != 1 || (channels != 1 && channels != 2)
        || rate < 8000 || rate > 192000 || align != channels * 2
        || qFromLittleEndian<quint16>(fmt + 14) != 16
        || qFromLittleEndian<quint32>(fmt + 8) != rate * align
        || dataSize % align || quint64(dataSize) > quint64(rate) * align * 30)
        return false;
    auto* pcm = wav.data() + dataOffset;
    for (int offset = 0; offset < dataSize; offset += 2) {
        const auto sample = qFromLittleEndian<qint16>(pcm + offset);
        qToLittleEndian<qint16>(qint16(int(sample) * volume / 100), pcm + offset);
    }
    return true;
}

struct SoundFiles {
    QTemporaryDir directory;
    QHash<QString, QString> paths;
};

} // namespace

QString soundFileForChoice(const SoundChoice& choice)
{
    if (choice.kind != SoundChoice::File || choice.volume <= 0 || choice.source.isEmpty())
        return {};
    static SoundFiles files;
    if (!files.directory.isValid())
        return {};
    const bool builtin = choice.source.startsWith(QLatin1String("builtin:"));
    const QFileInfo info(choice.source);
    if (!builtin && ((!info.isAbsolute() && choice.source != QLatin1String(":/sounds/incoming-call.wav"))
        || !info.isFile() || info.size() > MaxWavBytes))
        return {};
    const int volume = std::clamp(choice.volume, 0, 100);
    const QString key = choice.source + QLatin1Char('|') + QString::number(volume)
        + QLatin1Char('|') + QString::number(builtin ? 0 : info.size())
        + QLatin1Char('|') + QString::number(builtin ? 0 : info.lastModified().toMSecsSinceEpoch());
    const auto cached = files.paths.constFind(key);
    if (cached != files.paths.cend() && QFileInfo::exists(*cached))
        return *cached;
    QByteArray bytes;
    if (builtin) {
        bytes = tone(choice.source.mid(8));
    } else {
        QFile input(choice.source);
        if (!input.open(QIODevice::ReadOnly)) return {};
        bytes = input.read(MaxWavBytes + 1);
    }
    if (!scaleWav(bytes, volume))
        return {};
    // Keep previously handed-off paths valid until process exit. Bound the
    // lookup index; changing a custom setting never invalidates a popup
    // already queued in the native notification service.
    const QString path = files.directory.filePath(
        QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex())
        + QStringLiteral(".wav"));
    if (!QFileInfo::exists(path)) {
        QSaveFile output(path);
        if (!output.open(QIODevice::WriteOnly) || output.write(bytes) != bytes.size() || !output.commit())
            return {};
    }
    if (files.paths.size() >= 128)
        files.paths.erase(files.paths.begin());
    files.paths.insert(key, path);
    return path;
}

} // namespace Mattermost
