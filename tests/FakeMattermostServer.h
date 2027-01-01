#pragma once

#include <QtTest>
#include <QDateTime>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPointer>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <utility>

#include "backend/AccountManager.h"
#include "backend/types/BackendLoginData.h"

namespace Mattermost::Test {

// Two independent local Mattermost API endpoints. This is a Backend-level
// integration fixture: no Docker, external network or credentials are needed.
class FakeMattermostServer final : public QTcpServer
{
public:
    explicit FakeMattermostServer(QByteArray userId)
        : id(std::move(userId))
    {
        connect(this, &QTcpServer::newConnection, this, [this] {
            while (hasPendingConnections()) {
                auto* socket = nextPendingConnection();
                connect(socket, &QTcpSocket::disconnected,
                        socket, &QObject::deleteLater);
                connect(socket, &QTcpSocket::readyRead, socket, [this, socket] {
                    QByteArray incoming = socket->property("received").toByteArray();
                    incoming += socket->readAll();
                    socket->setProperty("received", incoming);
                    if (!incoming.contains("\r\n\r\n")
                        || socket->property("replied").toBool())
                        return;
                    const QByteArray requestLine = incoming.left(incoming.indexOf("\r\n"));
                    const bool batchRead = requestLine.startsWith("POST /api/v4/channels/members/")
                        && requestLine.contains("/mark_read ");
                    const bool categoryOrderWrite = categoryFixture
                        && requestLine.startsWith("PUT /api/v4/users/")
                        && requestLine.contains("/channels/categories/order ");
                    const bool categoryWrite = categoryFixture
                        && requestLine.startsWith("PUT /api/v4/users/")
                        && requestLine.contains("/channels/categories/") && !categoryOrderWrite;
                    const bool directPreferenceWrite = (directVisibilityFixture || bookmarkPreferenceFixture)
                        && requestLine.startsWith("PUT /api/v4/users/")
                        && requestLine.contains("/preferences ");
                    const bool preferenceDelete = bookmarkPreferenceFixture
                        && requestLine.startsWith("POST /api/v4/users/")
                        && requestLine.contains("/preferences/delete ");
                    const bool groupMutation = groupMutationFixture
                        && (requestLine.startsWith("PUT /api/v4/groups/group/patch ")
                            || requestLine.startsWith("POST /api/v4/groups/group/members ")
                            || requestLine.startsWith("DELETE /api/v4/groups/group/members "));
                    const bool reminderWrite = scheduledFixture && requestLine.startsWith("POST /api/v4/users/")
                        && requestLine.contains("/posts/") && requestLine.contains("/reminder ");
                    const bool scheduleWrite = scheduledFixture && requestLine.startsWith("POST /api/v4/posts/schedule ");
                    const bool scheduleUpdate = scheduledFixture && requestLine.startsWith("PUT /api/v4/posts/schedule/");
                    const bool dmReceipt = receiptFixture
                        && requestLine.contains("/plugins/io.github.686f6c61.read-receipts/seen/");
                    const bool mentionReceipt = receiptFixture
                        && requestLine.contains("/plugins/mention-read-receipts/api/v1/read-receipts");
                    const bool receiptWrite = (dmReceipt || mentionReceipt) && requestLine.startsWith("POST ");
                    const bool tokenCreate = requestLine.startsWith("POST /api/v4/users/" + id + "/tokens ");
                    const bool profileBatch = typingProfileFixture && requestLine.startsWith("POST /api/v4/users/ids ");
                    const bool profileDelta = requestLine.startsWith("POST /api/v4/users/ids?since=");
                    const bool statusBatch = requestLine.startsWith("POST /api/v4/users/status/ids ");
                    const bool dialogSubmit = dialogSubmitFixture
                        && requestLine.startsWith("POST /api/v4/actions/dialogs/submit ");
                    const bool draftWrite = draftFixture && requestLine.startsWith("POST /api/v4/drafts ");
                    const bool postPatch = requestLine.startsWith("PUT /api/v4/posts/")
                        && requestLine.endsWith("/patch HTTP/1.1");
                    const bool channelBookmarks = requestLine.contains("/bookmarks")
                        && requestLine.contains("/api/v4/channels/");
                    const bool bookmarkUpload = requestLine.startsWith("POST /api/v4/files?bookmark=true ");
                    if (channelBookmarks || bookmarkUpload || requestLine.startsWith("POST /api/v4/uploads") || draftWrite || postPatch || requestLine.startsWith("POST /api/v4/posts ") || requestLine.startsWith("POST /api/v4/files ") || categoryOrderWrite
                        || directPreferenceWrite || preferenceDelete || categoryWrite || groupMutation || dialogSubmit || reminderWrite || scheduleWrite || scheduleUpdate || receiptWrite
                        || batchRead || tokenCreate || profileBatch || profileDelta || statusBatch) {
                        const auto headerEnd = incoming.indexOf("\r\n\r\n");
                        qint64 contentLength = 0;
                        for (const auto& line : incoming.left(headerEnd).split('\n')) {
                            if (line.toLower().startsWith("content-length:"))
                                contentLength = line.mid(15).trimmed().toLongLong();
                        }
                        if (incoming.size() - headerEnd - 4 < contentLength)
                            return;
                    }
                    socket->setProperty("replied", true);
                    QByteArray cookie;
                    for (const QByteArray& line : incoming.split('\n')) {
                        if (line.startsWith("Cookie:") || line.startsWith("cookie:"))
                            cookie = line.mid(7).trimmed();
                    }

                    if (requestLine.startsWith("GET /api/v4/channels/") && requestLine.contains("/posts?"))
                        ++historyRequests;
                    QByteArray body;
                    QByteArray status = QByteArrayLiteral("200 OK");
                    const bool cacheableAvatar = !avatarCacheUserId.isEmpty()
                        && requestLine.startsWith("GET /api/v4/users/"
                            + avatarCacheUserId + "/image?_=1 ");
                    const bool holdRejectedOrder = categoryOrderWrite && holdFirstCategoryOrder
                        && categoryOrderRequests == 0;
                    if (batchRead) {
                        const auto ids = QJsonDocument::fromJson(incoming.mid(incoming.indexOf("\r\n\r\n") + 4)).array();
                        channelReadBatches.append(ids);
                        QJsonObject times;
                        for (const auto& id : ids)
                            times.insert(id.toString(), 3000);
                        body = QJsonDocument(QJsonObject{{"last_viewed_at_times", times}}).toJson(QJsonDocument::Compact);
                    } else if (bookmarkUpload) {
                        pageUploads.append(incoming.mid(incoming.indexOf("\r\n\r\n") + 4));
                        body = QJsonDocument(QJsonObject{{"file_infos", QJsonArray{
                            QJsonObject{{"id", pageUploadId}}}}}).toJson();
                    } else if (requestLine.startsWith("GET /api/v4/files/") && !pageText.isEmpty()) {
                        body = pageText;
                    } else if (channelBookmarks) {
                        status = bookmarkStatus;
                        bookmarkRequests.append(requestLine);
                        bookmarkBodies.append(incoming.mid(incoming.indexOf("\r\n\r\n") + 4));
                        if (!pageResponse.isEmpty() && !requestLine.startsWith("GET "))
                            body = QJsonDocument(pageResponse).toJson();
                        else
                            body = QJsonDocument(channelBookmarkRows).toJson(QJsonDocument::Compact);
                    } else if (tokenCreate) {
                        tokenCreates.append(QJsonDocument::fromJson(incoming.mid(incoming.indexOf("\r\n\r\n") + 4)).object());
                        status = tokenStatus;
                        body = QJsonDocument(tokenResponse).toJson(QJsonDocument::Compact);
                    } else if (dmReceipt || mentionReceipt) {
                        receiptRequests.append(requestLine);
                        receiptCookies.append(cookie);
                        if ((dmReceipt && !dmReceiptAvailable) || (mentionReceipt && !mentionReceiptAvailable)) {
                            status = QByteArrayLiteral("404 Not Found");
                            body = QByteArrayLiteral("{}");
                        } else if (dmReceipt) {
                            if (receiptWrite) {
                                ++dmReceiptNotifications;
                            } else {
                                ++dmReceiptLookups;
                                body = QJsonDocument(QJsonObject{
                                    {"reader_id", receiptPeer}, {"last_viewed_at", double(receiptViewedAt)}
                                }).toJson(QJsonDocument::Compact);
                            }
                        } else if (receiptWrite) {
                            mentionMarks.append(QJsonDocument::fromJson(incoming.mid(incoming.indexOf("\r\n\r\n") + 4))
                                .object().value("post_ids").toArray());
                            body = QByteArrayLiteral(R"({"status":"ok"})");
                        } else {
                            ++mentionLookups;
                            body = QJsonDocument(QJsonObject{{"receipts", mentionReceipts}})
                                .toJson(QJsonDocument::Compact);
                        }
                    } else if (reminderWrite || scheduleWrite) {
                        auto payload = QJsonDocument::fromJson(incoming.mid(incoming.indexOf("\r\n\r\n") + 4)).object();
                        if (reminderWrite) {
                            reminderRequests.append(requestLine);
                            reminderPayloads.append(payload);
                            reminderCookies.append(cookie);
                        } else {
                            scheduledCreates.append(payload);
                            scheduledCookies.append(cookie);
                        }
                        if (scheduleWrite && rejectScheduled) {
                            status = QByteArrayLiteral("400 Bad Request");
                            body = QByteArrayLiteral(R"({"message":"schedule rejected"})");
                        } else if (scheduleWrite) {
                            payload.insert(QStringLiteral("id"), QStringLiteral("scheduled-id"));
                            status = QByteArrayLiteral("201 Created");
                            body = QJsonDocument(payload).toJson(QJsonDocument::Compact);
                        } else {
                            body = QByteArrayLiteral(R"({"status":"OK"})");
                        }
                    } else if (scheduleUpdate) {
                        const auto payload = QJsonDocument::fromJson(incoming.mid(incoming.indexOf("\r\n\r\n") + 4)).object();
                        scheduledUpdates.append(payload);
                        body = QJsonDocument(payload).toJson(QJsonDocument::Compact);
                    } else if (scheduledFixture && requestLine.startsWith("DELETE /api/v4/posts/schedule/")) {
                        ++scheduledDeletes;
                        body = QByteArrayLiteral(R"({"status":"OK"})");
                    } else if (scheduledFixture && requestLine.startsWith("GET /api/v4/posts/scheduled/team/")) {
                        ++scheduledListRequests;
                        body = QJsonDocument(QJsonObject{{QStringLiteral("team"), scheduledListRows}}).toJson(QJsonDocument::Compact);
                    } else if (scheduledFixture && requestLine.startsWith("GET /api/v4/license/client?format=old ")) {
                        ++licenseRequests;
                        body = QJsonDocument(QJsonObject{{QStringLiteral("IsLicensed"),
                            scheduledLicensed ? QStringLiteral("true") : QStringLiteral("false")}}).toJson(QJsonDocument::Compact);
                    } else if (dialogSubmit) {
                        const auto payload = QJsonDocument::fromJson(incoming.mid(incoming.indexOf("\r\n\r\n") + 4));
                        dialogSubmissions.append(payload.object());
                        body = rejectDialogSubmit
                            ? QByteArrayLiteral(R"({"errors":{"message":"Invalid value"}})")
                            : QByteArrayLiteral("{}");
                    } else if (groupMutation) {
                        groupMutationRequests.append(requestLine.split(' ').first());
                        const auto payload = QJsonDocument::fromJson(incoming.mid(incoming.indexOf("\r\n\r\n") + 4));
                        groupMutationPayloads.append(payload.object());
                        if (!payload.isObject() || (rejectGroupRemoval && requestLine.startsWith("DELETE "))) {
                            status = QByteArrayLiteral("400 Bad Request");
                            body = QByteArrayLiteral(R"({"message":"group mutation rejected"})");
                        } else {
                            body = requestLine.startsWith("PUT ")
                                ? QByteArrayLiteral(R"({"id":"group","name":"group","source":"custom"})")
                                : QByteArrayLiteral("[]");
                        }
                    } else if (categoryOrderWrite) {
                        ++categoryOrderRequests;
                        const auto payload = QJsonDocument::fromJson(incoming.mid(incoming.indexOf("\r\n\r\n") + 4));
                        if (holdRejectedOrder || rejectCategoryOrder || !payload.isArray()) {
                            status = QByteArrayLiteral("400 Bad Request");
                            body = QByteArrayLiteral(R"({"message":"category order rejected"})");
                        } else {
                            categoryState.insert("order", payload.array());
                            body = payload.toJson(QJsonDocument::Compact);
                        }
                    } else if (categoryWrite) {
                        ++categoryWriteRequests;
                        const auto payload = QJsonDocument::fromJson(incoming.mid(incoming.indexOf("\r\n\r\n") + 4));
                        if (rejectCategoryWrite || !payload.isObject()) {
                            status = QByteArrayLiteral("400 Bad Request");
                            body = QByteArrayLiteral(R"({"message":"category rejected"})");
                        } else {
                            auto categories = categoryState.value("categories").toArray();
                            for (int i = 0; i < categories.size(); ++i) {
                                if (categories.at(i).toObject().value("id") == payload.object().value("id"))
                                    categories.replace(i, payload.object());
                            }
                            categoryState.insert("categories", categories);
                            body = payload.toJson(QJsonDocument::Compact);
                        }
                    } else if (categoryFixture && requestLine.startsWith("GET /api/v4/users/")
                               && requestLine.contains("/channels/categories ")) {
                        ++categoryReads;
                        body = QJsonDocument(categoryState).toJson(QJsonDocument::Compact);
                    } else if (postActionFixture && requestLine.startsWith("POST /api/v4/posts/")
                               && requestLine.contains("/actions/")) {
                        ++postActionRequests;
                        status = postActionStatus;
                        body = QJsonDocument(postActionResponse).toJson(QJsonDocument::Compact);
                    } else if (requestLine.startsWith("POST /api/v4/users/logout ")) {
                        ++logoutRequests;
                        body = QByteArrayLiteral("{}");
                    } else if (requestLine.startsWith("GET /api/v4/users/me ")
                               || requestLine.startsWith("POST /api/v4/users/login ")) {
                        ++identityRequests;
                        identityCookies.append(cookie);
                        if (holdIdentity) return;
                        if (transientIdentityResponses > 0) {
                            --transientIdentityResponses;
                            status = transientIdentityStatus;
                            body = QByteArrayLiteral(R"({"message":"temporary outage"})");
                        } else if (rejectIdentity) {
                            status = QByteArrayLiteral("401 Unauthorized");
                            body = QByteArrayLiteral(R"({"message":"invalid token"})");
                        } else {
                            QString userId = QString::fromUtf8(id);
                            if (separateIdentitiesByToken) {
                                userId += cookie.contains("MMAUTHTOKEN=token-two")
                                    ? QStringLiteral("-two") : QStringLiteral("-one");
                            }
                            body = QJsonDocument(QJsonObject{
                                {QStringLiteral("id"), userId},
                                {QStringLiteral("roles"), tokenRoles},
                                {QStringLiteral("username"), QStringLiteral("fixture")}
                            }).toJson(QJsonDocument::Compact);
                        }
                    } else if (requestLine.startsWith("GET /api/v4/config/client?format=old ")) {
                        ++clientConfigRequests;
                        clientConfigCookies.append(cookie);
                        QJsonObject config {
                            {QStringLiteral("EnableUserAccessTokens"), tokensEnabled ? QStringLiteral("true") : QStringLiteral("false")},
                            {QStringLiteral("SiteURL"),
                             QStringLiteral("https://canonical-%1.example.test")
                                 .arg(QString::fromUtf8(id))},
                            {QStringLiteral("EnablePermalinkPreviews"), QStringLiteral("true")},
                            {QStringLiteral("MaxPostSize"), QString::number(maxPostSize)},
                            {QStringLiteral("MaxFileSize"), QString::number(maxFileSize)},
                            {QStringLiteral("EnableFileAttachments"), enableFileAttachments ? QStringLiteral("true") : QStringLiteral("false")},
                            {QStringLiteral("ScheduledPosts"), scheduledFixture ? QStringLiteral("true") : QStringLiteral("false")}
                        };
                        if (!webSocketUrl.isEmpty())
                            config.insert(QStringLiteral("WebsocketURL"), webSocketUrl);
                        body = QJsonDocument(config).toJson(QJsonDocument::Compact);
                    } else if (requestLine.startsWith("POST /api/v4/uploads ")) {
                        ++uploadCreates;
                        uploadSession = QJsonDocument::fromJson(incoming.mid(incoming.indexOf("\r\n\r\n") + 4)).object();
                        uploadSession.insert("id", QString(26, QLatin1Char('s')));
                        uploadSession.insert("user_id", QString::fromUtf8(id));
                        uploadSession.insert("file_offset", 0);
                        status = "201 Created";
                        body = QJsonDocument(uploadSession).toJson();
                    } else if (requestLine.startsWith("GET /api/v4/uploads/" + QByteArray(26, 's') + " ")) {
                        uploadInspectionOffsets.append(int(uploadedBytes.size()));
                        if (holdFirstInspection && uploadInspectionOffsets.size() == 1)
                            return;
                        uploadSession.insert("file_offset", int(uploadedBytes.size()));
                        body = QJsonDocument(uploadSession).toJson();
                    } else if (requestLine.startsWith("POST /api/v4/uploads/" + QByteArray(26, 's') + " ")) {
                        const auto start = incoming.indexOf("\r\n\r\n") + 4;
                        const bool raw = incoming.left(start).toLower().contains("content-type: application/octet-stream");
                        const auto part = raw ? start : incoming.indexOf("\r\n\r\n", start) + 4;
                        const auto end = raw ? incoming.size() : incoming.lastIndexOf("\r\n--");
                        const auto bytes = incoming.mid(part, end - part);
                        uploadParts.append(int(bytes.size()));
                        if (rejectAfterPrefix && uploadParts.size() == 3) {
                            uploadedBytes += bytes.left(5 * 1024 * 1024 + 17);
                            status = "413 Payload Too Large";
                            body = "request rejected";
                        } else if (uploadRequestLimit && incoming.size() - start > uploadRequestLimit) {
                            status = "413 Payload Too Large";
                            body = "proxy rejected upload";
                        } else if (!rejectAfterPrefix && uploadParts.size() == 1) {
                            // Commit a non-aligned prefix and lose the response.
                            uploadedBytes += bytes.left(5 * 1024 * 1024 + 17);
                            if (holdFirstUploadResponse)
                                heldUploadSocket = socket;
                            else
                                socket->abort();
                            return;
                        } else {
                            uploadedBytes += bytes;
                            if (uploadedBytes.size() == uploadSession.value("file_size").toInt())
                                body = QJsonDocument(QJsonObject{{"id", QString(26, QLatin1Char('f'))}}).toJson();
                            else
                                status = "204 No Content";
                        }
                    } else if (requestLine.startsWith("POST /api/v4/files ")) {
                        ++uploadRequests;
                        if (rejectUploadSize) {
                            status = QByteArrayLiteral("413 Payload Too Large");
                            body = QByteArrayLiteral("proxy rejected upload");
                        } else {
                            body = QByteArrayLiteral(R"({"file_infos":[{"id":"uploaded-file"}]})");
                        }
                    } else if (draftWrite) {
                        auto draft = QJsonDocument::fromJson(incoming.mid(incoming.indexOf("\r\n\r\n") + 4)).object();
                        draftWrites.append(draft);
                        draft.insert("update_at", double(QDateTime::currentMSecsSinceEpoch()));
                        body = QJsonDocument(draft).toJson(QJsonDocument::Compact);
                    } else if (draftFixture && requestLine.startsWith("GET /api/v4/users/me/teams/")
                               && requestLine.contains("/drafts ")) {
                        ++draftReads;
                        if (rejectDraftList) {
                            status = QByteArrayLiteral("404 Not Found");
                            body = QByteArrayLiteral("{}");
                        } else {
                            body = QJsonDocument(remoteDraftRows).toJson(QJsonDocument::Compact);
                        }
                    } else if (postPatch) {
                        postEdits.append(QJsonDocument::fromJson(
                            incoming.mid(incoming.indexOf("\r\n\r\n") + 4)).object());
                        if (editedPostResponse.isEmpty()) {
                            status = QByteArrayLiteral("400 Bad Request");
                            body = QByteArrayLiteral(R"({"message":"fixture edit rejection"})");
                        } else {
                            body = QJsonDocument(editedPostResponse).toJson(QJsonDocument::Compact);
                        }
                    } else if (requestLine.startsWith("POST /api/v4/posts ")) {
                        postCreates.append(QJsonDocument::fromJson(
                            incoming.mid(incoming.indexOf("\r\n\r\n") + 4)).object());
                        if (createdPostResponse.isEmpty()) {
                            // A terminal failure lets the test inspect the immutable
                            // payload on a subsequent explicit retry.
                            status = QByteArrayLiteral("400 Bad Request");
                            body = QByteArrayLiteral(R"({"message":"fixture rejection"})");
                        } else {
                            body = QJsonDocument(createdPostResponse).toJson(QJsonDocument::Compact);
                        }
                    } else if (requestLine.startsWith("GET /api/v4/posts/cached-post ")
                               || requestLine.startsWith("GET /api/v4/posts/cached-post?")) {
                        if (cachedPostMissing) {
                            status = QByteArrayLiteral("404 Not Found");
                            body = QByteArrayLiteral(R"({"id":"store.sql_post.get.app_error","status_code":404})");
                        } else {
                            body = QJsonDocument(cachedPost).toJson(QJsonDocument::Compact);
                        }
                    } else if (requestLine.startsWith("GET /api/v4/channels/persistent-channel/posts?")
                               && requestLine.contains("after=cached-post")) {
                        body = QByteArrayLiteral("{\"order\":[],\"posts\":{}}");
                    } else if (requestLine.startsWith("GET /api/v4/channels/persistent-channel/posts?")) {
                        body = QJsonDocument(QJsonObject{
                            {QStringLiteral("order"), QJsonArray{cachedPost.value(QStringLiteral("id"))}},
                            {QStringLiteral("posts"), QJsonObject{
                                {cachedPost.value(QStringLiteral("id")).toString(), cachedPost}}}
                        }).toJson(QJsonDocument::Compact);
                    } else if (requestLine.startsWith("GET /api/v4/posts/abcdefghijklmnopqrstuvwxyz ")) {
                        ++postLookupRequests;
                        postLookupCookies.append(cookie);
                        body = QJsonDocument(QJsonObject {
                            {QStringLiteral("id"), QStringLiteral("abcdefghijklmnopqrstuvwxyz")},
                            {QStringLiteral("channel_id"),
                             QStringLiteral("channel-") + QString::fromUtf8(id)},
                            {QStringLiteral("user_id"), QString::fromUtf8(id)},
                            {QStringLiteral("message"), QStringLiteral("origin-") + QString::fromUtf8(id)},
                            {QStringLiteral("create_at"), 1000.0}
                        }).toJson(QJsonDocument::Compact);
                    } else if (requestLine.startsWith("GET /api/v4/channels/channel-")
                               && requestLine.contains("/posts?")) {
                        // After resolving a cold post, PostRepository fetches
                        // a before/after slice. Return a valid empty page, not
                        // a channel record, and track both account-local reads.
                        ++contextPageRequests;
                        contextPageCookies.append(cookie);
                        body = QByteArrayLiteral(
                            R"({"posts":{},"order":[],"prev_post_id":"","next_post_id":""})");
                    } else if (requestLine.startsWith("GET /api/v4/channels/channel-")
                               && requestLine.contains("/members/")) {
                        ++channelMembershipRequests;
                        channelMembershipCookies.append(cookie);
                        body = QJsonDocument(QJsonObject{
                            {"channel_id", QStringLiteral("channel-") + QString::fromUtf8(id)},
                            {"user_id", QString::fromUtf8(id)}
                        }).toJson(QJsonDocument::Compact);
                    } else if (requestLine.startsWith("GET /api/v4/channels/channel-")) {
                        ++channelLookupRequests;
                        channelLookupCookies.append(cookie);
                        body = QJsonDocument(QJsonObject {
                            {QStringLiteral("id"), QStringLiteral("channel-") + QString::fromUtf8(id)},
                            {QStringLiteral("team_id"), QStringLiteral("team-") + QString::fromUtf8(id)},
                            {QStringLiteral("type"), QStringLiteral("O")},
                            {QStringLiteral("name"), QStringLiteral("shared-channel")},
                            {QStringLiteral("display_name"), QStringLiteral("Distinct Channel")}
                        }).toJson(QJsonDocument::Compact);
                    } else if (requestLine.startsWith("GET /api/v4/teams/team-")) {
                        ++teamLookupRequests;
                        teamLookupCookies.append(cookie);
                        body = QJsonDocument(QJsonObject {
                            {QStringLiteral("id"), QStringLiteral("team-") + QString::fromUtf8(id)},
                            {QStringLiteral("name"), QStringLiteral("team-") + QString::fromUtf8(id)},
                            {QStringLiteral("display_name"), QStringLiteral("Distinct Team")}
                        }).toJson(QJsonDocument::Compact);
                    } else if (requestLine.startsWith("GET /api/v4/files/shared-file ")
                               || requestLine.startsWith("GET /api/v4/files/legacy-file ")) {
                        ++fileRequests;
                        fileCookies.append(cookie);
                        body = QByteArrayLiteral("bytes-") + id;
                    } else if (requestLine.startsWith(
                                   "GET /api/v4/teams/name/shared-team/channels/name/shared-channel ")) {
                        ++referenceRequests;
                        referenceCookies.append(cookie);
                        body = QJsonDocument(QJsonObject {
                            {QStringLiteral("id"), QString::fromUtf8(id) + QStringLiteral("-channel")},
                            {QStringLiteral("display_name"), QString::fromUtf8(id) + QStringLiteral(" Channel")}
                        }).toJson(QJsonDocument::Compact);
                    } else if (requestLine.startsWith("GET /api/v4/users?per_page=200&active=true&page=")) {
                        const bool secondPage = requestLine.contains("page=1 ");
                        ++userPageRequests;
                        const QString pageId = QString::fromUtf8(id)
                            + (secondPage ? QStringLiteral("-page-one")
                                          : QStringLiteral("-page-zero"));
                        body = QJsonDocument(QJsonArray {QJsonObject {
                            {QStringLiteral("id"), pageId},
                            {QStringLiteral("username"), pageId},
                        }}).toJson(QJsonDocument::Compact);
                        if (!secondPage)
                            ++pageZeroResponses;
                    } else if (groupMemberFixture && requestLine.startsWith("GET /api/v4/groups?q=")) {
                        body = QJsonDocument(groupDirectoryRows).toJson(QJsonDocument::Compact);
                    } else if (groupMemberFixture && requestLine.startsWith("GET /api/v4/users?in_group=")) {
                        const int page = requestLine.mid(requestLine.indexOf("&page=") + 6).split('&').first().toInt();
                        groupMemberPages.append(page);
                        if (page == rejectedGroupMemberPage) {
                            status = QByteArrayLiteral("503 Service Unavailable");
                            body = QByteArrayLiteral("{}");
                        } else {
                            body = QJsonDocument(groupMemberRows.value(repeatGroupMemberPage ? 0 : page))
                                .toJson(QJsonDocument::Compact);
                        }
                    } else if (teamDirectoryFixture && requestLine.startsWith("GET /api/v4/teams?per_page=200&page=")) {
                        const int page = requestLine.mid(requestLine.indexOf("&page=") + 6).split(' ').first().toInt();
                        teamDirectoryPages.append(page);
                        if (page == rejectedTeamDirectoryPage) {
                            status = QByteArrayLiteral("503 Service Unavailable");
                            body = QByteArrayLiteral("{}");
                        } else {
                            const int index = repeatTeamDirectoryPage ? 0 : page;
                            body = QJsonDocument(teamDirectoryRows.value(index)).toJson(QJsonDocument::Compact);
                        }
                    } else if (requestLine.startsWith("GET /api/v4/users/me/teams ")) {
                        body = QJsonDocument(ownTeams).toJson(QJsonDocument::Compact);
                    } else if (requestLine.startsWith("GET /api/v4/users/me/channels ")) {
                        ++ownChannelRequests;
                        body = QJsonDocument(ownChannels).toJson(QJsonDocument::Compact);
                    } else if (requestLine.startsWith("GET /api/v4/users/")
                               && requestLine.contains("/channel_members?")) {
                        body = QJsonDocument(ownMemberships).toJson(QJsonDocument::Compact);
                    } else if (requestLine.startsWith("GET /api/v4/plugins/webapp ")) {
                        // Account-owned startup also loads its catalog and sidebar.
                        // This fixture has no teams, memberships or webapp plugins.
                        body = QByteArrayLiteral("[]");
                    } else if (directPreferenceWrite || preferenceDelete) {
                        const auto payload = QJsonDocument::fromJson(incoming.mid(incoming.indexOf("\r\n\r\n") + 4)).array();
                        if (preferenceDelete)
                            preferenceDeleteWrites.append(payload);
                        else
                            directPreferenceWrites.append(payload);
                        if (rejectDirectVisibility || rejectBookmarkWrites) {
                            status = QByteArrayLiteral("400 Bad Request");
                            body = QByteArrayLiteral(R"({"message":"preference rejected"})");
                        } else {
                            for (const auto& entry : payload) {
                                const auto pref = entry.toObject();
                                for (int i = ownPreferences.size() - 1; i >= 0; --i) {
                                    const auto existing = ownPreferences.at(i).toObject();
                                    if (existing.value("category") == pref.value("category")
                                        && existing.value("name") == pref.value("name"))
                                        ownPreferences.removeAt(i);
                                }
                                if (!preferenceDelete)
                                    ownPreferences.append(pref);
                            }
                            body = QByteArrayLiteral("{}");
                        }
                    } else if (teamLeaveFixture && requestLine.startsWith("DELETE /api/v4/teams/")
                               && requestLine.contains("/members/")) {
                        teamLeaveRequests.append(requestLine);
                        if (rejectTeamLeave) {
                            status = QByteArrayLiteral("403 Forbidden");
                            body = QByteArrayLiteral(R"({"message":"team leave rejected"})");
                        } else {
                            body = QByteArrayLiteral("{}");
                        }
                    } else if (requestLine.startsWith("GET /api/v4/users/")
                               && requestLine.contains("/preferences ")) {
                        ++preferencesRequests;
                        preferenceCookies.append(cookie);
                        if (rejectPreferences) {
                            status = QByteArrayLiteral("401 Unauthorized");
                            body = QByteArrayLiteral(R"({"message":"unauthorized"})");
                        } else {
                            body = QJsonDocument(ownPreferences).toJson(QJsonDocument::Compact);
                        }
                    } else if (cacheableAvatar) {
                        ++avatarCacheRequests;
                        avatarCacheCookies.append(cookie);
                        body = cookie.contains("MMAUTHTOKEN=token-two") ? blueAvatar : redAvatar;
                    } else if (requestLine.startsWith("GET /api/v4/users/")
                               && requestLine.contains("/image?")) {
                        // Avatar requests are not profile lookups. The fixture
                        // has no avatar image; use a real missing-image response.
                        status = QByteArrayLiteral("404 Not Found");
                        body = QByteArrayLiteral("{}");
                    } else if (!lookupChannel.isEmpty() && requestLine.startsWith(
                                   "GET /api/v4/channels/" + lookupChannel.value("id").toString().toUtf8() + " ")) {
                        ++channelLookupRequests;
                        body = QJsonDocument(lookupChannel).toJson(QJsonDocument::Compact);
                    } else if (profileBatch) {
                        const auto ids = QJsonDocument::fromJson(incoming.mid(incoming.indexOf("\r\n\r\n") + 4)).array();
                        typingProfileBatches.append(ids);
                        QJsonArray profiles;
                        for (const auto& value : ids) {
                            const auto profile = typingProfiles.value(value.toString());
                            if (profile.isObject()) profiles.append(profile);
                        }
                        body = QJsonDocument(profiles).toJson(QJsonDocument::Compact);
                    } else if (profileDelta) {
                        ++changedProfileRequests;
                        body = QByteArrayLiteral("[]");
                    } else if (statusBatch) {
                        ++statusRequests;
                        const auto ids = QJsonDocument::fromJson(incoming.mid(incoming.indexOf("\r\n\r\n") + 4)).array();
                        QJsonArray statuses;
                        for (const auto& row : presenceRows)
                            if (ids.contains(row.toObject().value("user_id")))
                                statuses.append(row);
                        body = QJsonDocument(statuses).toJson(QJsonDocument::Compact);
                    } else if (requestLine.startsWith("GET /api/v4/users/")) {
                        ++profileRequests;
                        profileCookies.append(cookie);
                        body = QJsonDocument(QJsonObject {
                            {QStringLiteral("id"),
                             QString::fromUtf8(id) + QStringLiteral("-profile")},
                            {QStringLiteral("username"),
                             QStringLiteral("independent-profile")}
                        }).toJson(QJsonDocument::Compact);
                    } else {
                        status = QByteArrayLiteral("404 Not Found");
                        body = QByteArrayLiteral("{}");
                    }

                    // The second and subsequent file requests are streaming
                    // downloads. Deliberately attempt to poison Qt's automatic
                    // cookie jar; these cookies must never reach later requests.
                    const QByteArray setCookie =
                        requestLine.startsWith("GET /api/v4/files/shared-file ")
                            && fileRequests >= 2
                            ? QByteArrayLiteral("Set-Cookie: STREAMONLY=")
                                + id + QByteArrayLiteral("\r\n")
                            : QByteArray();
                    const QByteArray cacheControl =
                        (cacheableAvatar
                         || requestLine.startsWith("GET /api/v4/files/legacy-file "))
                            ? QByteArrayLiteral("Cache-Control: private, max-age=3600\r\n")
                            : QByteArray();
                    const QByteArray response = QByteArrayLiteral("HTTP/1.1 ")
                        + status
                        + (cacheableAvatar
                            ? QByteArrayLiteral("\r\nContent-Type: image/png\r\n")
                            : QByteArrayLiteral("\r\nContent-Type: application/json\r\n"))
                        + setCookie + cacheControl
                        + QByteArrayLiteral("Connection: close"
                                            "\r\nContent-Length: ")
                        + QByteArray::number(body.size())
                        + QByteArrayLiteral("\r\n\r\n") + body;
                    if (holdRejectedOrder) {
                        heldCategoryOrder = socket;
                        heldCategoryOrderResponse = response;
                        return;
                    }
                    if (holdPreferenceSnapshot && requestLine.startsWith("GET /api/v4/users/")
                        && requestLine.contains("/preferences ")) {
                        heldPreferenceSnapshots.append(qMakePair(QPointer<QTcpSocket>(socket), response));
                        return;
                    }
                    if (holdSecondUserPage
                        && requestLine.startsWith("GET /api/v4/users?per_page=200&active=true&page=1 ")) {
                        heldSecondPages.append(qMakePair(QPointer<QTcpSocket>(socket), response));
                        return;
                    }
                    socket->write(response);
                    socket->disconnectFromHost();
                });
            }
        });
    }

    QString origin() const
    {
        return QStringLiteral("http://127.0.0.1:%1/").arg(serverPort());
    }

    void releasePreferenceSnapshots()
    {
        holdPreferenceSnapshot = false;
        const auto held = std::move(heldPreferenceSnapshots);
        heldPreferenceSnapshots.clear();
        for (const auto& item : held) {
            if (item.first) {
                item.first->write(item.second);
                item.first->disconnectFromHost();
            }
        }
    }

    void releaseSecondUserPages()
    {
        holdSecondUserPage = false;
        const auto held = std::move(heldSecondPages);
        heldSecondPages.clear();
        for (const auto& item : held) {
            if (!item.first)
                continue;
            item.first->write(item.second);
            item.first->disconnectFromHost();
        }
    }

    void releaseRejectedCategoryOrder()
    {
        if (heldCategoryOrder) {
            heldCategoryOrder->write(heldCategoryOrderResponse);
            heldCategoryOrder->disconnectFromHost();
        }
        heldCategoryOrder.clear();
        heldCategoryOrderResponse.clear();
    }

    bool receiptFixture = false;
    bool dmReceiptAvailable = true, mentionReceiptAvailable = true;
    QString receiptPeer;
    qint64 receiptViewedAt = 0;
    int dmReceiptLookups = 0, dmReceiptNotifications = 0, mentionLookups = 0;
    QJsonObject mentionReceipts;
    QList<QJsonArray> channelReadBatches;
    QList<QJsonArray> mentionMarks;
    QList<QByteArray> receiptRequests, receiptCookies;

    bool scheduledFixture = false;
    int maxPostSize = 16383;
    qint64 maxFileSize = 50 * 1024 * 1024;
    bool enableFileAttachments = true;
    QJsonObject uploadSession;
    QByteArray uploadedBytes;
    bool holdFirstInspection = false;
    bool holdFirstUploadResponse = false;
    QPointer<QTcpSocket> heldUploadSocket;
    QList<int> uploadParts;
    int uploadRequestLimit = 0;
    bool rejectAfterPrefix = false;
    int uploadCreates = 0;
    QList<int> uploadInspectionOffsets;
    int uploadRequests = 0;
    bool rejectUploadSize = false;
    bool scheduledLicensed = true;
    bool rejectScheduled = false;
    int licenseRequests = 0;
    QList<QByteArray> reminderRequests, reminderCookies, scheduledCookies;
    QList<QJsonObject> reminderPayloads, scheduledCreates;
    QList<QJsonObject> scheduledUpdates;
    int scheduledDeletes = 0;
    QJsonArray scheduledListRows;
    int scheduledListRequests = 0;
    bool categoryFixture = false;
    bool holdFirstCategoryOrder = false;
    bool rejectCategoryOrder = false;
    int categoryOrderRequests = 0;
    int categoryReads = 0;
    int categoryWriteRequests = 0;
    bool rejectCategoryWrite = false;
    QJsonObject categoryState;
    QPointer<QTcpSocket> heldCategoryOrder;
    QByteArray heldCategoryOrderResponse;
    bool postActionFixture = false;
    int postActionRequests = 0;
    QByteArray postActionStatus = QByteArrayLiteral("200 OK");
    QJsonObject postActionResponse;
    QByteArray id;
    QJsonArray ownTeams;
    bool teamDirectoryFixture = false;
    bool repeatTeamDirectoryPage = false;
    int rejectedTeamDirectoryPage = -1;
    QList<int> teamDirectoryPages;
    QList<QJsonArray> teamDirectoryRows;
    bool groupMemberFixture = false;
    bool repeatGroupMemberPage = false;
    int rejectedGroupMemberPage = -1;
    QList<int> groupMemberPages;
    QList<QJsonArray> groupMemberRows;
    QJsonArray groupDirectoryRows;
    bool dialogSubmitFixture = false;
    bool rejectDialogSubmit = false;
    QList<QJsonObject> dialogSubmissions;
    bool groupMutationFixture = false;
    bool rejectGroupRemoval = false;
    QList<QByteArray> groupMutationRequests;
    QList<QJsonObject> groupMutationPayloads;
    QJsonArray ownChannels;
    int ownChannelRequests = 0;
    QJsonArray ownMemberships;
    QJsonArray presenceRows;
    int statusRequests = 0;
    int changedProfileRequests = 0;
    QByteArray bookmarkStatus = "200 OK";
    QJsonArray channelBookmarkRows;
    QByteArray pageText;
    QString pageUploadId;
    QList<QByteArray> pageUploads;
    QJsonObject pageResponse;
    QList<QByteArray> bookmarkRequests;
    QList<QByteArray> bookmarkBodies;
    int historyRequests = 0;
    QJsonObject cachedPost;
    bool cachedPostMissing = false;
    QVector<QJsonObject> postCreates;
    QJsonObject createdPostResponse;
    bool draftFixture = false;
    bool rejectDraftList = false;
    int draftReads = 0;
    QJsonArray remoteDraftRows;
    QVector<QJsonObject> draftWrites;
    QVector<QJsonObject> postEdits;
    QJsonObject editedPostResponse;
    bool holdIdentity = false;
    bool rejectIdentity = false;
    int transientIdentityResponses = 0;
    QByteArray transientIdentityStatus = QByteArrayLiteral("503 Service Unavailable");
    bool rejectPreferences = false;
    bool holdPreferenceSnapshot = false;
    QVector<QPair<QPointer<QTcpSocket>, QByteArray>> heldPreferenceSnapshots;
    bool directVisibilityFixture = false;
    bool bookmarkPreferenceFixture = false;
    bool rejectBookmarkWrites = false;
    QList<QJsonArray> preferenceDeleteWrites;
    bool rejectDirectVisibility = false;
    QJsonArray ownPreferences;
    QList<QJsonArray> directPreferenceWrites;
    bool teamLeaveFixture = false;
    bool rejectTeamLeave = false;
    QList<QByteArray> teamLeaveRequests;
    bool separateIdentitiesByToken = false;
    bool holdSecondUserPage = false;
    int userPageRequests = 0;
    int pageZeroResponses = 0;
    QVector<QPair<QPointer<QTcpSocket>, QByteArray>> heldSecondPages;
    int identityRequests = 0;
    int logoutRequests = 0;
    int preferencesRequests = 0;
    int profileRequests = 0;
    QJsonObject lookupChannel;
    bool typingProfileFixture = false;
    QJsonObject typingProfiles;
    QList<QJsonArray> typingProfileBatches;
    QByteArray avatarCacheUserId;
    QByteArray redAvatar, blueAvatar;
    int avatarCacheRequests = 0;
    QList<QByteArray> avatarCacheCookies;
    QString webSocketUrl;
    bool tokensEnabled = false;
    QString tokenRoles;
    QByteArray tokenStatus = "200 OK";
    QJsonObject tokenResponse;
    QList<QJsonObject> tokenCreates;
    int clientConfigRequests = 0;
    int postLookupRequests = 0;
    int channelLookupRequests = 0;
    int channelMembershipRequests = 0;
    QList<QByteArray> channelMembershipCookies;
    int contextPageRequests = 0;
    QList<QByteArray> contextPageCookies;
    int teamLookupRequests = 0;
    QList<QByteArray> clientConfigCookies;
    QList<QByteArray> postLookupCookies;
    QList<QByteArray> channelLookupCookies;
    QList<QByteArray> teamLookupCookies;
    int fileRequests = 0;
    int referenceRequests = 0;
    QList<QByteArray> fileCookies;
    QList<QByteArray> referenceCookies;
    QList<QByteArray> identityCookies;
    QList<QByteArray> preferenceCookies;
    QList<QByteArray> profileCookies;
};

inline BackendLoginData credentials(const FakeMattermostServer& server,
                             const QString& token)
{
    BackendLoginData data;
    data.domain = server.origin();
    data.username = token;
    data.token = token;
    return data;
}

inline void checkCookies(const QList<QByteArray>& cookies,
                  const QByteArray& ownToken, const QByteArray& otherToken)
{
    QVERIFY(!cookies.isEmpty());
    for (const QByteArray& cookie : cookies) {
        QVERIFY2(cookie.contains("MMAUTHTOKEN=" + ownToken),
                 "The API request lacked its own server session token");
        QVERIFY2(!cookie.contains(otherToken),
                 "An API request leaked another server's authentication");
    }
}
// Most accounts start in exclusive profiles. This fixture intentionally
// exercises two simultaneously connected sessions, so opt into a shared
// profile explicitly rather than relying on implicit grouping at login.
inline bool activateSimultaneousProfile(AccountManager& manager,
                                 const QStringList& accountIds)
{
    WorkspaceLayout layout = manager.layout();
    WorkspaceLayout::Profile profile;
    profile.id = QStringLiteral("test-simultaneous");
    profile.name = QStringLiteral("Simultaneous");
    profile.accountIds = accountIds;
    WorkspaceLayout::View view;
    view.id = QStringLiteral("test-combined-view");
    view.profileId = profile.id;
    view.name = QStringLiteral("Both");
    view.accountIds = accountIds;
    layout.profiles.append(profile);
    layout.views.append(view);
    layout.activeViewId = view.id;
    QString error;
    const bool result = manager.applyLayoutEdits(layout, &error);
    if (!result)
        qWarning() << "Could not configure simultaneous test View:" << error;
    return result;
}

} // namespace Mattermost::Test
