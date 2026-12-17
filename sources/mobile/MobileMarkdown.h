// Copyright (c) 2026 Sergei Ilinykh
// SPDX-License-Identifier: MIT
#pragma once

#include <QColor>
#include <QFont>
#include <QObject>
#include <QString>
#include <QVariantMap>
#include <QVariantList>
#include <QtQml/qqmlregistration.h>

namespace Mattermost {

// Thin Quick adapter to the shared desktop renderer. No parsing rules here.
class MobileMarkdown final : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON
public:
    using QObject::QObject;
    Q_INVOKABLE QString displayLabel(const QString& text, const QFont& font) const;
    Q_INVOKABLE QString render(const QString& message, const QFont& font,
                               const QColor& textColor, const QColor& linkColor,
                               const QVariantMap& groupMentionIds = {}, QObject* emojiRegistry = nullptr,
                               quint64 emojiRevision = 0) const;
    Q_INVOKABLE QVariantMap project(const QString& message, const QVariantList& media,
        const QFont& font, const QColor& textColor, const QColor& linkColor,
        const QVariantMap& groupMentionIds = {}, const QString& teamName = {},
        QObject* emojiRegistry = nullptr, quint64 emojiRevision = 0,
        QObject* mentionAccount = nullptr, quint64 mentionNameRevision = 0) const;
    Q_INVOKABLE QVariantMap projectDraft(const QString& message, const QVariantList& imageFlags,
        const QFont& font, const QColor& textColor, const QColor& linkColor,
        QObject* emojiRegistry = nullptr) const;
    // Use the actual laid-out Quick document, not a second wrap algorithm.
    Q_INVOKABLE QVariantList animationPlacements(QObject* quickDocument,
                                                const QVariantMap& animations) const;
    Q_INVOKABLE bool openLink(const QString& link) const;
};

} // namespace Mattermost
