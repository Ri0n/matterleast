// SPDX-License-Identifier: MIT
#include "ApplicationAppearance.h"
#include "graphics/AppearancePalette.h"
#include "options/AppearanceScheme.h"
#include "Settings.h"
#include "options/MLOptions.h"

#include <QApplication>
#include <QEvent>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QScopedValueRollback>
#include <QStyle>
#include <QStyleHints>
#include <QTimer>

namespace Mattermost {
namespace {
constexpr char ServerModeProperty[] = "_matterleast_serverColorMode";
constexpr char EffectiveSchemeProperty[] = "_matterleast_effectiveColorScheme";

class ApplicationAppearance final : public QObject
{
public:
    explicit ApplicationAppearance(QApplication& app)
        : QObject(&app), app_(app),
          systemDark_(app.palette().color(QPalette::Window).lightness() < 128)
    {
        AppearanceScheme::migrateDesktopMode();
        auto* options = MLOptions::instance();
        for (const auto* key : {APPEARANCE_DESKTOP_MODE, APPEARANCE_SYSTEM_LIGHT_SCHEME,
                                APPEARANCE_SYSTEM_DARK_SCHEME}) {
            auto* option = options->optionObject<QString>(
                key, QString::fromLatin1(APPEARANCE_SCHEME_DEFAULT));
            connect(option, &MLOptionObject::changed, this, [this] { scheduleApply(); });
        }
        auto* custom = options->optionObject<QString>(APPEARANCE_CUSTOM_SCHEMES);
        connect(custom, &MLOptionObject::changed, this, [this] { scheduleApply(); });
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
        // The signal precedes Qt's native palette update. Apply after it.
        connect(app.styleHints(), &QStyleHints::colorSchemeChanged, this,
                [this](Qt::ColorScheme) { scheduleApply(); });
#endif
        app.installEventFilter(this);
        apply();
    }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override
    {
        if (watched == &app_ && event->type() == QEvent::DynamicPropertyChange
            && static_cast<QDynamicPropertyChangeEvent*>(event)->propertyName() == ServerModeProperty
            && MLOptions::instance()->value<QString>(APPEARANCE_DESKTOP_MODE) == QLatin1String("server"))
            scheduleApply();
        if (!applying_) {
            if (watched == &app_ && event->type() == QEvent::ApplicationPaletteChange) {
                // Only an unmodified palette is evidence of the system mode.
                if (!overridden_)
                    systemDark_ = app_.palette().color(QPalette::Window).lightness() < 128;
                scheduleApply();
            } else if (event->type() == QEvent::ThemeChange) {
#if QT_VERSION < QT_VERSION_CHECK(6, 5, 0)
                // Legacy Qt has no independent color-scheme signal. Use the
                // style's native palette when a platform reports ThemeChange.
                if (app_.style())
                    systemDark_ = app_.style()->standardPalette().color(QPalette::Window).lightness() < 128;
#endif
                scheduleApply();
            }
        }
        return QObject::eventFilter(watched, event);
    }

private:
    void scheduleApply()
    {
        if (pending_)
            return;
        pending_ = true;
        QTimer::singleShot(0, this, [this] {
            pending_ = false;
            apply();
        });
    }

    void apply()
    {
        if (applying_)
            return;
        const QScopedValueRollback<bool> guard(applying_, true);
        auto* options = MLOptions::instance();
        const auto read = [options](const char* key) {
            return options->value<QString>(key, QString::fromLatin1(APPEARANCE_SCHEME_DEFAULT));
        };
        QString requested = read(APPEARANCE_DESKTOP_MODE);
        if (requested == QLatin1String("server"))
            requested = app_.property(ServerModeProperty).toString();
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
        // Observe the OS hint; never force it to the application's own mode.
        const auto systemScheme = app_.styleHints()->colorScheme();
        if (systemScheme != Qt::ColorScheme::Unknown)
            systemDark_ = systemScheme == Qt::ColorScheme::Dark;
#endif
        const auto effective = AppearanceScheme::desktopEffectiveScheme(requested,
            read(APPEARANCE_SYSTEM_LIGHT_SCHEME), read(APPEARANCE_SYSTEM_DARK_SCHEME), systemDark_);
        const bool custom = AppearanceScheme::isManualScheme(effective);
        // Publish before palette events: bubbles and wallpaper must resolve
        // the same scheme as the chrome, without rewriting persisted options.
        app_.setProperty(EffectiveSchemeProperty, effective);
        if (custom) {
            const auto palette = AppearancePalette::forScheme(effective).widgetPalette();
            overridden_ = true;
            if (app_.palette() != palette.resolve(app_.palette()))
                QApplication::setPalette(palette);
        } else if (overridden_) {
            overridden_ = false;
            QApplication::setPalette(QPalette());
        }
    }

    QApplication& app_;
    bool systemDark_ = false;
    bool overridden_ = false;
    bool applying_ = false;
    bool pending_ = false;
};
} // namespace

QString serverAppearanceMode(const QJsonArray& preferences)
{
    for (const auto& item : preferences) {
        const auto preference = item.toObject();
        if (preference.value("category").toString() != QLatin1String("theme")
            || !preference.value("name").toString().isEmpty())
            continue;
        const auto theme = QJsonDocument::fromJson(preference.value("value").toString().toUtf8()).object();
        const QColor background(theme.value("centerChannelBg").toString());
        if (background.isValid())
            return qGray(background.rgb()) < 128 ? QStringLiteral("dark") : QStringLiteral("light");
    }
    return QStringLiteral("default");
}

void updateServerAppearance(const QJsonArray& preferences)
{
    if (qApp) qApp->setProperty(ServerModeProperty, serverAppearanceMode(preferences));
}

void initializeApplicationAppearance(QApplication& app)
{
    new ApplicationAppearance(app);
}

QString effectiveApplicationColorScheme()
{
    if (qApp) {
        const auto effective = qApp->property(EffectiveSchemeProperty);
        if (effective.isValid())
            return effective.toString();
    }
    return MLOptions::instance()->value<QString>(
        APPEARANCE_SCHEME, QString::fromLatin1(APPEARANCE_SCHEME_DEFAULT));
}
} // namespace Mattermost
