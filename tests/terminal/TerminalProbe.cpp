// SPDX-License-Identifier: MIT
#include "terminal/Terminal.h"
#include <QCoreApplication>
#include <QSocketNotifier>
#include <QTimer>
#include <csignal>
#include <sys/signalfd.h>
#include <unistd.h>

int main(int argc, char** argv)
{
    sigset_t mask;
    sigemptyset(&mask);
    sigaddset(&mask, SIGWINCH);
    sigaddset(&mask, SIGTERM);
    if (sigprocmask(SIG_BLOCK, &mask, nullptr)) return 1;
    const int sigfd = signalfd(-1, &mask, SFD_NONBLOCK | SFD_CLOEXEC);
    if (sigfd < 0) return 2;
    QCoreApplication app(argc, argv);
    Mattermost::Terminal term;
    QSocketNotifier notifier(sigfd, QSocketNotifier::Read);
    QObject::connect(&notifier, &QSocketNotifier::activated, &app, [&] {
        signalfd_siginfo info{};
        if (::read(sigfd, &info, sizeof info) != sizeof info) return;
        if (info.ssi_signo == SIGWINCH) term.resize();
        else app.quit();
    });
    QObject::connect(&term, &Mattermost::Terminal::failed, &app, [] { QCoreApplication::exit(4); });
    QObject::connect(&term, &Mattermost::Terminal::escapePressed, &app, &QCoreApplication::quit);
    QObject::connect(&term, &Mattermost::Terminal::textEntered, &app, [&](const QString& text) {
        if (text == QStringLiteral("Я")) term.drawLabel(QStringLiteral("Unicode"));
        else if (text == QStringLiteral("b")) {
            for (int i = 0; i < 1500; ++i)
                term.drawLabel(QString(70, i % 2 ? QLatin1Char('a') : QLatin1Char('b')));
            term.drawLabel(QStringLiteral("Drained"));
        } else app.exit(5);
    });
    QObject::connect(&term, &Mattermost::Terminal::controlPressed, &app, [&](const QString& key) {
        if (key == QStringLiteral("s")) term.drawLabel(QStringLiteral("Control"));
        else app.exit(7);
    });
    QObject::connect(&term, &Mattermost::Terminal::pasted, &app, [&](const QString& text) {
        if (text == QStringLiteral("x\n:quit")) term.drawLabel(QStringLiteral("Pasted"));
        else app.exit(6);
    });
    QObject::connect(&term, &Mattermost::Terminal::resized, &app, [&] {
        if (term.size() == QSize(91, 27)) term.drawLabel(QStringLiteral("Resized"));
    });
    if (!term.start()) return 3;
    term.drawLabel(QStringLiteral("Ready"));
    return app.exec();
}
