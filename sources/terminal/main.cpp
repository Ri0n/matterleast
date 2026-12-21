// SPDX-License-Identifier: MIT
#include "Terminal.h"
#include "ProfileLock.h"
#include "options/StorageProfile.h"
#include <QCommandLineParser>
#include <QCoreApplication>
#include "Shell.h"
#include "application/ApplicationTranslations.h"
#include <QLocale>
#include <memory>
#include "application/ApplicationRuntime.h"
#include "crypto/CryptoInitializer.h"
#include <QSocketNotifier>
#include <cstdio>
#include <csignal>
#include <sys/signalfd.h>
#include <unistd.h>

namespace {
// Block before Qt starts any worker threads. Only the event loop handles signals.
struct Signals {
    int fd = -1;
    Signals()
    {
        sigset_t mask;
        sigemptyset(&mask);
        for (int sig : {SIGINT, SIGTERM, SIGHUP, SIGWINCH, SIGTSTP, SIGCONT})
            sigaddset(&mask, sig);
        if (!sigprocmask(SIG_BLOCK, &mask, nullptr))
            fd = signalfd(-1, &mask, SFD_NONBLOCK | SFD_CLOEXEC);
    }
    ~Signals() { if (fd >= 0) ::close(fd); }
};
}

int main(int argc, char** argv)
{
    Signals signalsFd;
    // Keep the lock through destruction of application-owned writers.
    Mattermost::ProfileLock profileLock;
    QCoreApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("matterleast-tui"));
    app.setApplicationVersion(QStringLiteral(MATTERLEAST_BUILD_VERSION));
    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("MatterLeast terminal client (development build)"));
    const QCommandLineOption profile(QStringLiteral("profile"),
        QStringLiteral("Isolated local storage name (default: default)."), QStringLiteral("name"),
        QStringLiteral("default"));
    parser.addOption(profile);
    QCommandLineOption language(QStringLiteral("language"), QStringLiteral("UI language (en or ru)"), QStringLiteral("code"));
    parser.addOption(language);
    parser.addOption(QCommandLineOption(QStringLiteral("no-color"), QStringLiteral("Disable terminal colors")));
    parser.addOption(QCommandLineOption(QStringLiteral("diagnostics"), QStringLiteral("Report terminal capabilities and exit")));
    parser.addHelpOption();
    parser.addVersionOption();
    if (!parser.parse(app.arguments()) || !parser.positionalArguments().isEmpty()) {
        std::fputs("Invalid arguments. Run matterleast-tui --help.\n", stderr);
        return 2;
    }
    if (parser.isSet(QStringLiteral("help"))) parser.showHelp();
    if (parser.isSet(QStringLiteral("version"))) parser.showVersion();
    if (parser.values(profile).size() > 1 || !Mattermost::StorageProfile::installTerminal(parser.value(profile))) {
        std::fputs("Invalid --profile. Use 1-32 lowercase letters, digits, '_' or '-', starting with a letter or digit.\n", stderr);
        return 2;
    }
    const auto lang = parser.value(language);
    if (!lang.isEmpty() && lang != "en" && lang != "ru") return 2;
    if (parser.isSet("no-color")) qputenv("NO_COLOR", "1");
    if (parser.isSet("diagnostics")) {
        std::printf("Qt %s   UTF-8 tty %s   colors %s   mouse %s\n", qVersion(),
            Mattermost::Terminal::available() ? "yes" : "no", qEnvironmentVariableIsSet("NO_COLOR") ? "off" : "auto",
            qEnvironmentVariableIsSet("MATTERLEAST_NO_MOUSE") ? "off" : "on");
        return 0;
    }
    if (!Mattermost::Terminal::available()) {
        std::fputs("An interactive UTF-8 terminal is required.\n", stderr);
        return 3;
    }
    switch (profileLock.acquire()) {
    case Mattermost::ProfileLock::Result::Busy:
        std::fputs("This terminal profile is already in use. Choose another --profile.\n", stderr);
        return 4;
    case Mattermost::ProfileLock::Result::StorageError:
        std::fputs("Cannot prepare or lock terminal profile storage.\n", stderr);
        return 5;
    case Mattermost::ProfileLock::Result::Acquired:
        break;
    }
    if (signalsFd.fd < 0) return 1;
    // Qt diagnostics can contain untrusted text. Never interleave them with the TTY.
    qInstallMessageHandler([](QtMsgType, const QMessageLogContext&, const QString&) {});
    using namespace Mattermost;
    std::unique_ptr<ApplicationTranslations> translations;
    if (lang.isEmpty()) translations = std::make_unique<ApplicationTranslations>();
    else translations = std::make_unique<ApplicationTranslations>(QLocale::system(), lang);
    initializeCrypto();
    ApplicationRuntime runtime;
    runtime.initialize();
    Terminal term;
    Shell shell(runtime, term);
    QSocketNotifier events(signalsFd.fd, QSocketNotifier::Read);
    QObject::connect(&events, &QSocketNotifier::activated, &app, [&] {
        signalfd_siginfo info{};
        while (::read(signalsFd.fd, &info, sizeof info) == sizeof info) {
            switch (info.ssi_signo) {
            case SIGWINCH: term.resize(); break;
            case SIGTSTP:
                runtime.activity().forgetInput();
                shell.suspend();
                term.stop();
                ::raise(SIGSTOP);
                break;
            case SIGCONT:
                if (!term.size().isValid()) {
                    if (!term.start()) return app.exit(1);
                    runtime.accounts().onNetworkChanged();
                    shell.refresh();
                }
                break;
            default: shell.flushDraft(); return app.quit();
            }
        }
    });
    QObject::connect(&term, &Terminal::failed, &app, [&] { app.exit(1); });
    if (!term.start() || !shell.start()) {
        term.stop();
        std::fputs("Cannot start the terminal client. Check the foreground TTY.\n", stderr);
        return 1;
    }
    return app.exec();
}
