#pragma once

#include <QJsonObject>
#include <QJsonValue>
#include <QString>
#include <QVariantList>

namespace Mattermost {

// Shared text projection for the desktop and Quick structured post cards.
QString attachmentCardMarkdown(const QJsonObject& attachment);
QString structuredBlocksMarkdown(const QJsonValue& blocks);
QVariantList structuredPostCards(const QJsonObject& props);
bool hasStructuredButtonAction(const QJsonObject& props, const QString& action);

} // namespace Mattermost
