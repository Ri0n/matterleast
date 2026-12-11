#pragma once

#include <QDebug>
#include <QLoggingCategory>
#include <QString>
#include <QtGlobal>
#include <cstring>

namespace Mattermost {

inline bool verboseLoggingRequested(int argc, char* const argv[])
{
    if (qEnvironmentVariableIntValue("MATTERLEAST_DEBUG") == 1)
        return true;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--") == 0)
            break;
        if (std::strcmp(argv[i], "--debug-log") == 0)
            return true;
    }
    return false;
}

// Filter before Qt constructs the message, preserving native output and
// warnings/errors. QT_LOGGING_RULES retains Qt's normal higher precedence.
// Keep third-party debug/info quiet even in broad MatterLeast debug mode.
inline void configureApplicationLogging(bool verbose = false)
{
    qSetMessagePattern(QStringLiteral(
        "[%{time process}s] %{if-category}%{category}: %{endif}%{message}"));
    QString rules = QStringLiteral("*.debug=false\n*.info=false");
    if (verbose)
        rules += QStringLiteral("\ndefault.debug=true\ndefault.info=true"
                                "\nmattermost.*.debug=true\nmattermost.*.info=true");
    QLoggingCategory::setFilterRules(rules);
}

} // namespace Mattermost
