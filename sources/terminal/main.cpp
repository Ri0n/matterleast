// SPDX-License-Identifier: MIT
#include "Terminal.h"
#include <QCommandLineParser>
#include <QCoreApplication>
#include <cstdio>

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("matterleast-tui"));
    app.setApplicationVersion(QStringLiteral(MATTERLEAST_BUILD_VERSION));
    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("MatterLeast terminal client (development build)"));
    parser.addHelpOption();
    parser.addVersionOption();
    if (!parser.parse(app.arguments()) || !parser.positionalArguments().isEmpty()) {
        std::fputs("Invalid arguments. Run matterleast-tui --help.\n", stderr);
        return 2;
    }
    if (parser.isSet(QStringLiteral("help"))) parser.showHelp();
    if (parser.isSet(QStringLiteral("version"))) parser.showVersion();
    if (!Mattermost::Terminal::available()) {
        std::fputs("An interactive UTF-8 terminal is required.\n", stderr);
        return 3;
    }
    std::fputs("Development build: account access is not implemented yet.\n", stderr);
    return 1;
}
