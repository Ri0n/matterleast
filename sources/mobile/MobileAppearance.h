// SPDX-License-Identifier: MIT
#pragma once
#include <QObject>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>
#include "graphics/AppearancePalette.h"
#include "options/AppearanceScheme.h"
#include "options/MLOptions.h"
#include "Settings.h"

namespace Mattermost {

class MobileAppearance final : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON
public:
    Q_PROPERTY(int emojiAnimationMode READ emojiAnimationMode NOTIFY revisionChanged)
    Q_PROPERTY(bool showUnreadInCollapsed READ showUnreadInCollapsed NOTIFY revisionChanged)
    Q_PROPERTY(int revision READ revision NOTIFY revisionChanged)
    explicit MobileAppearance(QObject* parent = nullptr) : QObject(parent)
    {
        auto* option = MLOptions::instance()->optionObject<QString>(APPEARANCE_CUSTOM_SCHEMES);
        connect(option, &MLOptionObject::changed, this, [this] {
            ++revision_;
            emit revisionChanged();
        });
        const auto changed = [this] { ++revision_; emit revisionChanged(); };
        connect(MLOptions::instance()->optionObject<int>(EMOJI_ANIMATION_MODE, EMOJI_ANIMATION_MODE_DEFAULT),
                &MLOptionObject::changed, this, changed);
        connect(MLOptions::instance()->optionObject<bool>(SHOW_UNREAD_IN_COLLAPSED, false),
                &MLOptionObject::changed, this, changed);
    }
    int emojiAnimationMode() const { return MLOptions::instance()->value<int>(EMOJI_ANIMATION_MODE, EMOJI_ANIMATION_MODE_DEFAULT); }
    bool showUnreadInCollapsed() const { return MLOptions::instance()->value<bool>(SHOW_UNREAD_IN_COLLAPSED, false); }
    int revision() const { return revision_; }
    Q_INVOKABLE QColor receiptColor(const QColor& preferred, const QColor& background) const
    {
        return AppearancePalette::receiptColor(preferred, background);
    }

    Q_INVOKABLE QColor structuredCardAccent(const QString& color, const QColor& fallback,
                                            const QColor& background) const
    {
        const QColor requested(color);
        return requested.isValid() && requested.alpha() > 0
            ? AppearancePalette::receiptColor(requested, background) : fallback;
    }

    Q_INVOKABLE QVariantMap colors(const QString& scheme) const
    {
        const auto p = AppearancePalette::mobileForScheme(scheme);
        return {{"dark", AppearanceScheme::isDarkScheme(scheme)}, {"windowBackground", p.window}, {"surface", p.surface},
                {"headerBackground", p.header}, {"headerText", p.headerText},
                {"primaryText", p.text}, {"secondaryText", p.muted},
                {"placeholderText", p.placeholder}, {"senderText", p.link},
                {"accent", p.accent}, {"accentText", p.accentText},
                {"divider", p.divider}, {"avatarPlaceholder", p.avatar},
                {"chatBackground", p.chat.background}, {"incomingBubble", p.chat.incoming},
                {"outgoingBubble", p.chat.outgoing}, {"chatPatternOpacity", p.chat.patternOpacity}};
    }

signals:
    void revisionChanged();

private:
    int revision_ = 0;
};

} // namespace Mattermost
