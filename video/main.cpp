#include <QGuiApplication>
#include <QMediaPlayer>
#include <QVideoSink>
#include <QVideoFrame>
#include <QImage>
#include <QTimer>
#include <QDir>
#include <QFileInfo>
#include <windows.h>
int main(int argc, char **argv)
{
    qputenv("QT_MEDIA_BACKEND", "ffmpeg");
    QGuiApplication app(argc, argv);
    for (auto name : {L"vcruntime140.dll", L"msvcp140.dll", L"vcruntime140_1.dll"}) {
        wchar_t file[MAX_PATH];
        auto module = GetModuleHandleW(name);
        if (!module || !GetModuleFileNameW(module, file, MAX_PATH)) return 4;
        qInfo() << QString::fromWCharArray(file);
        if (QFileInfo(QString::fromWCharArray(file)).absolutePath().compare(
                app.applicationDirPath(), Qt::CaseInsensitive) != 0) return 5;
    }
    QVideoSink sink;
    QMediaPlayer player;
    player.setVideoSink(&sink);
    int frames = 0;
    QObject::connect(&sink, &QVideoSink::videoFrameChanged, &app, [&](const QVideoFrame &frame) {
        auto img = frame.toImage();
        if (img.size() == QSize(96,64) && img.pixelColor(45,32).blue() > 200 && ++frames == 5) {
            qInfo() << "Verified five blue H.264 frames";
            app.exit(0);
        }
    });
    player.setSource(QUrl::fromLocalFile(QDir::current().absoluteFilePath("clip.mp4")));
    QTimer::singleShot(15000, &app, [&] { qWarning() << player.errorString(); app.exit(2); });
    QTimer::singleShot(0, &player, &QMediaPlayer::play);
    return app.exec();
}