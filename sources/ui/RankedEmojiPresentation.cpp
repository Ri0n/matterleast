#include "RankedEmojiPresentation.h"

#include <QIcon>
#include <QPixmap>
#include <QPushButton>
#include <QRegularExpression>

#include "backend/emoji/EmojiRegistry.h"
#include "ui/EmojiPresentation.h"
#include "ui/EmojiRaster.h"
#include "ui/HoverEmoji.h"

namespace Mattermost::RankedEmojiPresentation {
namespace {

QString customEmojiSource(const QString& presentation)
{
    static const QRegularExpression sourceExpression(
        QStringLiteral(R"(\bsrc\s*=\s*["']([^"']+)["'])"),
        QRegularExpression::CaseInsensitiveOption);
    const QRegularExpressionMatch match = sourceExpression.match(presentation);
    return match.hasMatch() ? match.captured(1) : QString();
}

QString pixmapPath(QString source)
{
    if (source.startsWith(QStringLiteral("qrc://"))) {
        source = QStringLiteral(":/") + source.mid(6);
    }
    return EmojiPresentation::imagePath(source);
}

bool isRenderable(EmojiRegistry& registry, const QString& name)
{
    const auto emoji = registry.resolveByName(name);
    if (!emoji) {
        return false;
    }

    const QString source = customEmojiSource(emoji->unicodeString);
    if (source.isEmpty()) {
        return !emoji->unicodeString.trimmed().isEmpty();
    }
    return !QPixmap(pixmapPath(source)).isNull();
}

} // namespace

QStringList renderableNames(EmojiRegistry& registry, const QStringList& names)
{
    QStringList result;
    result.reserve(names.size());
    for (const QString& name : names) {
        if (isRenderable(registry, name)) {
            result.push_back(name);
        }
    }
    return result;
}

bool configureButton(EmojiRegistry& registry, QPushButton& button,
                     const QString& name)
{
    HoverEmoji::clear(&button);
    const auto emoji = registry.resolveByName(name);
    if (!emoji) {
        return false;
    }

    const QString source = customEmojiSource(emoji->unicodeString);
    if (!source.isEmpty()) {
        const QString original = pixmapPath(source);
        const QString smoothed = EmojiRaster::smoothedPath(original, QSize(20, 20));
        const QPixmap pixmap(smoothed.isEmpty() ? original : smoothed);
        if (pixmap.isNull()) {
            return false;
        }
        const QIcon still(pixmap);
        button.setIcon(still);
        button.setIconSize(QSize(20, 20));
        HoverEmoji::bind(&button, original, button.iconSize(),
                         [&button, still](const QPixmap& frame) {
            button.setIcon(frame.isNull() ? still : QIcon(frame));
        });
    } else {
        const QString text = emoji->unicodeString.trimmed();
        if (text.isEmpty()) {
            return false;
        }
        button.setText(text);
        button.setFont(EmojiPresentation::fontForMode(
            button.font(), EmojiPresentation::Mode::Reaction));
    }

    button.setToolTip(QStringLiteral(":%1:").arg(name));
    return true;
}

} // namespace Mattermost::RankedEmojiPresentation
