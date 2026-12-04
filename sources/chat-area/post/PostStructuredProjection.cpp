#include "PostStructuredProjection.h"
#include "backend/types/BackendPoll.h"

#include <QJsonArray>
#include <QObject>
#include <QSet>
#include <QStringList>
#include <QVariantMap>
#include <QRegularExpression>

namespace Mattermost {
namespace {

QString escapeMarkdownLabel(QString text)
{
    text.replace(QLatin1Char('\\'), QStringLiteral("\\\\"));
    text.replace(QLatin1Char('['), QStringLiteral("\\["));
    text.replace(QLatin1Char(']'), QStringLiteral("\\]"));
    return text;
}

QString markdownLink(const QString& label, const QString& url)
{
    if (label.isEmpty()) {
        return url;
    }
    if (url.isEmpty()) {
        return label;
    }
    return QStringLiteral("[%1](<%2>)").arg(escapeMarkdownLabel(label), url);
}

void appendParagraph(QStringList& paragraphs, const QString& value)
{
    const QString text = value.trimmed();
    if (!text.isEmpty()) {
        paragraphs.push_back(text);
    }
}

void collectBlockText(const QJsonValue& value, QStringList& output, QSet<QString>& seen)
{
    if (value.isArray()) {
        for (const QJsonValue& child : value.toArray()) {
            collectBlockText(child, output, seen);
        }
        return;
    }
    if (!value.isObject()) {
        return;
    }

    const QJsonObject object = value.toObject();
    static const QStringList textKeys {
        QStringLiteral("text"),
        QStringLiteral("title"),
        QStringLiteral("label"),
        QStringLiteral("value"),
        QStringLiteral("name"),
        QStringLiteral("description"),
    };
    for (const QString& key : textKeys) {
        const QString text = object.value(key).toString().trimmed();
        if (!text.isEmpty() && !seen.contains(text)) {
            seen.insert(text);
            output.push_back(text);
        }
    }

    for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
        if (it.value().isArray() || it.value().isObject()) {
            collectBlockText(it.value(), output, seen);
        }
    }
}


QVariantList buttonActions(const QJsonObject& attachment)
{
    QVariantList result;
    // Only plain button actions are supported. Never send an integration URL
    // supplied by a post; dispatch through the authenticated post action API.
    static const QRegularExpression safeId(QStringLiteral("^[A-Za-z0-9_-]{1,128}$"));
    for (const auto& value : attachment.value(QStringLiteral("actions")).toArray()) {
        const auto action = value.toObject();
        const auto type = action.value(QStringLiteral("type")).toString();
        const auto id = action.value(QStringLiteral("id")).toString();
        const auto name = action.value(QStringLiteral("name")).toString().trimmed();
        if ((!type.isEmpty() && type != QLatin1String("button")) || name.isEmpty()
            || !safeId.match(id).hasMatch())
            continue;
        result.append(QVariantMap{{"id", id}, {"name", name}});
    }
    return result;
}

} // namespace

QString attachmentCardMarkdown(const QJsonObject& attachment)
{
    QStringList paragraphs;

    const QString authorName = attachment.value(QStringLiteral("author_name")).toString();
    const QString authorLink = attachment.value(QStringLiteral("author_link")).toString();
    appendParagraph(paragraphs, markdownLink(authorName, authorLink));

    const QString title = attachment.value(QStringLiteral("title")).toString();
    const QString titleLink = attachment.value(QStringLiteral("title_link")).toString();
    if (!title.isEmpty()) {
        appendParagraph(paragraphs,
                        QStringLiteral("**%1**").arg(markdownLink(title, titleLink)));
    }

    appendParagraph(paragraphs, attachment.value(QStringLiteral("text")).toString());

    for (const QJsonValue& fieldValue : attachment.value(QStringLiteral("fields")).toArray()) {
        const QJsonObject field = fieldValue.toObject();
        const QString fieldTitle = field.value(QStringLiteral("title")).toString().trimmed();
        const QString fieldText = field.value(QStringLiteral("value")).toString().trimmed();
        if (fieldTitle.isEmpty()) {
            appendParagraph(paragraphs, fieldText);
        } else if (fieldText.isEmpty()) {
            appendParagraph(paragraphs, QStringLiteral("**%1**").arg(fieldTitle));
        } else {
            appendParagraph(paragraphs,
                            QStringLiteral("**%1**\n%2").arg(fieldTitle, fieldText));
        }
    }

    QStringList actionNames;
    for (const QJsonValue& actionValue : attachment.value(QStringLiteral("actions")).toArray()) {
        const QString name = actionValue.toObject().value(QStringLiteral("name")).toString().trimmed();
        if (!name.isEmpty()) {
            actionNames.push_back(name);
        }
    }
    if (!actionNames.isEmpty()) {
        appendParagraph(paragraphs,
                        QObject::tr("**Actions:** %1").arg(actionNames.join(QStringLiteral(" · "))));
    }

    const QString imageUrl = attachment.value(QStringLiteral("image_url")).toString();
    const QString thumbUrl = attachment.value(QStringLiteral("thumb_url")).toString();
    if (!imageUrl.isEmpty()) {
        appendParagraph(paragraphs, markdownLink(QObject::tr("Image"), imageUrl));
    } else if (!thumbUrl.isEmpty()) {
        appendParagraph(paragraphs, markdownLink(QObject::tr("Image"), thumbUrl));
    }

    appendParagraph(paragraphs, attachment.value(QStringLiteral("footer")).toString());

    if (paragraphs.isEmpty()) {
        appendParagraph(paragraphs, attachment.value(QStringLiteral("fallback")).toString());
    }

    return paragraphs.join(QStringLiteral("\n\n"));
}


QString structuredBlocksMarkdown(const QJsonValue& blocks)
{
    QStringList texts;
    QSet<QString> seen;
    collectBlockText(blocks, texts, seen);
    return texts.isEmpty() ? QObject::tr("[Unsupported structured Mattermost message]")
                           : texts.join(QStringLiteral("\n\n"));
}

QVariantList structuredPostCards(const QJsonObject& props)
{
    QVariantList result;
    const bool poll = !props.value(QStringLiteral("poll_id")).toString().isEmpty();
    const auto attachments = props.value(QStringLiteral("attachments")).toArray();
    for (const auto& value : attachments) {
        const auto attachment = value.toObject();
        if (attachment.isEmpty())
            continue;
        const auto markdown = attachmentCardMarkdown(attachment);
        const auto pretext = attachment.value(QStringLiteral("pretext")).toString().trimmed();
        const auto actions = poll ? QVariantList{} : buttonActions(attachment);
        if (!markdown.isEmpty() || !pretext.isEmpty() || !actions.isEmpty())
            result.append(QVariantMap{{"markdown", markdown}, {"pretext", pretext},
                {"color", attachment.value(QStringLiteral("color")).toString()}, {"actions", actions}});
    }
    const auto blocks = props.value(QStringLiteral("mm_blocks"));
    if (attachments.isEmpty() && ((blocks.isArray() && !blocks.toArray().isEmpty())
        || (blocks.isObject() && !blocks.toObject().isEmpty())))
        result.append(QVariantMap{{"markdown", structuredBlocksMarkdown(blocks)}});
    return result;
}

bool hasStructuredButtonAction(const QJsonObject& props, const QString& action)
{
    if (action.isEmpty() || !props.value(QStringLiteral("poll_id")).toString().isEmpty())
        return false;
    for (const auto& attachment : props.value(QStringLiteral("attachments")).toArray()) {
        for (const auto& button : buttonActions(attachment.toObject())) {
            if (button.toMap().value("id").toString() == action)
                return true;
        }
    }
    return false;
}

QVariantMap pollCard(const BackendPoll& poll, bool includeMetadata)
{
    QVariantList options;
    for (int index = 0; index < poll.options.size(); ++index) {
        const auto& option = poll.options.at(index);
        const bool vote = option.actionID.startsWith(QLatin1String("vote"));
        const bool management = includeMetadata && isPollManagementActionAllowed(poll, option.actionID);
        if (!poll.hasEnded && !vote && !management)
            continue;
        options.append(QVariantMap{{"name", option.name}, {"detail", option.voters},
            {"action", option.actionID}, {"management", management}, {"selected", includeMetadata
                && poll.metadata.ownVoteOptions.contains(static_cast<uint32_t>(index))}});
    }
    return {{"title", poll.title}, {"text", poll.text}, {"ended", poll.hasEnded}, {"options", options}};
}

bool isPollVoteAction(const BackendPoll& poll, const QString& action)
{
    if (poll.hasEnded || !action.startsWith(QLatin1String("vote")))
        return false;
    static const QRegularExpression safeId(QStringLiteral("^[A-Za-z0-9_-]{1,128}$"));
    if (!safeId.match(action).hasMatch())
        return false;
    for (const auto& option : poll.options) {
        if (option.actionID == action)
            return true;
    }
    return false;
}

bool isPollManagementActionAllowed(const BackendPoll& poll, const QString& action)
{
    if (poll.hasEnded)
        return false;
    const bool permitted = action == QLatin1String("addOption")
        ? poll.metadata.hasAdminPermissions || poll.metadata.allowsPublicAddOption
        : (action == QLatin1String("endPoll") || action == QLatin1String("deletePoll"))
            && poll.metadata.hasAdminPermissions;
    if (!permitted)
        return false;
    for (const auto& option : poll.options) {
        if (option.actionID == action)
            return true;
    }
    return false;
}

} // namespace Mattermost
