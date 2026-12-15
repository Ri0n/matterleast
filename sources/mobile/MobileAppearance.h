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
    Q_PROPERTY(int revision READ revision NOTIFY revisionChanged)
    explicit MobileAppearance(QObject* parent = nullptr) : QObject(parent)
    {
        auto* option = MLOptions::instance()->optionObject<QString>(APPEARANCE_CUSTOM_SCHEMES);
        connect(option, &MLOptionObject::changed, this, [this] {
            ++revision_;
            emit revisionChanged();
        });
    }
    int revision() const { return revision_; }
    Q_INVOKABLE QColor receiptColor(const QColor& preferred, const QColor& background) const
    {
        return AppearancePalette::receiptColor(preferred, background);
    }

    Q_INVOKABLE QVariantMap colors(const QString& scheme) const
    {
        const auto p = AppearancePalette::forScheme(scheme);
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
