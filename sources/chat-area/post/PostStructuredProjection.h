#pragma once

#include <QJsonObject>
#include <QJsonValue>
#include <QString>
#include <QVariantList>
#include <QVariantMap>

namespace Mattermost {

class BackendPoll;

// Shared text projection for the desktop and Quick structured post cards.
QString attachmentCardMarkdown(const QJsonObject& attachment);
QString structuredBlocksMarkdown(const QJsonValue& blocks);
QVariantList structuredPostCards(const QJsonObject& props);
bool hasStructuredButtonAction(const QJsonObject& props, const QString& action);
QVariantMap pollCard(const BackendPoll& poll, bool includeMetadata = false);
bool isPollVoteAction(const BackendPoll& poll, const QString& action);
bool isPollManagementActionAllowed(const BackendPoll& poll, const QString& action);

} // namespace Mattermost
