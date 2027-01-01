// SPDX-License-Identifier: MIT
#include "AppearanceCatalog.h"
#include "MLOptions.h"
#include "Settings.h"

#include <QCoreApplication>
#include <QJsonDocument>
#include <QJsonArray>
#include <QRegularExpression>

namespace Mattermost {

const QStringList& AppearanceCatalog::builtinIds()
{
    static const QStringList values{"light", "dark", "nordic", "forest", "twilight", "lagoon", "sandstone", "lavender", "amber-dusk"};
    return values;
}

QString AppearanceCatalog::builtinName(const QString& id)
{
    const auto tr = [](const char* name) { return QCoreApplication::translate("ApplicationSettings", name); };
    if (id == QLatin1String("light")) return tr(QT_TRANSLATE_NOOP("ApplicationSettings", "Light"));
    if (id == QLatin1String("dark")) return tr(QT_TRANSLATE_NOOP("ApplicationSettings", "Dark"));
    if (id == QLatin1String("nordic")) return tr(QT_TRANSLATE_NOOP("ApplicationSettings", "Nordic"));
    if (id == QLatin1String("forest")) return tr(QT_TRANSLATE_NOOP("ApplicationSettings", "Forest"));
    if (id == QLatin1String("twilight")) return tr(QT_TRANSLATE_NOOP("ApplicationSettings", "Twilight"));
    if (id == QLatin1String("amber-dusk")) return tr(QT_TRANSLATE_NOOP("ApplicationSettings", "Amber Dusk"));
    if (id == QLatin1String("lagoon")) return tr(QT_TRANSLATE_NOOP("ApplicationSettings", "Lagoon"));
    if (id == QLatin1String("sandstone")) return tr(QT_TRANSLATE_NOOP("ApplicationSettings", "Sandstone"));
    if (id == QLatin1String("lavender")) return tr(QT_TRANSLATE_NOOP("ApplicationSettings", "Lavender"));
    return {};
}

bool AppearanceCatalog::builtinDark(const QString& id)
{
    return id != QLatin1String("light") && id != QLatin1String("lagoon")
        && id != QLatin1String("sandstone") && id != QLatin1String("lavender");
}

bool AppearanceCatalog::validEntry(const QJsonObject& entry)
{
    const auto name = entry.value("name").toString();
    if (name.trimmed().isEmpty() || name.size() > 100 || !entry.value("dark").isBool())
        return false;
    static const QRegularExpression color(QStringLiteral("^#[0-9a-fA-F]{6}$"));
    const auto colors = entry.value("colors").toObject();
    const auto chat = entry.value("chat").toObject();
    bool valid = true;
    visitColors([&](ColorGroup group, const char* key, const char*, auto) {
        const auto& source = group == ColorGroup::Chat ? chat : colors;
        if (group == ColorGroup::Sidebar && !source.contains(key)) return;
        const auto value = source.value(key).toString();
        if (value.size() != 7 || !color.match(value).hasMatch()) valid = false;
    });
    if (!valid) return false;
    const auto enabled = colors.value("lowContrastFocus");
    if (!enabled.isUndefined() && !enabled.isBool()) return false;
    if (enabled.toBool() || colors.contains("hover") || colors.contains("selection")) {
        static const QRegularExpression highlight(QStringLiteral("^#[0-9a-fA-F]{6}([0-9a-fA-F]{2})?\\z"));
        for (const auto& key : {QStringLiteral("hover"), QStringLiteral("selection")}) {
            const auto value = colors.value(key).toString();
            if (!highlight.match(value).hasMatch()) return false;
        }
    }
    const auto randomColors = chat.value("randomThreadColors");
    if (!randomColors.isUndefined() && !randomColors.isBool()) return false;
    if (chat.contains("threadAccents")) {
        const auto accents = chat.value("threadAccents").toArray();
        if (accents.size() > 64) return false;
        for (const auto& accent : accents)
            if (!color.match(accent.toString()).hasMatch()) return false;
    }
    const auto tint = chat.value("threadBackgroundOpacity");
    if (!tint.isUndefined() && (tint.toDouble(-1) < 0 || tint.toDouble() > 1)) return false;
    const auto opacity = chat.value("patternOpacity");
    return opacity.isDouble()
        && opacity.toDouble() >= 0.0 && opacity.toDouble() <= 1.0;
}

bool AppearanceCatalog::validId(const QString& id)
{
    static const QRegularExpression custom(QStringLiteral("^custom-[a-z0-9-]{1,64}$"));
    const auto match = custom.match(id);
    return builtinIds().contains(id) || (match.hasMatch() && match.capturedLength() == id.size());
}

AppearanceCatalog AppearanceCatalog::fromJson(const QString& json)
{
    AppearanceCatalog catalog;
    if (json.size() > 1024 * 1024)
        return catalog;
    const auto root = QJsonDocument::fromJson(json.toUtf8()).object();
    if (root.value("version").toInt() != 1)
        return catalog;
    const auto entries = root.value("schemes").toObject();
    for (auto it = entries.begin(); it != entries.end(); ++it)
        catalog.setEntry(it.key(), it.value().toObject());
    return catalog;
}

const AppearanceCatalog& AppearanceCatalog::current()
{
    // The shared appearance clients and settings forms live on the GUI thread.
    // Cache the validated catalog, not a persistent-storage read per rendered post.
    static auto* option = MLOptions::instance()->optionObject<QString>(APPEARANCE_CUSTOM_SCHEMES);
    static QString last;
    static AppearanceCatalog catalog;
    const auto json = option->value().toString();
    if (last != json) {
        catalog = fromJson(json);
        last = json;
    }
    return catalog;
}

QString AppearanceCatalog::toJson() const
{
    QJsonObject schemes;
    for (auto it = entries_.cbegin(); it != entries_.cend(); ++it)
        schemes.insert(it.key(), it.value());
    return QString::fromUtf8(QJsonDocument(QJsonObject{{"version", 1}, {"schemes", schemes}})
                                 .toJson(QJsonDocument::Compact));
}

QStringList AppearanceCatalog::ids() const
{
    auto result = builtinIds();
    auto custom = entries_.keys();
    for (const auto& id : result)
        custom.removeAll(id);
    result += custom;
    return result;
}

bool AppearanceCatalog::contains(const QString& id) const
{
    return entries_.contains(id) || builtinIds().contains(id);
}

bool AppearanceCatalog::dark(const QString& id) const
{
    return entries_.contains(id) ? entries_.value(id).value("dark").toBool() : builtinDark(id);
}

QString AppearanceCatalog::name(const QString& id) const
{
    if (builtinIds().contains(id))
        return builtinName(id);
    return entries_.value(id).value("name").toString();
}

bool AppearanceCatalog::setEntry(const QString& id, const QJsonObject& entry)
{
    if (!validId(id) || !validEntry(entry) || (!entries_.contains(id) && entries_.size() >= 128))
        return false;
    // Strip unrecognized fields so import/export and persistence remain bounded.
    QJsonObject colors, chat;
    const auto sourceColors = entry.value("colors").toObject();
    const auto source = entry.value("chat").toObject();
    visitColors([&](ColorGroup group, const char* key, const char*, auto) {
        if (group == ColorGroup::Chat)
            chat.insert(key, source.value(key));
        else if (sourceColors.contains(key))
            colors.insert(key, sourceColors.value(key));
    });
    for (const auto& key : {QStringLiteral("hover"), QStringLiteral("selection"), QStringLiteral("lowContrastFocus")})
        if (sourceColors.contains(key)) colors.insert(key, sourceColors.value(key));
    chat.insert("patternOpacity", source.value("patternOpacity"));
    for (const auto& key : {QStringLiteral("threadAccents"), QStringLiteral("threadBackgroundOpacity"),
                            QStringLiteral("randomThreadColors")})
        if (source.contains(key)) chat.insert(key, source.value(key));
    entries_.insert(id, QJsonObject{{"name", entry.value("name").toString().trimmed()},
        {"dark", entry.value("dark")}, {"colors", colors}, {"chat", chat}});
    return true;
}

QVariantList AppearanceCatalog::choices(int darkFilter) const
{
    QVariantList choices;
    for (const auto& id : ids()) {
        if (darkFilter < 0 || int(dark(id)) == darkFilter)
            choices.append(QVariantMap{{"title", name(id)}, {"value", id}});
    }
    return choices;
}

} // namespace Mattermost
