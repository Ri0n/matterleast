#include "RankedEmojiPresentation.h"

#include <QIcon>
#include <QPixmap>
#include <QPushButton>
#include <QImageReader>

#include "backend/emoji/EmojiRegistry.h"
#include "ui/EmojiPresentation.h"
#include "ui/EmojiRaster.h"
#include "ui/HoverEmoji.h"

namespace Mattermost::RankedEmojiPresentation {
namespace {

bool isRenderable(EmojiRegistry& registry, const QString& name)
{
    const auto emoji = registry.resolveByName(name);
    if (!emoji) {
        return false;
    }

    const QString source = EmojiRaster::sourcePath(EmojiRegistry::presentationImagePath(*emoji));
    if (source.isEmpty()) {
        return !emoji->unicodeString.trimmed().isEmpty();
    }
    QImageReader reader(source);
    reader.setDecideFormatFromContent(true);
    return reader.canRead();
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

    const QString source = EmojiRaster::sourcePath(EmojiRegistry::presentationImagePath(*emoji));
    if (!source.isEmpty()) {
        const QString smoothed = EmojiRaster::smoothedPath(source, QSize(20, 20));
        QImageReader reader(smoothed.isEmpty() ? source : smoothed);
        reader.setDecideFormatFromContent(true);
        const QPixmap pixmap = QPixmap::fromImage(reader.read());
        if (pixmap.isNull()) {
            return false;
        }
        const QIcon still(pixmap);
        button.setIcon(still);
        button.setIconSize(QSize(20, 20));
        HoverEmoji::bind(&button, source, button.iconSize(),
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
