// SPDX-License-Identifier: MIT
#include "terminal/Terminal.h"
#include <QCoreApplication>
#include <QSocketNotifier>
#include <QTimer>
#include <csignal>
#include <cstdio>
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
    auto draw = [&](const QString& label) { term.present({{0, 0, term.size().width(), label}}); };
    QSocketNotifier notifier(sigfd, QSocketNotifier::Read);
    QObject::connect(&notifier, &QSocketNotifier::activated, &app, [&] {
        signalfd_siginfo info{};
        if (::read(sigfd, &info, sizeof info) != sizeof info) return;
        if (info.ssi_signo == SIGWINCH) term.resize();
        else app.quit();
    });
    QObject::connect(&term, &Mattermost::Terminal::failed, &app, [] { QCoreApplication::exit(4); });
    QObject::connect(&term, &Mattermost::Terminal::keyPressed, &app, [&](Mattermost::Terminal::Key key) {
        if (key == Mattermost::Terminal::Key::Escape) app.quit();
    });
    QObject::connect(&term, &Mattermost::Terminal::textEntered, &app, [&](const QString& text) {
        if (text == QStringLiteral("Я")) draw(QStringLiteral("Unicode"));
        else if (text == QStringLiteral("b")) {
            for (int i = 0; i < 1500; ++i)
                draw(QString(70, i % 2 ? QLatin1Char('a') : QLatin1Char('b')));
            draw(QStringLiteral("Drained"));
        } else app.exit(5);
    });
    QObject::connect(&term, &Mattermost::Terminal::controlPressed, &app, [&](const QString& key) {
        if (key == QStringLiteral("s")) draw(QStringLiteral("Control"));
        else app.exit(7);
    });
    QObject::connect(&term, &Mattermost::Terminal::pasted, &app, [&](const QString& text) {
        if (text == QStringLiteral("x\n:quit")) draw(QStringLiteral("Pasted"));
        else app.exit(6);
    });
    QObject::connect(&term, &Mattermost::Terminal::resized, &app, [&] {
        if (term.size() == QSize(91, 27)) draw(QStringLiteral("Resized"));
    });
    if (!term.start()) return 3;
    std::fputs("StrayOut\n", stdout);
    std::fflush(stdout);
    std::fputs("StrayErr\n", stderr);
    draw(QStringLiteral("Ready"));
    const int result = app.exec();
    term.stop();
    return ::isatty(STDOUT_FILENO) ? result : 8;
}
