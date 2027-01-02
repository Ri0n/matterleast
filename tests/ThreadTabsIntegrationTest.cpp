#include <memory>
#include <utility>
#include <QtTest>
#include <QJsonArray>
#include <QFile>
#include <QAction>
#include <QDialogButtonBox>
#include <QComboBox>
#include <QKeySequenceEdit>
#include <QSpinBox>
#include <QCheckBox>
#include "navigation/VimOptions.h"
#include <QFocusEvent>
#include <QKeyEvent>
#include "ui/ShortcutBindings.h"
#include <QTimer>
#include <QVariantAnimation>
#include <QEnterEvent>
#include <QMenu>
#include <QMessageBox>
#include "widgets/InteractiveTextEdit.h"
#include "chat-area/InlineThreadExcerpt.h"
#include "post-collection/CollectionRow.h"
#include <QPushButton>
#include <QJsonDocument>
#include <QDateTime>
#include <QLabel>
#include <QMoveEvent>
#include <QLineEdit>
#include <QTextEdit>
#include <QScopeGuard>
#include <QPalette>
#include <QLayout>
#include <QImage>
#include <QDialog>
#include <QTransform>
#include <QCryptographicHash>
#include <QLoggingCategory>
#include <QStandardPaths>
#include <QSystemTrayIcon>
#include <QSplitter>
#include <QScreen>
#include <QWindow>
#include <QStyle>
#include <QTabWidget>
#include <QScrollBar>
#include <QScrollArea>
#include <QScopedPointer>
#include <QTabBar>
#include <QMouseEvent>
#include <QListWidget>
#include <QToolButton>
#include <QStackedWidget>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QUuid>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QMimeData>
#include "chat-area/outgoing-post/OutgoingPostCreator.h"
#include "chat-area/outgoing-post/OutgoingAttachmentList.h"
#include <QUrlQuery>
#include <QListView>

#include "backend/Backend.h"
#include "backend/PostProps.h"
#include "backend/Account.h"
#include "backend/PendingPostService.h"
#include "AccountTestSession.h"
#include "ViewTabFixture.h"
#include "backend/AccountManager.h"
#include "backend/types/BackendPost.h"
#include "notifications/AccountNotifications.h"
#include "graphics/NotificationMentionDetector.h"
#include "notifications/NotificationManager.h"
#include "application/ApplicationRuntime.h"
#include "backend/FollowingModel.h"
#include "backend/ThreadFollowService.h"
#include "application/ThreadFollowModel.h"
#include "ui/ApplicationAppearance.h"
#include "ui/FocusColor.h"
#include "ui/ButtonFeedback.h"
#include "ui/HeaderMetrics.h"
#include "ui/DocumentTabBar.h"
#include <QProxyStyle>
#include <QPainter>
#include <QStyleOptionTabWidgetFrame>
#include "ui/ThemeIconWidgets.h"
#include "backend/ConversationsManager.h"
#include "channel-tree/SidebarUnreadPreview.h"
#include "backend/PostRepository.h"
#include "backend/DraftService.h"
#include "backend/PostCreateService.h"
#include "backend/AttachmentUploadService.h"
#include "backend/PublicChannelDirectory.h"
#include "backend/types/BackendNewPollData.h"
#include "backend/types/BackendPoll.h"
#include "backend/types/BackendChannel.h"
#include "channel-tree/ChannelTree.h"
#include "channel-tree-dialogs/TeamChannelsListDialog.h"
#include "channel-tree-dialogs/UserSearchDialog.h"
#include "info-dialogs/UserProfileDialog.h"
#include "widgets/LongListWidget.h"
#include "channel-tree/ChannelQuickList.h"
#include "channel-tree/SidebarItem.h"
#include "channel-tree/FollowingNavigation.h"
#include "chat-area/ChatArea.h"
#include "chat-area/ChannelHeaderTextLabel.h"
#include "chat-area/FormattingToolbarOverlay.h"
#include "graphics/AppearancePalette.h"
#include "chat-area/ChatLogWidget.h"
#include "chat-area/OutboxPostSource.h"
#include "chat-area/post/PostWidget.h"
#include "chat-area/post/PostTimestampPresentation.h"
#include "chat-area/ThreadPostSource.h"
#include "post-collection/PostCollectionView.h"
#include "mainwindow.h"
#include "Settings.h"
#include "SettingsWindow.h"
#include "options/ConversationAliases.h"
#include "navigation/NavigationTabBar.h"
#include <QInputDialog>
#include <QTranslator>
#include <QHelpEvent>
#include <QToolTip>
#include <QClipboard>
#include "ui/ConversationActionsMenu.h"
#include "navigation/AppNavigationService.h"
#include "navigation/ChannelPageHost.h"
#include "navigation/NavigationUiController.h"
#include "navigation/ThreadPaneLayout.h"
#include "navigation/ThreadNavigationOptions.h"
#include "ui/IconUtils.h"
#include "ui/AccountTrayBadgeMonitor.h"
#include "ui/OverlayScrollBarManager.h"
#include "options/MLOptions.h"

using namespace Mattermost;

namespace {
QString rootId(int thread) { return QStringLiteral("root%1").arg(thread, 22, 10, QLatin1Char('0')); }
QString replyId(int thread, int reply) { return QStringLiteral("reply%1_%2").arg(thread).arg(reply); }
QString channelPostId(int postIndex) { return QStringLiteral("channel_post_%1").arg(postIndex); }
QJsonObject channelPost(int postIndex)
{
    const qint64 time = 1000000000000LL + postIndex * 1000;
    return QJsonObject {{"id", channelPostId(postIndex)},
                        {"channel_id", "channel"}, {"user_id", "user"},
                        {"root_id", ""},
                        {"message", QStringLiteral("Channel post %1").arg(postIndex)},
                        {"create_at", time}, {"update_at", time}};
}
QString serverBaseUrl(const QTcpServer& server)
{
    return QStringLiteral("http://127.0.0.1:%1/").arg(server.serverPort());
}
QString sessionKey(const QString& host, const QString& user = QStringLiteral("user"))
{
    return QStringLiteral("navigation_session/") + QString::fromLatin1(
        QCryptographicHash::hash((host + QChar(0x1f) + user).toUtf8(),
                                QCryptographicHash::Sha256).toHex());
}
QJsonObject post(int thread, int reply = 0)
{
    const qint64 time = 1000000000000LL + thread * 1000 + reply;
    QJsonObject result {{"id", reply ? replyId(thread, reply) : rootId(thread)},
                        {"channel_id", "channel"}, {"user_id", "user"},
                        {"root_id", reply ? rootId(thread) : QString()},
                        {"message", QStringLiteral("Thread %1, post %2").arg(thread).arg(reply)},
                        {"create_at", time}, {"update_at", time}};
    if (!reply) {
        result.insert("reply_count", 3);
        result.insert("last_reply_at", time + 3);
    }
    return result;
}

// Restoring a post centre preserves its signed fractional offset from the
// viewport centre whenever that content position is reachable. If it would
// require scrolling beyond the actual beginning/end of the thread, the
// scrollbar must stop at that boundary instead. Removing the old formatting
// toolbar from the footer changed the available viewport height, exposing
// exactly this edge case in a short, fully resident test thread.
bool semanticBookmarkRestored(ChatLogWidget* view,
                              const ChatLogWidget::SemanticViewportBookmark& saved)
{
    if (!view || !view->source() || !view->findPost(saved.postId)) return false;
    const int index = view->source()->indexOfPost(saved.postId);
    qreal actualFraction = 0.0;
    if (index < 0 || !view->captureSemanticAnchorFraction(
            index, saved.point, actualFraction)) {
        return false;
    }
    if (qAbs(actualFraction - saved.fraction) < 0.06) return true;

    // The fractional difference is proportional to the remaining content
    // offset needed to put the same measured anchor back on the saved Y.
    const QScrollBar* bar = view->verticalScrollBar();
    const qreal requiredOffset = bar->value()
        + (actualFraction - saved.fraction) * view->viewport()->height();
    return (bar->value() == bar->minimum()
            && requiredOffset < bar->minimum())
        || (bar->value() == bar->maximum()
            && requiredOffset > bar->maximum());
}

class Server : public QTcpServer
{
public:
    void useTwoCategories()
    {
        startupChannels = true;
        secondChannel = true;
        sidebarMutationSnapshot = QJsonDocument::fromJson(R"({
            "categories":[
                {"id":"fav","team_id":"team","type":"favorites","display_name":"Favorites","channel_ids":["channel_other"]},
                {"id":"dm","team_id":"team","type":"direct_messages","display_name":"Direct Messages","channel_ids":["channel"]}
            ],"order":["fav","dm"]
        })").object();
    }

    QList<QUrl> mentionRequests;
    QStringList postLookups;
    int pendingPostLookups = 0;
    int peakPostLookups = 0;
    QStringList threadLookups;
    QStringList accountChannelLookups;
    QStringList channelContextRequests;
    int channelTailRequests = 0;
    int channelViewRequests = 0;
    bool urgentMention = false;
    int channelRootCount = 0;
    int accountChannelResponses = 0;
    int sidebarCategoryRequests = 0;
    int delayMs = 0;
    int pollCommands = 0;
    int attachmentUploads = 0;
    bool publicDirectoryFixture = false;
    bool collectionFixture = false;
    int publicJoinRequests = 0;
    bool failPublicPage = false;
    QList<int> publicPageRequests;
    QStringList publicSearchTerms;
    int publicSearchResponses = 0;
    QStringList postActionRequests;
    bool rejectPin = false;
    bool rejectPinRefresh = false;
    int replyCount = 3;
    int returnedReplies = 0;
    bool failPost = false;
    QJsonObject createdPostResponse;
    int postCreateRequests = 0;
    bool startupChannels = false;
    bool secondChannel = false;
    bool crtMentionFixture = false;
    bool unreadReplyFixture = false;
    QString unreadRootTarget;
    bool latestFromPeer = false;
    bool tallChannelPosts = false;
    QJsonObject channelFixturePost(int index) const
    {
        auto object = channelPost(index);
        if (latestFromPeer && index == channelRootCount) object.insert("user_id", "peer");
        if (tallChannelPosts && (index == 2 || index == 3))
            object.insert("message", QStringLiteral("Line A\n\n").repeated(80));
        if (!unreadRootTarget.isEmpty()) {
            object.insert("user_id", "peer");
            if (channelPostId(index) == unreadRootTarget || index == 8) {
                object.insert("reply_count", 3);
                object.insert("last_reply_at", object.value("create_at").toVariant().toLongLong() + 3);
            }
        }
        return object;
    }
    QList<QUrl> unreadPostRequests;
    bool threadSnapshotFixture = false;
    QList<QUrl> observedRequests;
    bool cleanupFixture = false;
    int cleanupPages = 0;
    QStringList cleanupLookups;
    QStringList cleanupDeletes;
    std::function<void()> onCleanupLookup;
    const qint64 recent = QDateTime::currentMSecsSinceEpoch() - 60000;
    QJsonObject cleanupRow(int number) const
    {
        auto root = post(number);
        if (number > 200)
            root.insert("create_at", recent);
        if (number <= 103)
            root.insert("user_id", "peer");
        const auto activity = number > 200 || number <= 103 || number == 107 ? recent : 1000000000000LL + number * 1000 + 3;
        return QJsonObject{{"id", rootId(number)}, {"post", root},
                           {"last_reply_at", qint64(activity)}, {"last_viewed_at", 0},
                           {"unread_replies", 2}, {"unread_mentions", 1}};
    }
    bool failUnreadThreadSnapshot = false;
    bool pagedThreads = false;
    bool failHistoryPage = false;
    qint64 pageTime = 0;
    QStringList olderRequests;
    QUrl lastOlderRequest;
    bool emptyThreadSnapshot = false;
    int threadMembershipStatus = 404;
    int membershipRequests = 0;
    bool rejectFollowMutation = false;
    QList<QByteArray> followMutations;
    bool malformedCategorySnapshot = false;
    bool rejectNextSidebarMutation = false;
    QJsonObject sidebarMutationSnapshot;
    QList<QJsonDocument> sidebarMutations;
    Server()
    {
        connect(this, &QTcpServer::newConnection, this, [this] {
            while (hasPendingConnections()) {
                auto* socket = nextPendingConnection();
                connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
                connect(socket, &QTcpSocket::readyRead, socket, [this, socket] {
                    const QByteArray input = socket->property("input").toByteArray() + socket->readAll();
                    socket->setProperty("input", input);
                    if (!input.contains("\r\n\r\n") || socket->property("replied").toBool()) return;
                    const QUrl url(QString::fromUtf8(input.split(' ').value(1)));
                    const bool sidebarPut = !sidebarMutationSnapshot.isEmpty()
                        && input.startsWith("PUT ") && url.path().contains("/channels/categories");
                    QJsonDocument sidebarPayload;
                    const bool publicSearch = publicDirectoryFixture
                        && url.path() == "/api/v4/teams/team/channels/search";
                    if (sidebarPut || publicSearch || (collectionFixture && url.path().endsWith("/posts/search"))
                        || url.path() == "/api/v4/files"
                        || url.path() == "/api/v4/commands/execute") {
                        const int end = input.indexOf("\r\n\r\n");
                        int length = 0;
                        for (const auto& line : input.left(end).split('\n')) {
                            if (line.toLower().startsWith("content-length:"))
                                length = line.mid(line.indexOf(':') + 1).trimmed().toInt();
                        }
                        if (input.size() < end + 4 + length) return;
                        if (sidebarPut || publicSearch) {
                            sidebarPayload = QJsonDocument::fromJson(input.mid(end + 4, length));
                        }
                    }
                    socket->setProperty("replied", true);
                    if (threadSnapshotFixture) observedRequests.append(url);
                    const QStringList parts = url.path().split('/', Qt::SkipEmptyParts);
                    QByteArray body = "[]";
                    bool failed = false;
                    bool postLookup = false;
                    QByteArray status;
                    const bool teamChannels = url.path().startsWith("/api/v4/users/me/teams/")
                        && url.path().endsWith("/channels");
                    const bool accountChannels = url.path() == "/api/v4/users/me/channels";
                    if (accountChannels) accountChannelLookups.push_back(url.path());
                    if (url.path() == "/api/v4/users/autocomplete") {
                        mentionRequests.append(url);
                        const QUrlQuery params(url);
                        const auto name = params.queryItemValue("name");
                        if (name == "test" && params.hasQueryItem("in_channel"))
                            body = R"({"users":[{"id":"a","username":"test.member"}],"out_of_channel":[{"id":"b","username":"test.team"}]})";
                        else if (name == "test")
                            body = R"({"users":[{"id":"a","username":"test.member"},{"id":"c","username":"test.global"}]})";
                        else if (name == "member")
                            body = R"({"users":[{"id":"d","username":"member.extra"},{"id":"e","username":"member"}]})";
                        else
                            body = R"({"users":[]})";
                    } else if (url.path() == "/api/v4/users/username/missing.name") {
                        body = R"({"id":"f","username":"missing.name"})";
                    } else if (!createdPostResponse.isEmpty() && input.startsWith("POST ")
                        && url.path() == "/api/v4/posts") {
                        ++postCreateRequests;
                        body = QJsonDocument(createdPostResponse).toJson(QJsonDocument::Compact);
                    } else if (publicDirectoryFixture && input.startsWith("POST ")
                               && url.path() == "/api/v4/channels/public-0/members") {
                        ++publicJoinRequests;
                        body = R"({"channel_id":"public-0","user_id":"user"})";
                    } else if (publicDirectoryFixture && url.path() == "/api/v4/channels/public-0") {
                        body = R"({"id":"public-0","team_id":"team","type":"O","name":"public-0","display_name":"public-0"})";
                    } else if (publicDirectoryFixture && url.path() == "/api/v4/teams/team/channels") {
                        const int page = QUrlQuery(url).queryItemValue("page").toInt();
                        publicPageRequests.append(page);
                        failed = failPublicPage;
                        QJsonArray rows;
                        const int count = page == 0 ? PublicChannelsPerPage : (page == 1 ? 3 : 0);
                        for (int i = 0; i < count; ++i) {
                            const auto id = QStringLiteral("public-%1").arg(page * PublicChannelsPerPage + i);
                            rows.append(QJsonObject{{"id", id}, {"type", "O"},
                                {"team_id", "team"}, {"display_name", id}});
                        }
                        body = QJsonDocument(rows).toJson(QJsonDocument::Compact);
                    } else if (publicSearch) {
                        const auto term = sidebarPayload.object().value("term").toString();
                        publicSearchTerms.append(term);
                        body = QJsonDocument(QJsonArray{QJsonObject{
                            {"id", term}, {"type", "O"}, {"team_id", "team"},
                            {"display_name", term}}}).toJson(QJsonDocument::Compact);
                    } else if (publicDirectoryFixture && url.path() == "/api/v4/channels/stats/member_count") {
                        body = R"({"public-0":42,"fresh":17})";
                    } else if (url.path().endsWith("/configuration") && url.path().contains("matterpoll")) {
                        body = R"({"trigger":"poll"})";
                    } else if (url.path() == "/api/v4/commands/execute") {
                        ++pollCommands;
                        body = "{}";
                    } else if (url.path() == "/api/v4/files") {
                        ++attachmentUploads;
                        body = R"({"file_infos":[{"id":"file-1"}]})";
                    } else if (url.path() == "/api/v4/reactions"
                               || url.path().contains("/reactions/")
                               || url.path().endsWith("/pin") || url.path().endsWith("/unpin")
                               || (url.path().contains("/preferences")
                                   && !input.startsWith("GET "))) {
                        postActionRequests.push_back(QString::fromUtf8(input.split(' ').value(0))
                                                     + QLatin1Char(' ') + url.path());
                        failed = rejectPin && (url.path().endsWith("/pin") || url.path().endsWith("/unpin"));
                        body = "{}";
                    } else if (url.path().endsWith("/pinned")) {
                        failed = rejectPinRefresh;
                        body = R"({"order":[],"posts":{}})";
                    } else if (sidebarPut) {
                        sidebarMutations.append(sidebarPayload);
                        failed = rejectNextSidebarMutation;
                        rejectNextSidebarMutation = false;
                        if (!failed) {
                            if (url.path().endsWith("/order")) {
                                sidebarMutationSnapshot.insert("order", sidebarPayload.array());
                            } else {
                                QJsonArray categories = sidebarMutationSnapshot.value("categories").toArray();
                                const QJsonArray updates = sidebarPayload.isArray()
                                    ? sidebarPayload.array() : QJsonArray{sidebarPayload.object()};
                                for (const auto& update : updates) {
                                    const QString id = update.toObject().value("id").toString();
                                    for (int i = 0; i < categories.size(); ++i) {
                                        if (categories.at(i).toObject().value("id").toString() == id)
                                            categories.replace(i, update);
                                    }
                                }
                                sidebarMutationSnapshot.insert("categories", categories);
                            }
                        }
                        body = sidebarPayload.toJson(QJsonDocument::Compact);
                    } else if (cleanupFixture && url.path().endsWith("/threads")) {
                        QJsonArray rows;
                        const QUrlQuery query(url);
                        if (query.queryItemValue("extended") == "false") {
                            ++cleanupPages;
                            if (query.queryItemValue("before").isEmpty()) {
                                for (int i = 300; i > 200; --i)
                                    rows.append(cleanupRow(i));
                            } else if (query.queryItemValue("before") == rootId(201)) {
                                for (int i = 107; i >= 101; --i)
                                    rows.append(cleanupRow(i));
                            }
                        }
                        body = QJsonDocument(QJsonObject{{"threads", rows}}).toJson();
                    } else if (cleanupFixture && url.path().startsWith("/api/v4/users/user/teams/team/threads/")) {
                        if (input.startsWith("DELETE ") && parts.last() == "following") {
                            cleanupDeletes.append(parts.at(parts.size() - 2));
                            body = "{}";
                        } else if (input.startsWith("GET ") && parts.at(parts.size() - 2) == "threads") {
                            cleanupLookups.append(parts.last());
                            auto row = cleanupRow(parts.last().right(3).toInt());
                            if (parts.last() == rootId(104))
                                row.insert("last_reply_at", recent);
                            if (onCleanupLookup) onCleanupLookup();
                            body = QJsonDocument(row).toJson();
                        }
                    } else if (threadSnapshotFixture
                               && url.path() == "/api/v4/users/user/teams/team/threads/" + rootId(101)) {
                        ++membershipRequests;
                        if (threadMembershipStatus == 404)
                            status = "404 Not Found";
                        else if (threadMembershipStatus == 500)
                            failed = true;
                        body = "{}";
                    } else if (threadSnapshotFixture
                               && url.path() == "/api/v4/users/user/teams/team/threads/" + rootId(101) + "/following") {
                        const auto method = input.split(' ').value(0);
                        followMutations.append(method);
                        failed = rejectFollowMutation;
                        if (!failed)
                            threadMembershipStatus = method == "PUT" ? 200 : 404;
                        body = "{}";
                    } else if (threadSnapshotFixture && url.path().endsWith("/threads")) {
                        const bool unread = QUrlQuery(url).queryItemValue("unread") == "true";
                        failed = unread && failUnreadThreadSnapshot;
                        QJsonArray threads;
                        if (pagedThreads && !unread) {
                            const auto before = QUrlQuery(url).queryItemValue("before");
                            if (before.isEmpty()) {
                                for (int i = 125; i > 100; --i)
                                    threads.append(QJsonObject{{"id", rootId(i)}, {"post", post(i)},
                                        {"last_reply_at", pageTime ? pageTime + i : 0}});
                            } else {
                                failed = failHistoryPage;
                                olderRequests.append(before);
                                lastOlderRequest = url;
                                threads.append(QJsonObject{{"id", rootId(100)}, {"post", post(100)},
                                    {"last_reply_at", pageTime ? pageTime + 100 : 0}});
                            }
                        } else if (!emptyThreadSnapshot) {
                            threads.append(QJsonObject{
                                {"id", rootId(101)}, {"post", post(101)},
                                {"unread_replies", unread ? 2 : 0}});
                        }
                        body = QJsonDocument(QJsonObject{{"threads", threads}})
                            .toJson(QJsonDocument::Compact);
                    } else if ((unreadReplyFixture || !unreadRootTarget.isEmpty())
                        && url.path() == "/api/v4/users/me/channels/channel/posts/unread") {
                        unreadPostRequests.append(url);
                        if (!unreadRootTarget.isEmpty()
                            && QUrlQuery(url).queryItemValue("collapsedThreads") == "true") {
                            const int first = unreadRootTarget.mid(QStringLiteral("channel_post_").size()).toInt();
                            const int limit = QUrlQuery(url).queryItemValue("limit_after").toInt();
                            QJsonArray order;
                            QJsonObject posts;
                            for (int i = first; i <= channelRootCount && i < first + limit; ++i) {
                                order.prepend(channelPostId(i));
                                posts.insert(channelPostId(i), channelFixturePost(i));
                            }
                            body = QJsonDocument(QJsonObject{
                                {"order", order}, {"posts", posts}
                            }).toJson(QJsonDocument::Compact);
                        } else {
                            body = R"({"order":["reply-1"],"posts":{"reply-1":{"id":"reply-1","root_id":"thread-1"}}})";
                        }
                    } else if (crtMentionFixture && url.path() == "/api/v4/config/client") {
                        body = R"({"CollapsedThreads":"always_on"})";
                    } else if (crtMentionFixture
                               && url.path() == "/api/v4/users/user/channel_members") {
                        body = QJsonDocument(QJsonArray {QJsonObject {
                            {"channel_id", "channel"}, {"msg_count", 5}, {"msg_count_root", 5},
                            {"mention_count", int(urgentMention)}, {"mention_count_root", int(urgentMention)},
                            {"urgent_mention_count", int(urgentMention)}, {"last_viewed_at", 1000}
                        }}).toJson(QJsonDocument::Compact);
                    } else if (startupChannels && url.path() == "/api/v4/users/me/teams") {
                        body = R"([{"id":"team","name":"team","display_name":"Team"}])";
                    } else if (startupChannels && (accountChannels || teamChannels)) {
                        QJsonObject info {{"id", "channel"}, {"type", "G"},
                                          {"display_name", "Test chat"}};
                        if (channelRootCount > 0) {
                            info.insert("total_msg_count_root", channelRootCount);
                            info.insert("total_msg_count", channelRootCount);
                            info.insert("last_root_post_at",
                                        channelPost(channelRootCount).value("create_at"));
                        }
                        QJsonArray channels {info};
                        if (secondChannel) {
                            channels.append(QJsonObject {
                                {"id", "channel_other"}, {"type", "G"},
                                {"display_name", "Other chat"}});
                        }
                        body = QJsonDocument(channels).toJson(QJsonDocument::Compact);
                    } else if (startupChannels && url.path().endsWith("/channels/categories")) {
                        ++sidebarCategoryRequests;
                        if (!sidebarMutationSnapshot.isEmpty())
                            body = QJsonDocument(sidebarMutationSnapshot).toJson(QJsonDocument::Compact);
                        else
                            body = malformedCategorySnapshot ? R"({"categories":[{"type":"custom"}],"order":[]})" : secondChannel
                            ? R"({"categories":[{"id":"dm","team_id":"team","type":"direct_messages","display_name":"Direct Messages","channel_ids":["channel","channel_other"]}],"order":["dm"]})"
                            : R"({"categories":[{"id":"dm","team_id":"team","type":"direct_messages","display_name":"Direct Messages","channel_ids":["channel"]}],"order":["dm"]})";
                    }
                    if (url.path() == "/api/v4/channels/members/me/view")
                        ++channelViewRequests;
                    if (channelRootCount > 0
                        && url.path() == "/api/v4/channels/channel/posts") {
                        const QUrlQuery query(url);
                        const QString before = query.queryItemValue("before");
                        const QString after = query.queryItemValue("after");
                        if (!before.isEmpty() || !after.isEmpty()) {
                            channelContextRequests.push_back(before.isEmpty() ? after : before);
                        } else if (query.queryItemValue("page").toInt() == 0) {
                            ++channelTailRequests;
                        }
                        int first = 1;
                        int last = channelRootCount;
                        if (!before.isEmpty()) {
                            last = std::min(last,
                                before.mid(QStringLiteral("channel_post_").size()).toInt() - 1);
                        } else if (!after.isEmpty()) {
                            first = std::max(first,
                                after.mid(QStringLiteral("channel_post_").size()).toInt() + 1);
                        }
                        const int perPage = std::max(1,
                            query.queryItemValue("per_page").toInt());
                        const int page = std::max(0,
                            query.queryItemValue("page").toInt());
                        QJsonObject posts;
                        QJsonArray order;
                        int skipped = page * perPage;
                        int returned = 0;
                        for (int i = last; i >= first && returned < perPage; --i) {
                            if (skipped-- > 0) continue;
                            posts.insert(channelPostId(i), channelFixturePost(i));
                            order.append(channelPostId(i));
                            ++returned;
                        }
                        body = QJsonDocument(QJsonObject {
                            {"posts", posts}, {"order", order},
                            {"prev_post_id", first > 1 ? channelPostId(first - 1) : QString()},
                            {"next_post_id", last < channelRootCount
                                ? channelPostId(last + 1) : QString()}
                        }).toJson(QJsonDocument::Compact);
                    }
                    if (cleanupFixture && url.path().endsWith("/thread")) {
                        const auto id = parts.at(parts.size() - 2);
                        const auto n = id.right(3).toInt();
                        const bool older = !QUrlQuery(url).queryItemValue("fromPost").isEmpty();
                        auto reply = post(n, older ? 1 : 2);
                        reply.insert("user_id", older || n == 103 ? "user" : "peer");
                        if (!older && n != 107) reply.insert("create_at", recent);
                        const QJsonObject posts{{id, cleanupRow(n).value("post")},
                            {reply.value("id").toString(), reply}};
                        body = QJsonDocument(QJsonObject{{"posts", posts}, {"has_next", n == 101 && !older}}).toJson();
                    } else if (collectionFixture && (url.path().endsWith("/posts/flagged")
                                                       || url.path().endsWith("/posts/search"))) {
                        const auto item = post(101, 2);
                        const auto id = item.value("id").toString();
                        body = QJsonDocument(QJsonObject{{"posts", QJsonObject{{id, item}}},
                                                         {"order", QJsonArray{id}}}).toJson(QJsonDocument::Compact);
                    } else if (parts.size() >= 4 && parts.at(2) == "posts") {
                        const QString root = parts.at(3);
                        const bool channelRoot = root.startsWith("channel_post_");
                        const int thread = channelRoot
                            ? root.mid(QStringLiteral("channel_post_").size()).toInt()
                            : root.mid(4).toInt();
                        QJsonObject rootPost = channelRoot ? channelFixturePost(thread) : post(thread);
                        if (!channelRoot) {
                            rootPost.insert("reply_count", replyCount);
                            rootPost.insert("last_reply_at", 1000000000000LL + thread * 1000 + replyCount);
                        }
                        if (parts.size() == 4) {
                            postLookup = true;
                            ++pendingPostLookups;
                            peakPostLookups = qMax(peakPostLookups, pendingPostLookups);
                            postLookups.push_back(root);
                            failed = failPost;
                            if (root.startsWith("reply")) {
                                const auto ids = root.mid(5).split('_');
                                rootPost = post(ids.value(0).toInt(), ids.value(1).toInt());
                            }
                            body = QJsonDocument(rootPost).toJson(QJsonDocument::Compact);
                        } else if (parts.at(4) == "thread") {
                            threadLookups.push_back(root);
                            QJsonObject posts {{root, rootPost}};
                            QJsonArray order {root};
                            const QUrlQuery query(url);
                            const qint64 cursor = query.queryItemValue("fromCreateAt").toLongLong();
                            const bool backward = query.queryItemValue("direction") == "up";
                            QList<int> selected;
                            for (int i = 1; i <= replyCount; ++i) {
                                const qint64 time = post(thread, i).value("create_at").toVariant().toLongLong();
                                if (!cursor || (backward ? time < cursor : time > cursor)) selected.push_back(i);
                            }
                            if (backward) std::reverse(selected.begin(), selected.end());
                            const int limit = query.queryItemValue("perPage").toInt();
                            const bool hasNext = selected.size() > limit;
                            selected = selected.mid(0, limit);
                            returnedReplies += selected.size();
                            for (int i : selected) {
                                auto reply = post(thread, i);
                                reply.insert("root_id", root);
                                posts.insert(replyId(thread, i), reply);
                                order.append(replyId(thread, i));
                            }
                            body = QJsonDocument(QJsonObject {{"posts", posts}, {"order", order},
                                                             {"has_next", hasNext}}).toJson(QJsonDocument::Compact);
                        }
                    }
                    const QByteArray response = "HTTP/1.1 " + (status.isEmpty() ? QByteArray(failed ? "500 Failed" : "200 OK") : status)
                        + "\r\nContent-Type: application/json\r\nConnection: close\r\nContent-Length: "
                        + QByteArray::number(body.size()) + "\r\n\r\n" + body;
                    QTimer::singleShot(delayMs, socket, [this, socket, response, accountChannels, publicSearch, postLookup] {
                        if (postLookup) --pendingPostLookups;
                        socket->write(response);
                        socket->disconnectFromHost();
                        if (accountChannels) ++accountChannelResponses;
                        if (publicSearch) ++publicSearchResponses;
                    });
                });
            }
        });
    }
};

void seedUnreadChannel(Server& server, SingleAccountTestSession& fixture, bool cacheTail)
{
    auto& account = fixture.account;
    auto& backend = fixture.backend;
    backend.networkSession().setHost(serverBaseUrl(server));
    auto& storage = backend.getStorage();
    QVERIFY(AccountTestSession::seedLoginUser(backend, {{"id", "user"}, {"username", "tester"}}));
    QVERIFY(storage.addUser({{"id", "peer"}, {"username", "peer"}}));
    auto* team = storage.addTeam({{"id", "team"}, {"name", "team"}});
    QVERIFY(team);
    auto* channel = storage.addTeamChannel(*team, {
        {"id", "channel"}, {"team_id", team->id}, {"type", "O"},
        {"name", "general"}, {"display_name", "General"},
        {"total_msg_count", server.channelRootCount}, {"total_msg_count_root", server.channelRootCount},
        {"last_post_at", channelPost(server.channelRootCount).value("create_at")},
        {"last_root_post_at", channelPost(server.channelRootCount).value("create_at")}});
    QVERIFY(channel);
    if (cacheTail)
        QVERIFY(channel->addPost(server.channelFixturePost(server.channelRootCount)));
    SidebarCategory category;
    category.id = QStringLiteral("channels");
    category.teamId = team->id;
    category.type = QStringLiteral("channels");
    category.channelIds = QStringList{channel->id};
    SidebarTeamState state;
    state.categories.insert(category.id, category);
    state.order << category.id;
    auto& sidebar = account.conversations();
    sidebar.applyLocalTeamState(team->id, state);
    sidebar.retrieveClientConfig();
    sidebar.retrieveChannelMemberships();
    QTRY_VERIFY(sidebar.usesRootUnreadCounts(*channel));
    QVERIFY(sidebar.isChannelTracked(channel->id));
    QVERIFY(sidebar.isChannelUnread(*channel));
    QVERIFY(!account.following().findEntry(channel->id));
}

// The historical disk snapshot tests remain unbound to a View until the
// account-qualified View persistence format is implemented. They attach a
// real account through the normal MainWindow path; only their snapshot
// readiness gate is a fixture concern.
bool attachSnapshotFixture(MainWindow& window, Account& account)
{
    Backend& backend = *account.backend();
    auto* tree = window.findChild<ChannelTree*>(QStringLiteral("channelList"));
    if (!tree) return false;

    struct Readiness {
        bool membershipsReady = false;
        QSet<QString> populatedTeams;
    };
    auto state = std::make_shared<Readiness>();
    QPointer<MainWindow> guard(&window);
    QPointer<Backend> source(&backend);
    const auto restore = [state, guard, source] {
        if (!guard || !source || !state->membershipsReady
            || !source->accountCatalogReady())
            return;
        for (const auto& team : source->getStorage().teams)
            if (!state->populatedTeams.contains(team.first)) return;
        NavigationUiController::instance(*guard).restoreSession();
    };
    backend.startAccountData();
    QObject::connect(&backend, &Backend::onAllTeamChannelsPopulated, &window, restore);
    QObject::connect(tree, &ChannelTree::teamSidebarPopulated, &window,
                     [state, restore](const QString& teamId) {
        state->populatedTeams.insert(teamId);
        restore();
    });
    window.setVisibleAccounts({account.id()}, {}, QStringLiteral("recent"));
    if (!AccountTestSession::present(window, account)) return false;
    window.selectPresentationBackend(&backend);
    account.conversations().retrieveChannelMemberships([state, restore] {
        state->membershipsReady = true;
        restore();
    });
    return true;
}
}

class ThreadTabsIntegrationTest : public QObject
{
    Q_OBJECT
    // A distinctive baseline lets us detect a straight remnant independently
    // of the platform style and distinguish the curve from the header fill.
    struct SeparatorStyle final : QProxyStyle {
        void drawPrimitive(PrimitiveElement element, const QStyleOption* option, QPainter* painter,
                           const QWidget* widget) const override
        {
            if (element == PE_FrameTabBarBase) {
                auto line = option->rect;
                line.setTop(line.bottom());
                painter->fillRect(line, QColor("#fe00fe"));
                return;
            }
            QProxyStyle::drawPrimitive(element, option, painter, widget);
        }
    };

    static void checkHeaderArc(QWidget* host, QWidget* panel, bool right)
    {
        const auto origin = panel->mapTo(host, QPoint());
        QVERIFY(origin.y() > 0);
        const auto image = host->grab(QRect(origin + QPoint(right ? panel->width() - 10 : 0, -1),
                                      QSize(10, 11))).toImage();
        const auto hasLine = [&](int x, int y, int w, int h) {
            const auto scale = image.devicePixelRatio();
            for (int i = qRound(x * scale); i < qRound((x + w) * scale); ++i) {
                for (int j = qRound(y * scale); j < qRound((y + h) * scale); ++j) {
                    const auto color = image.pixelColor(right ? image.width() - i - 1 : i, j);
                    if (qMin(color.red(), color.blue()) - color.green() > 90) return true;
                }
            }
            return false;
        };
        // Only the inside join can carry the fading sidebar baseline.
        if (!right && !qobject_cast<QTabWidget*>(host)) {
            QVERIFY(hasLine(0, 0, 1, 1));
            QVERIFY(!hasLine(4, 0, 1, 1));
        } else {
            QVERIFY(!hasLine(0, 0, 4, 1));
        }
        QVERIFY(hasLine(8, 0, 2, 1));
        QVERIFY(hasLine(1, 2, 4, 4));
        QVERIFY(hasLine(0, 6, 1, 2));
        // At the vertical tangent the stroke must end outside the header.
        QVERIFY(!hasLine(0, 10, 1, 1));
    }

    static void checkTabPalette(QTabBar* bar, QWidget* header, const QColor& expected, const QColor& surface)
    {
        QVERIFY(bar->isVisible());
        QVERIFY(header->isVisible());
        const auto row = header->grab(QRect(0, 0, header->width(), 1)).toImage();
        const auto fill = row.pixelColor(row.width() / 2, 0);
        QCOMPARE(fill, expected);
        QCOMPARE(row.pixelColor(0, 0), expected);
        QCOMPARE(bar->palette().color(documentHeaderRole()), expected);
        QCOMPARE(bar->palette().color(QPalette::Base), surface);
        // Fusion shades the tab but the edge joining the header must
        // use the header brush, even for the unmodified system palette.
        if (qApp->style()->objectName() == QLatin1String("fusion")) {
            const auto pixels = bar->grab().toImage();
            const auto rect = bar->tabRect(bar->currentIndex()).intersected(bar->rect());
            QVERIFY(!rect.isEmpty());
            const int x = qRound(rect.center().x() * pixels.devicePixelRatio());
            QCOMPARE(pixels.pixelColor(x, pixels.height() - 1), fill);
        }
        QVERIFY(bar->drawBase());
        QVERIFY(bar->styleSheet().isEmpty());
    }

    static void checkTabSubtext(QTabBar* bar, bool navigation)
    {
        const auto pixels = bar->grab().toImage();
        // The thread preposition uses subtext even on selected tabs.
        const auto saved = bar->palette();
        auto changed = saved;
        changed.setColor(QPalette::PlaceholderText, QColor("#da2772"));
        bar->setPalette(changed);
        const auto recolored = bar->grab().toImage();
        bar->setPalette(saved);
        for (int i = 0; i < bar->count(); ++i) {
            auto area = bar->tabRect(i);
            const auto scale = pixels.devicePixelRatio();
            if (auto* prefix = bar->tabButton(i, QTabBar::LeftSide);
                navigation && prefix) {
                const int side = qRound(prefix->height() * scale);
                const QRect icon(prefix->pos() * scale, QSize(side, side));
                QCOMPARE(pixels.copy(icon) != recolored.copy(icon), i != bar->currentIndex());
                if (prefix->width() > prefix->height()) {
                    const QRect word(icon.right() + 1, icon.top(), qRound(prefix->width() * scale) - side, side);
                    QVERIFY(pixels.copy(word) != recolored.copy(word));
                }
                area.setLeft(prefix->geometry().right() + 1);
            }
            const QRect crop(area.topLeft() * scale, area.size() * scale);
            QCOMPARE(pixels.copy(crop) != recolored.copy(crop),
                     navigation && i != bar->currentIndex());
        }
    }

    static void checkChatHeader(ChatArea* area, const QColor& color)
    {
        QVERIFY(area && area->isVisible());
        const int top = area->chatLog()->y();
        QVERIFY(top > 1);
        const auto pixels = area->grab().toImage();
        for (int x : {0, area->width() / 2, area->width() - 1}) {
            for (int y : {0, top - 2})
                QCOMPARE(pixels.pixelColor(QPoint(x, y) * pixels.devicePixelRatio()), color);
            const auto rule = color == area->chatLog()->chatBackgroundColor()
                ? area->palette().color(QPalette::Mid) : color;
            QCOMPARE(pixels.pixelColor(QPoint(x, top - 1) * pixels.devicePixelRatio()), rule);
        }
    }

    static void checkPaneEdges(QWidget* frame, QColor expected = {})
    {
        QVERIFY(frame && frame->isVisible());
        QCOMPARE(frame->geometry().left(), 0);
        QCOMPARE(frame->width(), frame->parentWidget()->width());
        QImage pixels(frame->size(), QImage::Format_ARGB32_Premultiplied);
        pixels.fill(Qt::transparent);
        frame->render(&pixels, QPoint(), QRegion(), QWidget::DrawChildren);
        const QRgb stroke = (expected.isValid() ? expected : frame->palette().color(QPalette::Highlight)).rgba();
        // Sample across a dash period so insert mode is covered too.
        for (int line : {0, pixels.height() - 1}) {
            bool painted = false;
            for (int x = 4; x < 20; ++x)
                painted |= pixels.pixel(x, line) == stroke;
            QVERIFY(painted);
        }
        for (int x : {0, pixels.width() - 1}) {
            bool painted = false;
            for (int y = 4; y < 20; ++y)
                painted |= pixels.pixel(x, y) == stroke;
            QVERIFY(painted);
        }
    }

    static void checkVimFocusColor(QWidget* frame)
    {
        checkPaneEdges(frame);
        const auto saved = selectionColors();
        const auto restore = qScopeGuard([saved] { selectionColors() = saved; });
        auto& colors = selectionColors();
        colors.vimFocus = QColor("#13579b");
        checkPaneEdges(frame, colors.vimFocus);
    }

private slots:
    void threadMentionsSearchParentChannelBeforeGlobalDirectory()
    {
        Server server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        SingleAccountTestSession fixture(QStringLiteral("thread-mentions"));
        auto& backend = fixture.backend;
        backend.networkSession().setHost(serverBaseUrl(server));
        auto& storage = backend.getStorage();
        QVERIFY(AccountTestSession::seedLoginUser(backend, {{"id", "user"}, {"username", "author"}}));
        auto* team = storage.addTeam({{"id", "team"}, {"name", "team"}});
        QVERIFY(team);
        auto* channel = storage.addTeamChannel(*team, {
            {"id", "channel"}, {"team_id", "team"}, {"type", "O"}, {"name", "general"}});
        QVERIFY(channel);
        for (int i = 0; i <= 3; ++i) channel->addPost(post(42, i));
        const auto previousColors = selectionColors();
        const auto restoreColors = qScopeGuard([previousColors] { selectionColors() = previousColors; });
        selectionColors() = AppearancePalette::builtinForScheme(QStringLiteral("mattermostish")).selection;
        ChatArea area(&fixture.account, *channel, rootId(42), nullptr);
        area.resize(640, 600);
        area.show();
        area.activateWindow();
        auto* editor = area.findChild<OutgoingPostCreator*>();
        QVERIFY(editor);
        editor->setFocus();
        QTRY_VERIFY(editor->hasFocus());
        const auto suggestions = [&area] {
            QStringList rows;
            auto* popup = area.findChild<QListView*>(QStringLiteral("completionOverlay"));
            if (popup && popup->isVisible()) {
                auto* model = popup->model();
                for (int i = 0; i < model->rowCount(); ++i)
                    rows.append(model->index(i, 0).data(Qt::UserRole + 1).toString());
            }
            return rows;
        };
        QTest::keyClicks(editor, "@test");
        const QStringList expected{"test.member", "test.team", "test.global"};
        QTRY_COMPARE(suggestions(), expected);
        {
            auto* popup = area.findChild<QListView*>(QStringLiteral("completionOverlay"));
            QVERIFY(popup);
            const auto& colors = selectionColors();
            QCOMPARE(popup->palette().color(QPalette::Base), colors.menuBackground);
            QCOMPARE(popup->palette().color(QPalette::Text), colors.menuNormalText);
            QCOMPARE(popup->palette().color(QPalette::Highlight), colors.menu);
            QCOMPARE(popup->palette().color(QPalette::HighlightedText), colors.menuText);
            selectionColors().menu = Qt::transparent;
            selectionColors().menuText = colors.menuNormalText;
            const auto first = popup->model()->index(0, 0);
            const auto bounds = popup->visualRect(first);
            const auto selected = popup->viewport()->grab(bounds).toImage();
            QTest::keyClick(editor, Qt::Key_Down);
            QCOMPARE(popup->currentIndex().row(), 1);
            QVERIFY(editor->hasFocus());
            QVERIFY(popup->viewport()->grab(bounds).toImage() != selected);
        }
        QCOMPARE(server.mentionRequests.size(), 2);
        const QUrlQuery scoped(server.mentionRequests.first());
        QCOMPARE(scoped.queryItemValue("in_channel"), QStringLiteral("channel"));
        QCOMPARE(scoped.queryItemValue("in_team"), QStringLiteral("team"));
        const QUrlQuery global(server.mentionRequests.last());
        QVERIFY(!global.hasQueryItem("in_channel"));
        QVERIFY(!global.hasQueryItem("in_team"));

        editor->clear();
        QTest::keyClicks(editor, "@member");
        const QStringList exactFirst{"member", "member.extra"};
        QTRY_COMPARE(suggestions(), exactFirst);
        QCOMPARE(server.mentionRequests.size(), 3);

        editor->clear();
        QTest::keyClicks(editor, "@missing.name");
        QTRY_COMPARE(suggestions(), QStringList{QStringLiteral("missing.name")});
        QCOMPARE(server.mentionRequests.size(), 5);

        editor->clear();
        // The editor starts completion on key release. QTest::keyClicks
        // cannot synthesize Cyrillic text, so send Unicode events directly.
        QTest::keyClicks(editor, "@");
        for (const auto letter : QStringLiteral("тест")) {
            for (const auto type : {QEvent::KeyPress, QEvent::KeyRelease}) {
                QKeyEvent event(type, letter.toUpper().unicode(), Qt::NoModifier, QString(letter));
                QApplication::sendEvent(editor, &event);
            }
        }
        QCOMPARE(editor->toPlainText(), QStringLiteral("@тест"));
        QTRY_COMPARE(suggestions(), expected);
        QCOMPARE(server.mentionRequests.size(), 9);
        for (int i = 5; i < 9; ++i) {
            const QUrlQuery params(server.mentionRequests.at(i));
            QCOMPARE(params.hasQueryItem("in_channel"), i < 7);
            QCOMPARE(params.hasQueryItem("in_team"), i < 7);
        }
    }

    void publicChannelDirectoryOwnsRangeAndSearchWithoutWidgets()
    {
        Server server;
        server.publicDirectoryFixture = true;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        SingleAccountTestSession fixture(QStringLiteral("public-directory"));
        auto& backend = fixture.backend;
        backend.networkSession().setHost(serverBaseUrl(server));
        AccountTestSession::seedLoginUser(backend, QJsonObject{{"id", "user"}, {"username", "tester"}});
        auto* team = backend.getStorage().addTeam(
            QJsonObject{{"id", "team"}, {"name", "team"}, {"display_name", "Team"}});
        QVERIFY(team);
        PublicChannelDirectory directory(backend, *team);
        QSignalSpy completed(&directory, &PublicChannelDirectory::rangeFinished);
        QCOMPARE(directory.itemCount(), PublicChannelsPerPage);
        QVERIFY(!directory.channelAt(0));

        server.failPublicPage = true;
        directory.requestRange(0, 20);
        QTRY_COMPARE(completed.size(), 1);
        QVERIFY(directory.failed());
        QVERIFY(directory.hasMore());
        QCOMPARE(directory.itemCount(), PublicChannelsPerPage);
        QVERIFY(!directory.channelAt(0));

        server.failPublicPage = false;
        directory.requestRange(0, 20);
        directory.requestRange(15, 50);
        QTRY_COMPARE(completed.size(), 3);
        QCOMPARE(server.publicPageRequests.count(0), 2);
        QCOMPARE(directory.itemCount(), 2 * PublicChannelsPerPage);
        QVERIFY(!directory.failed());
        QVERIFY(directory.channelAt(0));
        QCOMPARE(directory.channelAt(0)->id, QStringLiteral("public-0"));
        QTRY_COMPARE(directory.channelAt(0)->member_count, 42);

        directory.requestRange(PublicChannelsPerPage, 2 * PublicChannelsPerPage - 1);
        QTRY_COMPARE(completed.size(), 4);
        QCOMPARE(directory.itemCount(), PublicChannelsPerPage + 3);
        QVERIFY(!directory.hasMore());
        QVERIFY(!directory.channelAt(PublicChannelsPerPage + 3));

        server.delayMs = 750;
        directory.setSearchText(QStringLiteral("stale"));
        QTRY_COMPARE(server.publicSearchTerms.size(), 1);
        server.delayMs = 0;
        directory.setSearchText(QStringLiteral("fresh"));
        QTRY_COMPARE(server.publicSearchResponses, 2);
        QTRY_VERIFY(directory.channelAt(0));
        QCOMPARE(directory.channelAt(0)->id, QStringLiteral("fresh"));
        QTRY_COMPARE(directory.channelAt(0)->member_count, 17);
        QPointer<BackendChannel> oldSearchRow(directory.channelAt(0));

        directory.setSearchText({});
        QVERIFY(oldSearchRow.isNull());
        QCOMPARE(directory.itemCount(), PublicChannelsPerPage + 3);
        QCOMPARE(directory.channelAt(0)->id, QStringLiteral("public-0"));
        directory.requestRange(0, 20);
        QCOMPARE(server.publicPageRequests.count(0), 2);

        emit backend.sessionEnding();
        QVERIFY(!directory.active());
        QVERIFY(!directory.channelAt(0));
    }

    void pinnedStarterRequestsFollowVisibleRows()
    {
        Server server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        SingleAccountTestSession fixture(QStringLiteral("pin-previews"));
        auto& backend = fixture.backend;
        backend.networkSession().setHost(serverBaseUrl(server));
        AccountTestSession::seedLoginUser(backend, QJsonObject{{"id", "user"}, {"username", "tester"}});
        auto* channel = backend.getStorage().addGroupChannel(
            QJsonObject{{"id", "channel"}, {"type", "G"}, {"display_name", "Group A"}});
        QVERIFY(channel);
        QJsonArray order;
        QJsonObject pins;
        for (int i = 1; i <= 100; ++i) {
            order.append(replyId(i, 1));
            pins.insert(replyId(i, 1), post(i, 1));
        }
        channel->addPinnedPosts(order, pins);
        {
            ChatArea area(&fixture.account, *channel, QString(), false);
            area.resize(800, 640);
            area.show();
            QTest::qWait(250);
            QVERIFY(!area.findChild<PostCollectionView*>());
            QVERIFY(server.postLookups.isEmpty());
        }

        // Two visible replies share a starter. Cache availability varies by
        // platform, so measure concurrent requests across all batches.
        fixture.account.posts().recordChannelOpened(channel->id);
        fixture.account.posts().cachePostObject(post(1));
        order.prepend(replyId(1, 2));
        pins.insert(replyId(1, 2), post(1, 2));
        channel->addPinnedPosts(order, pins);
        PostCollectionView preview(fixture.account, PostCollectionView::Mode::Pinned);
        preview.resize(760, 1100);
        preview.activatePinned(*channel);
        server.delayMs = 250;
        preview.show();
        auto* list = preview.vimList();
        QTRY_VERIFY(server.postLookups.size() >= 4);
        QCOMPARE(server.postLookups.count(rootId(1)), 1);
        // A cache hit can populate both excerpts before HTTP validation.
        for (int index : {0, 1}) {
            auto* top = static_cast<CollectionRow*>(list->itemWidget(index));
            QVERIFY(top && top->excerpt);
            QTRY_COMPARE(top->excerpt->accessibleName(), post(1).value("message").toString());
        }
        server.failPost = true;
        list->scrollToEnd();
        QTRY_VERIFY(server.postLookups.contains(rootId(100)));
        QVERIFY(!server.postLookups.contains(rootId(50)));
        auto* row = static_cast<CollectionRow*>(list->itemWidget(100));
        QVERIFY(row && row->excerpt);
        QTRY_COMPARE(row->excerpt->accessibleName(), QStringLiteral("Thread starter unavailable"));
        QTRY_COMPARE(server.pendingPostLookups, 0);
        QCOMPARE(server.postLookups.count(rootId(100)), 1);

        server.failPost = false;
        list->scrollToIndex(50, LongListWidget::Alignment::Top);
        QTRY_VERIFY(server.postLookups.contains(rootId(50)));
        auto* middle = static_cast<CollectionRow*>(list->itemWidget(50));
        QVERIFY(middle && middle->excerpt);
        QPointer<InlineThreadExcerpt> excerpt(middle->excerpt);
        backend.getStorage().eraseChannel(*channel);
        QTRY_COMPARE(server.pendingPostLookups, 0);
        QVERIFY(server.peakPostLookups <= 4);
        QVERIFY(excerpt);
        QCOMPARE(excerpt->accessibleName(), QStringLiteral("Thread starter unavailable"));
    }

    void sharedPostActionsUseAccountStateAndWireIdentity()
    {
        Server server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        SingleAccountTestSession fixture(QStringLiteral("post-actions"));
        auto& backend = fixture.backend;
        backend.networkSession().setHost(serverBaseUrl(server));
        auto& storage = backend.getStorage();
        AccountTestSession::seedLoginUser(backend, QJsonObject{{"id", "user"}, {"username", "tester"}});
        auto* channel = storage.addGroupChannel(QJsonObject{{"id", "channel"}, {"type", "G"}});
        QVERIFY(channel);
        auto* item = channel->addPost(post(1));
        QVERIFY(item);
        const QString emoji = QStringLiteral("custom-reaction");
        backend.reactToPost(*item, emoji, Backend::ReactionAction::EnsureAdded);
        QTRY_VERIFY(server.postActionRequests.contains(QStringLiteral("POST /api/v4/reactions")));
        item->addReaction(QStringLiteral("user"), emoji);
        backend.reactToPost(*item, emoji, Backend::ReactionAction::EnsureAdded);
        backend.reactToPost(*item, emoji, Backend::ReactionAction::Toggle);
        const QString removal = QStringLiteral("DELETE /api/v4/users/user/posts/")
            + item->id + QStringLiteral("/reactions/") + emoji;
        QTRY_VERIFY(server.postActionRequests.contains(removal));
        QCOMPARE(server.postActionRequests.count(QStringLiteral("POST /api/v4/reactions")), 1);

        backend.setPostSaved(item->id, true);
        QVERIFY(backend.isPostFlagged(item->id));
        backend.setPostSaved(item->id, true);
        backend.setPostSaved(item->id, false);
        QVERIFY(!backend.isPostFlagged(item->id));
        QTRY_VERIFY(server.postActionRequests.contains(QStringLiteral("POST /api/v4/users/user/preferences/delete")));
        QCOMPARE(server.postActionRequests.count(QStringLiteral("PUT /api/v4/users/user/preferences")), 1);

        server.rejectPin = true;
        backend.setPostPinned(item->id, channel->id, true);
        QTRY_VERIFY(server.postActionRequests.contains(QStringLiteral("POST /api/v4/posts/") + item->id + "/pin"));
        QTRY_VERIFY(!backend.pinChangePending(item->id));
        QVERIFY(!item->is_pinned);

        auto pinned = post(2);
        pinned.insert("is_pinned", true);
        const auto id = pinned.value("id").toString();
        channel->addPinnedPosts(QJsonArray{id}, QJsonObject{{id, pinned}});
        PostCollectionView preview(fixture.account, PostCollectionView::Mode::Pinned);
        preview.resize(480, 320);
        preview.show();
        preview.activatePinned(*channel);
        QTRY_VERIFY(preview.findChild<PostWidget*>());
        preview.findChild<PostWidget*>()->setHovered(true, true);
        auto* unpin = preview.findChild<QPushButton*>("postUnpinButton");
        QVERIFY(unpin && unpin->isEnabled());
        const auto request = QStringLiteral("POST /api/v4/posts/") + id + "/unpin";
        unpin->click();
        QVERIFY(!unpin->isEnabled());
        unpin->click();
        QTRY_VERIFY(preview.findChild<QMessageBox*>());
        preview.findChild<QMessageBox*>()->accept();
        QTRY_VERIFY(unpin->isEnabled());
        QCOMPARE(server.postActionRequests.count(request), 1);
        server.rejectPin = false;
        server.rejectPinRefresh = true;
        server.delayMs = 150;
        unpin->click();
        backend.setPostPinned(id, channel->id, false);
        preview.activatePinned(*channel);
        QTRY_VERIFY(preview.vimList()->itemWidget(0));
        auto* recreated = preview.vimList()->itemWidget(0)->findChild<PostWidget*>();
        QVERIFY(recreated);
        recreated->setHovered(true, true);
        QVERIFY(!unpin->isEnabled());
        bool disabled = false;
        QTimer::singleShot(0, recreated, [&] {
            for (auto* menu : recreated->findChildren<QMenu*>()) {
                for (auto* action : menu->actions())
                    if (action->property("contextEntry").toString() == "pin")
                        disabled = !action->isEnabled();
                menu->close();
            }
        });
        recreated->openHintMenu(recreated->mapToGlobal(recreated->rect().center()));
        QVERIFY(disabled);
        QTRY_COMPARE(server.postActionRequests.count(request), 2);
        QTRY_VERIFY(channel->pinnedPosts.empty());
        QVERIFY(!backend.pinChangePending(id));
        QCOMPARE(server.postActionRequests.count(request), 2);

        // Keep the hovered snapshot while replacing its session mid-request.
        channel->addPinnedPosts(QJsonArray{id}, QJsonObject{{id, pinned}});
        preview.activatePinned(*channel);
        QTRY_VERIFY(preview.vimList()->itemWidget(0));
        auto* retained = preview.vimList()->itemWidget(0)->findChild<PostWidget*>();
        QVERIFY(retained);
        retained->setHovered(true, true);
        QVERIFY(unpin->isEnabled());
        QVERIFY(!preview.findChild<QPushButton*>("deleteDraftButton"));
        backend.setPostPinned(id, channel->id, false);
        QVERIFY(backend.pinChangePending(id));
        QVERIFY(!unpin->isEnabled());
        AccountTestSession::retire(fixture.account);
        QVERIFY(!backend.pinChangePending(id));
        QVERIFY(!unpin->isEnabled());
        fixture.session.reset();
        fixture.session = AccountTestSession::create(fixture.account);
        fixture.session->networkSession().setHost(serverBaseUrl(server));
        QVERIFY(unpin->isEnabled());
        fixture.session->setPostPinned(id, channel->id, false);
        QVERIFY(!unpin->isEnabled());
        QTRY_VERIFY(unpin->isEnabled());
    }

    void pollSubmissionIsConfirmedByServiceWithoutComposer()
    {
        Server server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        SingleAccountTestSession fixture(QStringLiteral("poll-service"));
        auto& backend = fixture.backend;
        backend.networkSession().setHost(serverBaseUrl(server));
        auto& storage = backend.getStorage();
        AccountTestSession::seedLoginUser(backend, QJsonObject{{"id", "user"}, {"username", "tester"}});
        auto* channel = storage.addGroupChannel(QJsonObject{{"id", "channel"}, {"type", "G"}});
        QVERIFY(channel);
        auto data = PostCreateService::parsePollCommand(
            QStringLiteral(R"(/poll "Question --anonymous" "one" "two" --anonymous-creator --progress --votes=2)"),
            rootId(1), QStringLiteral("team"));
        QCOMPARE(data.question, QStringLiteral("Question --anonymous"));
        QVERIFY(!data.isAnonymous);
        QVERIFY(data.isAnonymousCreator);
        QVERIFY(data.showProgress);
        QCOMPARE(data.maxVotes, 2);
        QCOMPARE(data.options.size(), 2);
        int completions = 0;
        bool success = false;
        backend.postCreator().submitPoll(*channel, data, [&](bool ok) {
            ++completions;
            success = ok;
        });
        QTRY_COMPARE(server.pollCommands, 1);
        bool duplicateRejected = false;
        backend.postCreator().submitPoll(*channel, data, [&](bool ok) {
            duplicateRejected = !ok;
        });
        QVERIFY(duplicateRejected);
        QTest::qWait(50);
        QCOMPARE(completions, 0); // Command HTTP 200 is not acknowledgement.
        auto* generated = channel->addPost(post(1, 1));
        QVERIFY(generated);
        generated->poll = std::make_unique<BackendPoll>(QStringLiteral("poll-id"), QJsonObject{});
        generated->poll->title = data.question;
        generated->poll->options = {{QStringLiteral("one (0)"), {}, {}},
                                    {QStringLiteral("two (0)"), {}, {}}};
        generated->root_id = rootId(2);
        emit channel->onNewPost(*generated);
        QCOMPARE(completions, 0);
        generated->root_id = data.rootId;
        emit channel->onNewPost(*generated);
        QCOMPARE(completions, 1);
        QVERIFY(success);
        emit channel->onNewPost(*generated);
        QCOMPARE(completions, 1);
    }

    void attachmentBatchReusesStagedUploadWithoutComposer()
    {
        Server server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        SingleAccountTestSession fixture(QStringLiteral("upload-batch"));
        auto& backend = fixture.backend;
        backend.networkSession().setHost(serverBaseUrl(server));
        auto& storage = backend.getStorage();
        AccountTestSession::seedLoginUser(backend, QJsonObject{{"id", "user"}, {"username", "tester"}});
        auto* channel = storage.addGroupChannel(QJsonObject{{"id", "channel"}, {"type", "G"}});
        QVERIFY(channel);
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const QString path = directory.filePath("attachment.txt");
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write("attachment"), qint64(10));
        file.close();
        auto& uploads = backend.attachmentUploads();
        const QString id = uploads.stage(*channel, path);
        QVERIFY(!id.isEmpty());
        QObject receiver;
        int completions = 0;
        QString error;
        QList<PendingAttachment> result;
        uploads.resolveBatch(*channel, {{id, path, {}}}, receiver,
            [&](QList<PendingAttachment> ready, QString failure) {
                ++completions;
                result = std::move(ready);
                error = failure;
            });
        QTRY_COMPARE(completions, 1);
        QVERIFY2(error.isEmpty(), qPrintable(error));
        QCOMPARE(result.size(), 1);
        QCOMPARE(result.first().fileId, QStringLiteral("file-1"));
        QCOMPARE(server.attachmentUploads, 1);
        uploads.resolveBatch(*channel, {{id, path, {}}}, receiver,
            [&](QList<PendingAttachment> ready, QString failure) {
                ++completions;
                result = std::move(ready);
                error = failure;
            });
        QTRY_COMPARE(completions, 2);
        QVERIFY(error.isEmpty());
        QCOMPARE(result.first().fileId, QStringLiteral("file-1"));
        QCOMPARE(server.attachmentUploads, 1);

        const QString retryPath = directory.filePath("retry.txt");
        const QString retryId = uploads.stage(*channel, retryPath);
        QVERIFY(!retryId.isEmpty());
        QTRY_VERIFY(uploads.upload(retryId)->state == AttachmentUploadState::Failed);
        QFile retryFile(retryPath);
        QVERIFY(retryFile.open(QIODevice::WriteOnly));
        QCOMPARE(retryFile.write("retry"), qint64(5));
        retryFile.close();
        uploads.resolveBatch(*channel, {{retryId, retryPath, {}}}, receiver,
            [&](QList<PendingAttachment> ready, QString failure) {
                ++completions;
                result = std::move(ready);
                error = failure;
            });
        QTRY_COMPARE(completions, 3);
        QVERIFY(error.isEmpty());
        QCOMPARE(result.first().fileId, QStringLiteral("file-1"));
        QCOMPARE(server.attachmentUploads, 2);

        auto* retired = new QObject;
        uploads.resolveBatch(*channel, {{retryId, retryPath, {}}}, *retired,
            [&](QList<PendingAttachment>, QString) { ++completions; });
        delete retired;
        QTest::qWait(50);
        QCOMPARE(completions, 3);
    }

    void navigationServiceUsesOptionalPresentationBinding()
    {
        Backend backend;
        backend.networkSession().setHost(QStringLiteral("https://example.test/"));
        PostRepository repository(backend.getStorage());
        repository.setBackend(&backend);
        AppNavigationService service(backend.getStorage(), repository);
        service.setBackend(&backend);
        QSignalSpy external(&service, &AppNavigationService::externalUrlRequested);
        const QUrl url(QStringLiteral("https://external.example.test/page"));
        service.openUrl(url);
        QCOMPARE(external.size(), 1);
        QCOMPARE(external.takeFirst().at(0).toUrl(), url);

        auto owner = std::make_unique<QObject>();
        int activated = 0;
        QVERIFY(service.bindPresentation(*owner, [&](const QString&, const QString&, bool) {
            ++activated;
            return true;
        }));
        QVERIFY(!service.bindPresentation(*owner, {}));
        const auto generation = service.beginNavigation();
        owner.reset();
        QVERIFY(!service.isNavigationCurrent(generation));
        QCOMPARE(activated, 0);

        QObject replacement;
        QVERIFY(service.bindPresentation(replacement, {}));
        const auto second = service.beginNavigation();
        service.unbindPresentation(replacement);
        QVERIFY(!service.isNavigationCurrent(second));
    }

    void retainedNavigationResolvesCachedChannelsWithoutBackend()
    {
        AccountManager accountManager;
        Account& account = AccountTestSession::createAccount(accountManager, QStringLiteral("cached"));
        Account& other = AccountTestSession::createAccount(accountManager, QStringLiteral("other"));
        // A retained group channel belongs to an already identified account.
        // Storage needs the login user to normalize the group display name.
        QVERIFY(account.storage()->addUser(
            QJsonObject{{"id", "cached-user"}, {"username", "cached"}}, true));
        auto* channel = account.storage()->addGroupChannel(
            QJsonObject{{"id", "cached-channel"}, {"type", "G"}});
        QVERIFY(channel);
        auto& service = account.navigation();
        // Registry metadata is account-local even before either account has
        // an authenticated transport.
        QTemporaryDir emojiDir;
        QVERIFY(emojiDir.isValid());
        account.emojiRegistry().addCustomEmoji(QStringLiteral("cached_emoji"),
            emojiDir.filePath(QStringLiteral("emoji.png")));
        QVERIFY(account.emojiRegistry().resolveByName(QStringLiteral("cached_emoji")).has_value());
        QVERIFY(!other.emojiRegistry().resolveByName(QStringLiteral("cached_emoji")).has_value());
        QSignalSpy requested(&service, &AppNavigationService::channelRequested);
        service.openChannel(channel->id);
        QCOMPARE(requested.size(), 1);
        service.openThread(channel->id, QStringLiteral("root"));
        QCOMPARE(requested.size(), 2);
        service.openChannel(QStringLiteral("unknown"));
        QCOMPARE(requested.size(), 2);
        QSignalSpy unrelated(&other.navigation(), &AppNavigationService::channelRequested);
        other.navigation().openChannel(channel->id);
        QVERIFY(unrelated.isEmpty());
        Backend standalone;
        PostRepository repository(standalone.getStorage());
        repository.setBackend(&standalone);
        AppNavigationService local(standalone.getStorage(), repository);
        local.setBackend(&standalone);
        QObject owner;
        int activated = 0;
        QVERIFY(local.bindPresentation(owner, [&](const QString&, const QString&, bool) {
            ++activated;
            return true;
        }));
        const auto generation = local.beginNavigation();
        standalone.prepareForLogout();
        QVERIFY(!local.isNavigationCurrent(generation));
        QVERIFY(!local.bindPresentation(owner, {}));
        QCOMPARE(activated, 0);
    }

    void profileStatusResizesWithInterfaceFont()
    {
        auto* placement = MLOptions::instance()->optionObject<bool>(TOP_RIGHT_TOOLBAR, false);
        const auto restorePlacement = qScopeGuard([placement, saved = placement->value()] {
            placement->setValue(saved);
        });
        placement->setValue(true);
        Backend backend;
        auto* user = AccountTestSession::seedLoginUser(
            backend, QJsonObject{{"id", "user"}, {"username", "tester"}});
        QVERIFY(user);
        user->props.customStatus.emoji = QStringLiteral("coffee");
        user->props.customStatus.text = QStringLiteral("Break");

        auto* option = MLOptions::instance()->optionObject<QString>(INTERFACE_FONT, QString());
        const auto saved = option->value();
        const QFont original = QApplication::font();
        const auto restore = qScopeGuard([&] {
            QApplication::setFont(original);
            option->setValue(saved);
        });
        const auto preview = [&](int points) {
            QFont font = original;
            font.setPointSize(points);
            QApplication::setFont(font);
            option->setValue(font.toString());
        };
        preview(26);
        QSystemTrayIcon tray;
        MainWindow window(nullptr, tray);
        window.setProfileBackend(&backend);
        auto* header = window.findChild<QWidget*>(QStringLiteral("lefttop_frame"));
        QVERIFY(header);
        auto* status = header->findChild<QLabel*>(QStringLiteral("statusLabel"));
        QVERIFY(status);
        QVERIFY(!status->text().isEmpty());
        QVERIFY(!status->text().contains(QStringLiteral("Break")));
        QVERIFY(status->toolTip().contains(QStringLiteral("Break")));
        const auto large = status->size();
        preview(9);
        const auto small = status->size();
        auto* avatar = header->findChild<QWidget*>("usericon_label");
        QVERIFY(avatar);
        auto* preference = MLOptions::instance()->optionObject<int>(PROFILE_AVATAR_SIZE, 48);
        const auto restoreAvatar = qScopeGuard([preference, value = preference->value()] {
            preference->setValue(value);
        });
        preference->setValue(24);
        QCOMPARE(avatar->size(), QSize(24, 24));
        preference->setValue(48);
        QCOMPARE(avatar->size(), small);
        QCOMPARE(preference->value(), 48);
        window.resize(920, 540);
        window.show();
        QTRY_VERIFY(status->isVisible());
        auto* row = header->parentWidget();
        for (const auto* name : {"searchButton", "navigationBackButton", "navigationForwardButton",
                                 "toolButton", "statusLabel", "usericon_label"}) {
            auto* control = header->findChild<QWidget*>(QString::fromLatin1(name));
            QVERIFY(control && control->isVisible());
            QCOMPARE(control->height(), 28);
            const int top = control->mapTo(row, QPoint()).y();
            QVERIFY(qAbs(2 * top + control->height() - row->height()) <= 1);
        }
        const auto pixel = [header](QPoint point) {
            const auto image = header->grab().toImage();
            return image.pixelColor(point * image.devicePixelRatio());
        };
        for (const QColor& surface : {QColor("#edeff1"), QColor("#223344")}) {
            auto palette = header->palette();
            palette.setColor(QPalette::Base, surface);
            header->setPalette(palette);
            const QPoint between(status->geometry().right() + 1, status->geometry().center().y());
            QCOMPARE(pixel(between), surface);
            QVERIFY(pixel(status->geometry().topLeft()) != surface);
        }
        auto* tabs = window.findChild<QTabBar*>("navigationTabs");
        auto* filter = window.findChild<QLineEdit*>("sidebarChannelFilter");
        QVERIFY(tabs && tabs->isHidden() && filter);
        filter->setText(QStringLiteral("query"));
        for (int cycle = 0; cycle < 2; ++cycle) {
            placement->setValue(false);
            QTRY_VERIFY(row->isHidden());
            QVERIFY(header->isVisible());
            const int fontMinimum = QFontMetrics(header->font()).height() * 2 + 8;
            for (int size : {48, 36, 24, 48}) {
                preference->setValue(size);
                QTRY_COMPARE(header->height(), qMax(size + 20, fontMinimum));
                QCOMPARE(avatar->size(), QSize(size, size));
                QTRY_VERIFY(qAbs(2 * avatar->y() + size - header->height()) <= 1);
            }
            QVERIFY(status->text().contains(QStringLiteral("Break")));
            QVERIFY(avatar->x() < status->x());
            QCOMPARE(filter->text(), QStringLiteral("query"));
            placement->setValue(true);
            QTRY_VERIFY(row->isVisible());
            QVERIFY(tabs->isHidden());
            QVERIFY(!status->text().contains(QStringLiteral("Break")));
            QCOMPARE(avatar->size(), small);
            QCOMPARE(filter->text(), QStringLiteral("query"));
        }
        placement->setValue(false);
        preference->setValue(24);
        user->props.customStatus.text.clear();
        emit user->onCustomStatusChanged();
        QTRY_VERIFY(status->isVisible());
        QVERIFY(status->fontMetrics().height() <= header->height());
        preview(26);
        QVERIFY(header->height() >= header->fontMetrics().height() * 2 + 8);
        preview(9);
        placement->setValue(true);
        preference->setValue(48);
        user->props.customStatus = {};
        emit user->onCustomStatusChanged();
        QTRY_VERIFY(status->isHidden());
        QCoreApplication::processEvents();
        QVERIFY(pixel(avatar->geometry().center()) != header->palette().color(QPalette::Base));
        placement->setValue(false);
        QTRY_COMPARE(avatar->x(), header->layout()->contentsMargins().left());
        QVERIFY(status->isHidden());
        placement->setValue(true);
        user->props.customStatus.emoji = QStringLiteral("coffee");
        emit user->onCustomStatusChanged();
        QVERIFY(small.height() < large.height());
        preview(26);
        QCOMPARE(status->size(), large);
        preview(9);
        QCOMPARE(status->size(), small);
    }

    void profileHeaderCanChangeAccountsWithoutReplacingNavigation()
    {
        Backend first;
        Backend second;
        auto* firstUser = AccountTestSession::seedLoginUser(first, QJsonObject {{"id", "same-user"}, {"username", "first"}});
        auto* secondUser = AccountTestSession::seedLoginUser(second, QJsonObject {{"id", "same-user"}, {"username", "second"}});
        QVERIFY(firstUser);
        QVERIFY(secondUser);

        QSystemTrayIcon tray;
        MainWindow window(nullptr, tray);
        auto* avatar = window.findChild<QWidget*>("usericon_label");
        QVERIFY(avatar);
        window.setProfileBackend(&first);
        QCOMPARE(avatar->toolTip(), QStringLiteral("first"));
        window.setProfileBackend(&second);
        QCOMPARE(avatar->toolTip(), QStringLiteral("second"));
        emit firstUser->onAvatarChanged();
        QCOMPARE(avatar->toolTip(), QStringLiteral("second"));
        QVERIFY(!window.backendOrNull());
        window.setProfileBackend(nullptr);
        QVERIFY(avatar->toolTip().isEmpty());
        QVERIFY(!avatar->isEnabled());
    }

    void accountDataLoadsWithoutWindowAndIsNotReloadedOnAttachment()
    {
        Server server;
        server.startupChannels = true;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        SingleAccountTestSession fixture(QStringLiteral("fixture-account"));
        auto& [accountManager, account, backendSession, backend] = fixture;
        backend.networkSession().setHost(serverBaseUrl(server));
        AccountTestSession::seedLoginUser(backend, QJsonObject {{"id", "user"}, {"username", "tester"}});
        MLOptions::instance()->setValue(sessionKey(serverBaseUrl(server)), QByteArray());

        backend.startAccountData();
        backend.startAccountData();
        QTRY_VERIFY(backend.accountCatalogReady());
        QTRY_VERIFY(account.conversations().teamState("team")
            && account.conversations().teamState("team")->category("dm"));
        QCOMPARE(server.accountChannelLookups.size(), 1);
        QCOMPARE(server.sidebarCategoryRequests, 1);

        auto* group = backend.getStorage().addGroupChannel(
            QJsonObject {{"id", "new-dm"}, {"type", "G"}, {"display_name", "New DM"}});
        QVERIFY(group);
        emit backend.getStorage().groupChannels.onNewChannel(*group);
        QVERIFY(account.conversations().teamState("team")->category("dm")
                    ->channelIds.contains("new-dm"));

        auto* compact = MLOptions::instance()->optionObject<bool>(SIDEBAR_COMPACT, true);
        const auto savedCompact = compact->value();
        const auto restoreCompact = qScopeGuard([&] { compact->setValue(savedCompact); });
        compact->setValue(false);
        QSystemTrayIcon tray;
        MainWindow window(nullptr, tray);
        QVERIFY(attachSnapshotFixture(window, account));
        auto* tree = window.findChild<ChannelTree*>("channelList");
        QVERIFY(tree);
        QCOMPARE(tree->indentation(), 0);
        compact->setValue(true);
        QCOMPARE(tree->indentation(), 0);
        compact->setValue(false);
        QCOMPARE(tree->indentation(), 0);
        account.navigation().openChannel("channel");
        QTRY_VERIFY(tree->getCurrentPage());
        QCOMPARE(server.accountChannelLookups.size(), 1);
        QCOMPARE(server.sidebarCategoryRequests, 1);
    }

    void backendlessWindowAttachesSessionWithoutRecreatingItsSurface()
    {
        Server server;
        server.startupChannels = true;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        SingleAccountTestSession fixture(QStringLiteral("fixture-account"));
        auto& [accountManager, account, backendSession, backend] = fixture;
        backend.networkSession().setHost(serverBaseUrl(server));
        AccountTestSession::seedLoginUser(backend, QJsonObject {{"id", "user"}, {"username", "tester"}});
        MLOptions::instance()->setValue(sessionKey(serverBaseUrl(server)), QByteArray());

        QSystemTrayIcon tray;
        ViewNavigationSession view(QStringLiteral("fixture-view"));
        view.setAllowedAccounts({account.id()});
        MainWindow window(nullptr, tray);
        window.setVisibleAccounts({account.id()}, {}, QStringLiteral("recent"));
        window.bindViewNavigation(&view);
        window.resize(1100, 700);
        window.show();
        QVERIFY(!window.backendOrNull());
        auto* tree = window.findChild<ChannelTree*>("channelList");
        auto* stack = window.findChild<QStackedWidget*>("chatAreaStackedWidget");
        QVERIFY(tree);
        QVERIFY(stack);
        auto& navigation = NavigationUiController::instance(window);
        const auto splitters = window.findChildren<QSplitter*>();
        auto* tabs = window.findChild<QTabBar*>("navigationTabs");
        QVERIFY(tabs);
        backend.startAccountData();
        QVERIFY(AccountTestSession::present(window, account));
        QVERIFY(AccountTestSession::present(window, account));
        window.selectPresentationBackend(&backend);
        QCOMPARE(window.backendOrNull(), &backend);
        QCOMPARE(window.findChild<ChannelTree*>("channelList"), tree);
        QCOMPARE(window.findChild<QStackedWidget*>("chatAreaStackedWidget"), stack);
        QCOMPARE(window.findChild<QTabBar*>("navigationTabs"), tabs);
        QCOMPARE(window.findChildren<QSplitter*>(), splitters);
        QCOMPARE(&NavigationUiController::instance(window), &navigation);
        QTRY_VERIFY(backend.getStorage().getChannelById("channel"));
        QTRY_VERIFY(account.conversations().teamState("team")
                    && account.conversations().teamState("team")->category("dm"));
        account.navigation().openChannel("channel");
        QTRY_VERIFY(tree->getCurrentPage());
        QCOMPARE(tree->getCurrentPage()->session(), &backend);

        auto* area = tree->getCurrentPage();
        auto* header = area->findChild<QWidget*>("headerPanel");
        auto* footer = area->findChild<QWidget*>("composerPanel");
        auto* list = area->findChild<ChatLogWidget*>("listWidget");
        auto* bar = window.findChild<QWidget*>("sidebarDestinationBar");
        auto* team = window.findChild<QWidget*>("teamToolbar");
        QVERIFY(header && footer && list && bar && team);
        QTRY_VERIFY(footer->isVisible());
        const auto colorPanel = [](QWidget* panel, QColor color) {
            auto palette = panel->palette();
            palette.setColor(QPalette::Window, color);
            panel->setPalette(palette);
        };
        colorPanel(header, QColor("#235678"));
        colorPanel(footer, QColor("#614522"));
        colorPanel(bar, QColor("#554433"));
        colorPanel(team, QColor("#123456"));
        auto surface = tree->viewport()->palette();
        surface.setColor(QPalette::Base, QColor("#325476"));
        tree->viewport()->setPalette(surface);
        auto* rounded = MLOptions::instance()->optionObject<bool>(APPEARANCE_ROUNDED_CORNERS, false);
        const auto original = rounded->value();
        const auto restoreCorners = qScopeGuard([&] { rounded->setValue(original); });
        rounded->setValue(true);
        QTRY_COMPARE(window.centralWidget()->layout()->contentsMargins(), QMargins(5, 0, 5, 5));
        QTRY_COMPARE(tabs->parentWidget()->layout()->contentsMargins().left(), 5);
        const auto pixel = [](QWidget* panel, QPoint point) {
            return panel->grab(QRect(point, QSize(1, 1))).toImage().pixelColor(0, 0);
        };
        const auto background = window.palette().color(QPalette::Window);
        QCOMPARE(pixel(area, area->rect().topLeft()), QColor("#123456"));
        QCOMPARE(pixel(area, area->rect().topRight()), background);
        QCOMPARE(pixel(list, list->rect().topLeft()), QColor("#325476"));
        QCOMPARE(pixel(list, list->rect().topRight()), QColor("#235678"));
        QCOMPARE(pixel(list, list->rect().bottomLeft()), QColor("#325476"));
        QCOMPARE(pixel(list, list->rect().bottomRight()), QColor("#614522"));
        QCOMPARE(pixel(footer, footer->rect().bottomLeft()), QColor("#554433"));
        QCOMPARE(pixel(footer, footer->rect().bottomRight()), background);
        QCOMPARE(pixel(bar, bar->rect().bottomLeft()), background);
        const auto overlays = [list] {
            QList<QWidget*> result;
            for (auto* child : list->findChildren<QWidget*>(QString(), Qt::FindDirectChildrenOnly))
                if (child->testAttribute(Qt::WA_TransparentForMouseEvents) && !child->mask().isEmpty())
                    result.append(child);
            return result;
        };
        const auto initialOverlays = overlays();
        QCOMPARE(initialOverlays.size(), 1);
        auto* offset = MLOptions::instance()->optionObject<int>(APPEARANCE_WINDOW_OFFSET, WINDOW_OFFSET_DEFAULT);
        const auto restoreOffset = qScopeGuard([offset, saved = offset->value()] { offset->setValue(saved); });
        for (const int gap : {0, 8, 16}) {
            offset->setValue(gap);
            QTRY_COMPARE(window.centralWidget()->layout()->contentsMargins(), QMargins(gap, 0, gap, gap));
            QCOMPARE(tabs->parentWidget()->layout()->contentsMargins().left(), 5);
            QCOMPARE(pixel(area, area->rect().topRight()), background);
            QTRY_COMPARE(header->geometry().right(), area->rect().right());
            QCOMPARE(list->geometry().right(), area->rect().right());
            QCOMPARE(footer->geometry().right(), area->rect().right());
        }
        auto* compact = MLOptions::instance()->optionObject<bool>(TOP_RIGHT_TOOLBAR, false);
        auto* radius = MLOptions::instance()->optionObject<int>(APPEARANCE_CORNER_RADIUS, 5);
        SeparatorStyle style;
        const auto restoreStrip = qScopeGuard([&, previous = tabs->style(), oldLayout = compact->value(),
                                               oldRadius = radius->value()] {
            tabs->setStyle(previous);
            compact->setValue(oldLayout);
            radius->setValue(oldRadius);
        });
        compact->setValue(true);
        tabs->setStyle(&style);
        radius->setValue(10);
        auto* row = tabs->parentWidget();
        QTRY_VERIFY(row->isVisible());
        QTRY_COMPARE(row->layout()->contentsMargins(), QMargins(10, 0, 10, 0));
        checkHeaderArc(row->parentWidget(), area, false);
        checkHeaderArc(row->parentWidget(), area, true);
        for (const int size : {1, 5, 16}) {
            radius->setValue(size);
            QTRY_COMPARE(row->layout()->contentsMargins(), QMargins(size, 0, size, 0));
            QCOMPARE(overlays(), initialOverlays);
            const auto origin = area->mapTo(row->parentWidget(), QPoint());
            const auto seam = row->parentWidget()->grab(QRect(origin - QPoint(0, 1), QSize(size, 1))).toImage();
            const auto end = seam.pixelColor(seam.width() - 1, 0);
            QVERIFY(qMin(end.red(), end.blue()) - end.green() > 90);
            if (size > 1) QVERIFY(seam.pixelColor(0, 0).green() > end.green());
            if (size == 16) QCOMPARE(seam.pixelColor(seam.width() / 2, 0), background);
        }
        rounded->setValue(false);
        QTRY_COMPARE(window.centralWidget()->layout()->contentsMargins(), QMargins());
        QCOMPARE(tabs->parentWidget()->layout()->contentsMargins().left(), 0);
        QVERIFY(overlays().isEmpty());
        QTRY_COMPARE(list->geometry().right(), area->rect().right() - 2);
        QCOMPARE(footer->geometry().right(), list->geometry().right());
    }

    void serverUnreadReplyCannotRedirectRootOnlyConversation()
    {
        // The test server returns a synthetic reply as the unread cursor.
        // Root-only navigation must refuse it; the legacy all-posts response
        // remains unchanged.
        Server server;
        server.unreadReplyFixture = true;
        QVERIFY(server.listen(QHostAddress::LocalHost));

        Backend backend;
        backend.networkSession().setHost(serverBaseUrl(server));
        AccountTestSession::seedLoginUser(backend, QJsonObject {{"id", "user"}, {"username", "tester"}});
        auto* channel = backend.getStorage().addGroupChannel(
            QJsonObject {{"id", "channel"}, {"type", "G"}});
        QVERIFY(channel);

        QString target = QStringLiteral("unresolved");
        QJsonObject fetchedPost;
        const auto capture = [&](const QString& id, const QJsonObject& post) {
            target = id;
            fetchedPost = post;
        };
        backend.retrieveChannelUnreadPost(*channel, capture, true);
        QTRY_VERIFY(target != QStringLiteral("unresolved"));
        QVERIFY(target.isEmpty());
        QVERIFY(fetchedPost.isEmpty());
        QCOMPARE(QUrlQuery(server.unreadPostRequests.last()).queryItemValue("collapsedThreads"),
                 QStringLiteral("true"));

        backend.retrieveChannelUnreadPost(*channel, capture);
        QTRY_COMPARE(target, QStringLiteral("reply-1"));
        QCOMPARE(fetchedPost.value("id").toString(), target);
        QCOMPARE(fetchedPost.value("root_id").toString(), QStringLiteral("thread-1"));
        QVERIFY(!QUrlQuery(server.unreadPostRequests.last()).hasQueryItem("collapsedThreads"));

        // The response must not dereference a retired channel or announce an
        // unread target for a new object reusing the same remote identity.
        int startupCount = 0;
        connect(&backend, &Backend::onUnreadPostsAtStartup, &backend,
            [&startupCount](const BackendChannel&) { ++startupCount; });
        backend.retrieveChannelUnreadPost(*channel, capture);
        backend.getStorage().eraseChannel(*channel);
        QTRY_VERIFY(target.isEmpty());
        QVERIFY(fetchedPost.isEmpty());
        QCOMPARE(startupCount, 0);
    }

    void leavingMaterializedChannelDoesNotEmitTeardownRangeChanges()
    {
        Server server;
        server.channelRootCount = 3;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        SingleAccountTestSession fixture(QStringLiteral("channel-leave-teardown"));
        auto& account = fixture.account;
        auto& backend = fixture.backend;
        backend.networkSession().setHost(serverBaseUrl(server));
        auto& storage = backend.getStorage();
        QVERIFY(AccountTestSession::seedLoginUser(backend, {{"id", "user"}, {"username", "tester"}}));
        auto* team = storage.addTeam({{"id", "team"}, {"name", "team"}});
        QVERIFY(team);
        auto* channel = storage.addTeamChannel(*team, {
            {"id", "channel"}, {"team_id", team->id}, {"type", "O"},
            {"name", "general"}, {"display_name", "General"},
            {"total_msg_count", 3}, {"total_msg_count_root", 3},
            {"last_post_at", channelPost(3).value("create_at")},
            {"last_root_post_at", channelPost(3).value("create_at")}});
        QVERIFY(channel);
        QStackedWidget stack;
        stack.resize(900, 700);
        stack.show();
        auto& host = ChannelPageHost::instance(stack);
        QPointer<ChatArea> page(host.activate(account, *channel, team->id));
        QVERIFY(page);
        page->goToNewest();
        auto* log = page->findChild<ChatLogWidget*>(QStringLiteral("listWidget"));
        QVERIFY(log);
        QTRY_VERIFY(log->materializedCount() > 0);
        QTRY_VERIFY(log->visibleRange().isValid());
        QSignalSpy visibleChanges(log, &LongListWidget::visibleRangeChanged);
        QSignalSpy materializedChanges(log, &LongListWidget::materializedRangeChanged);
        // The real membership-removal path destroys the page synchronously,
        // before Storage removes the channel.
        emit channel->onLeave();
        QVERIFY(page.isNull());
        QVERIFY(!host.pageFor(*channel));
        QCOMPARE(visibleChanges.count(), 0);
        QCOMPARE(materializedChanges.count(), 0);
        storage.eraseChannel(*channel);
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    }

    void unreadChannelActivationUsesServerCursorBeforeSparseCachedTail_data()
    {
        QTest::addColumn<bool>("openThread");
        QTest::newRow("default-open-thread") << true;
        QTest::newRow("channel-only") << false;
    }

    void unreadChannelActivationUsesServerCursorBeforeSparseCachedTail()
    {
        QFETCH(bool, openThread);
        auto* option = MLOptions::instance()->optionObject<bool>(
            OPEN_UNREAD_CONVERSATION_THREAD, OPEN_UNREAD_CONVERSATION_THREAD_DEFAULT);
        const auto previous = option->value();
        const auto restore = qScopeGuard([&] { option->setValue(previous); });
        option->setValue(openThread);
        Server server;
        server.crtMentionFixture = true;
        server.channelRootCount = 48;
        server.unreadRootTarget = channelPostId(6);
        QVERIFY(server.listen(QHostAddress::LocalHost));
        SingleAccountTestSession fixture(QStringLiteral("unread-channel-cursor"));
        auto& account = fixture.account;
        auto& backend = fixture.backend;
        seedUnreadChannel(server, fixture, true);
        if (QTest::currentTestFailed()) return;
        auto& storage = backend.getStorage();
        auto* channel = storage.getChannelById("channel");
        QVERIFY(channel);
        auto& sidebar = account.conversations();
        QCOMPARE(firstCachedUnreadRootPostId(*channel, sidebar.channelLastViewedTime(channel->id)),
                 channelPostId(48));

        ChannelQuickList list;
        list.setUnreadFilters({false, true, false});
        list.setAccounts({{account.id(), &account}});
        QCOMPARE(list.topLevelItemCount(), 1);
        list.setCurrentItem(list.topLevelItem(0));
        QSignalSpy navigation(&account.navigation(), &AppNavigationService::channelRequested);
        QTest::keyClick(&list, Qt::Key_Return);
        QTRY_VERIFY(!server.unreadPostRequests.isEmpty());
        QCOMPARE(QUrlQuery(server.unreadPostRequests.first()).queryItemValue("collapsedThreads"),
                 QStringLiteral("true"));
        QTRY_COMPARE(navigation.count(), 1);
        QCOMPARE(navigation.first().at(0).toString(), channel->id);
        QCOMPARE(navigation.first().at(1).toString(), server.unreadRootTarget);
        QCOMPARE(navigation.first().at(2).toString(),
                 openThread ? server.unreadRootTarget : QString());
        QVERIFY(!account.following().findEntry(channel->id, server.unreadRootTarget));

        // The server's first unread stays at 6 when roots are read in
        // threads. Keep 7 reachable even if 8 has also been read.
        const auto readRoot = [&](int i) {
            BackendPost root(server.channelFixturePost(i), storage);
            sidebar.observeThreadRoot(*channel, root);
        };
        readRoot(6);
        readRoot(8);
        FollowingModel::Entry entry;
        entry.channelId = channel->id;
        for (const int expected : {7, 7, 9}) {
            if (expected == 9)
                readRoot(7);
            navigation.clear();
            openFollowingConversation(account, &backend, entry, false, {}, [] { return true; });
            QTRY_COMPARE(navigation.count(), 1);
            QCOMPARE(navigation.first().at(1).toString(), channelPostId(expected));
            QVERIFY(navigation.first().at(2).toString().isEmpty());
            QVERIFY(server.channelContextRequests.contains(channelPostId(expected)));
            QCOMPARE(QUrlQuery(server.unreadPostRequests.last()).queryItemValue("limit_after").toInt(),
                     expected == 9 ? 4 : 3);
        }
        QCOMPARE(sidebar.channelLastViewedTime(channel->id), uint64_t(1000));
        // The response must honor an explicit rewind made during the GET.
        navigation.clear();
        openFollowingConversation(account, &backend, entry, false, {}, [] { return true; });
        sidebar.applyServerPostUnread(channel->id, QJsonObject{{"msg_count", 5},
            {"msg_count_root", 5}, {"last_viewed_at", 1000}});
        QTRY_COMPARE(navigation.count(), 1);
        QCOMPARE(navigation.first().at(1).toString(), server.unreadRootTarget);
        QCOMPARE(navigation.first().at(2).toString(),
                 openThread ? server.unreadRootTarget : QString());

        // A permalink follows the same preference as the unread cursor.
        navigation.clear();
        account.navigation().openPost(server.unreadRootTarget);
        QTRY_COMPARE(navigation.count(), 1);
        QCOMPARE(navigation.first().at(1).toString(), server.unreadRootTarget);
        QCOMPARE(navigation.first().at(2).toString(),
                 openThread ? server.unreadRootTarget : QString());

        // Explicit thread actions remain available with auto-opening off.
        option->setValue(false);
        navigation.clear();
        account.navigation().openThread(channel->id, server.unreadRootTarget);
        QTRY_COMPARE(navigation.count(), 1);
        QCOMPARE(navigation.first().at(2).toString(), server.unreadRootTarget);

        // A legacy unread cursor may point at a reply rather than a root.
        // Such a reply still has to be presented inside its own thread.
        QVERIFY(channel->addPost(post(97)));
        QVERIFY(channel->addPost(post(97, 1)));
        navigation.clear();
        account.navigation().openUnreadConversationPost(replyId(97, 1));
        QTRY_COMPARE(navigation.count(), 1);
        QCOMPARE(navigation.first().at(1).toString(), replyId(97, 1));
        QCOMPARE(navigation.first().at(2).toString(), rootId(97));
    }

    void activityOpensUnreadChannelAtTarget_data()
    {
        unreadChannelActivationUsesServerCursorBeforeSparseCachedTail_data();
    }

    void activityOpensUnreadChannelAtTarget()
    {
        QFETCH(bool, openThread);
        auto* option = MLOptions::instance()->optionObject<bool>(
            OPEN_UNREAD_CONVERSATION_THREAD, OPEN_UNREAD_CONVERSATION_THREAD_DEFAULT);
        const auto previous = option->value();
        const auto restore = qScopeGuard([&] { option->setValue(previous); });
        option->setValue(openThread);
        Server server;
        server.crtMentionFixture = true;
        server.channelRootCount = 23;
        // Deliberately disagree with the count-derived boundary (post 6).
        server.unreadRootTarget = channelPostId(5);
        QVERIFY(server.listen(QHostAddress::LocalHost));
        SingleAccountTestSession fixture(QStringLiteral("activity-channel-position"));
        seedUnreadChannel(server, fixture, false);
        if (QTest::currentTestFailed()) return;
        auto& account = fixture.account;
        auto* channel = account.storage()->getChannelById("channel");
        QVERIFY(channel);
        auto& sidebar = account.conversations();
        QCOMPARE(sidebar.channelUnreadSpan(*channel, true), quint64(18));

        QSystemTrayIcon tray;
        MainWindow window(nullptr, tray);
        window.setVisibleAccounts({account.id()}, {}, QStringLiteral("recent"));
        QVERIFY(AccountTestSession::present(window, account));
        window.selectPresentationBackend(&fixture.backend);
        // The target (5) includes a divider and replies. Leave room below
        // its center for the bottom of the first counted root (6).
        window.resize(1100, 700);
        window.show();
        window.activateWindow();
        QTRY_VERIFY(window.isActiveWindow());
        auto* tabs = window.findChild<QTabWidget*>("sidebarTabs");
        auto* activity = window.findChild<QWidget*>("unreadSidebarPage");
        auto* list = window.findChild<ChannelQuickList*>("unreadSidebarList");
        auto* tree = window.findChild<ChannelTree*>("channelList");
        QVERIFY(tabs && activity && list && tree);
        auto* bar = window.findChild<QWidget*>("sidebarDestinationBar");
        QVERIFY(bar && bar->isVisible());
        const int barHeight = bar->height();
        tabs->setCurrentWidget(activity);
        list->setUnreadFilters({false, true, false});
        QTRY_VERIFY(list->isVisible() && list->topLevelItemCount() == 1);
        QVERIFY(bar->isVisible());
        QCOMPARE(bar->height(), barHeight);
        QCOMPARE(bar->minimumHeight(), barHeight);
        QCOMPARE(bar->maximumHeight(), barHeight);

        // Observe activation itself, before the next event-loop turn can
        // conceal a transient newest position by jumping to the target.
        bool sawTail = false;
        QPointer<ChatLogWidget> log;
        QObject observation;
        connect(tree, &ChannelTree::channelActivated, &observation, [&] {
            auto* area = tree->getCurrentPage();
            if (!area || &area->getChannel() != channel) return;
            log = area->findChild<ChatLogWidget*>("listWidget");
            if (!log) return;
            if (log->verticalScrollBar()->maximum() > 0 && log->isAtEnd())
                sawTail = true;
            connect(log.data(), &LongListWidget::itemVisibilityChanged, &observation,
                [&](int row, LongListWidget::ItemVisibilities visibility,
                    LongListWidget::VisibilityChangeReason) {
                    if (row == server.channelRootCount - 1
                        && visibility.testFlag(LongListWidget::ItemVisibility::Bottom))
                        sawTail = true;
                });
        });
        list->setFocus();
        list->moveHighlight();
        QVERIFY(list->highlightedIndex().isValid());
        QTest::keyClick(list, Qt::Key_Return);
        QTRY_VERIFY(log);
        QCOMPARE(list->currentItem(), list->topLevelItem(0));
        QVERIFY(list->selectionModel()->isSelected(list->currentIndex()));
        auto& navigation = NavigationUiController::instance(window);
        if (openThread)
            QTRY_VERIFY(navigation.findThread(channel->id, server.unreadRootTarget));
        QTRY_VERIFY(log->findPost(server.unreadRootTarget)
            && log->itemVisibility(log->source()->indexOfPost(server.unreadRootTarget))
                .testFlag(LongListWidget::ItemVisibility::Body));
        // The unread divider must not suppress the explicit Activity cue.
        const auto targetFlashing = [&] {
            auto* row = log->findPost(server.unreadRootTarget);
            auto* animation = row ? row->findChild<QVariantAnimation*>(
                QString(), Qt::FindDirectChildrenOnly) : nullptr;
            return animation && animation->state() == QAbstractAnimation::Running;
        };
        QTRY_VERIFY(targetFlashing());
        const auto targetHasDivider = [&] {
            auto* row = log->findPost(server.unreadRootTarget);
            auto* divider = row ? row->findChild<QWidget*>(QStringLiteral("postUnreadBoundary")) : nullptr;
            return divider && !divider->isHidden();
        };
        QTRY_VERIFY(targetHasDivider());
        QTRY_VERIFY(log->itemVisibility(log->source()->indexOfPost(channelPostId(6)))
                        .testFlag(LongListWidget::ItemVisibility::Bottom));
        // Wait for real viewport read progress, leaving unseen roots unread.
        const auto unreadBadge = [log] {
            return log->property("mattermostOverlayBottomBadgeText").toString().toInt();
        };
        QTRY_VERIFY2(!log->hasPendingRequests() && unreadBadge() > 0 && unreadBadge() < 18,
                     qPrintable(QStringLiteral("badge=%1 pending=%2 height=%3 active=%4")
                         .arg(unreadBadge()).arg(log->hasPendingRequests())
                         .arg(log->height()).arg(window.isActiveWindow())));
        QCOMPARE(navigation.findThread(channel->id, server.unreadRootTarget) != nullptr, openThread);
        QVERIFY(!sawTail);
        QVERIFY(!log->isAtEnd());
        QVERIFY(sidebar.isChannelUnread(*channel));
        QCOMPARE(server.channelViewRequests, 0);
        QCOMPARE(server.channelTailRequests, 0);
        QCOMPARE(server.unreadPostRequests.size(), 1);
        QCOMPARE(server.postLookups.count(server.unreadRootTarget), 0);
        QCOMPARE(server.channelContextRequests.count(server.unreadRootTarget), 2);

        // An already mapped, resident root can be presented synchronously.
        // A second context request would wait on the HTTP fixture again.
        QSignalSpy repeated(&account.navigation(), &AppNavigationService::channelRequested);
        account.navigation().openUnreadConversationPost(server.unreadRootTarget);
        QCOMPARE(repeated.count(), 1);
        QCOMPARE(repeated.first().at(1).toString(), server.unreadRootTarget);
        QVERIFY(!sawTail);

        // A deliberate jump to the live edge still acknowledges the channel.
        log->scrollToEnd();
        QTRY_VERIFY(log->itemVisibility(server.channelRootCount - 1)
                        .testFlag(LongListWidget::ItemVisibility::Bottom));
        QTRY_VERIFY(sawTail);
        QTRY_VERIFY(!sidebar.isChannelUnread(*channel));
        QTRY_COMPARE(server.channelViewRequests, 1);
        QCOMPARE(server.channelContextRequests.count(server.unreadRootTarget), 2);
        QCOMPARE(server.channelTailRequests, 0);
        QCOMPARE(server.postLookups.count(server.unreadRootTarget), 0);
    }

    void repositoryShutdownReleasesCallbackOwnedLeases()
    {
        Server server;
        server.delayMs = 50;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        Backend backend;
        backend.networkSession().setHost(serverBaseUrl(server));
        auto& storage = backend.getStorage();
        AccountTestSession::seedLoginUser(backend, QJsonObject {{"id", "user"}, {"username", "tester"}});
        auto* channel = storage.addGroupChannel(QJsonObject {{"id", "channel"}, {"type", "G"}});
        auto* root = channel->addPost(post(300));
        auto repositoryOwner = std::make_unique<PostRepository>(storage);
        auto& repository = *repositoryOwner;
        repository.setBackend(&backend);
        auto lease = std::make_shared<PostResidencyLease>(repository.leasePost(*root));
        std::weak_ptr<PostResidencyLease> callbackLease(lease);
        int delivered = 0;
        repository.loadThreadTail(*channel, root->id, 10,
            [lease, &delivered](const PostRepository::Page&) { ++delivered; });
        lease.reset();
        QVERIFY(!callbackLease.expired());
        QVERIFY(repository.isPostLeased(channel->id, root->id));
        repositoryOwner.reset();
        QVERIFY(callbackLease.expired());
        QCOMPARE(delivered, 0);
        QCOMPARE(channel->postIdToPost.value(root->id), root);
    }

    void verifiedReplayUsesExistingAccountCatalog()
    {
        Server server;
        server.startupChannels = true;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        SingleAccountTestSession fixture(QStringLiteral("fixture-account"));
        auto& [accountManager, account, backendSession, backend] = fixture;
        backend.networkSession().setHost(serverBaseUrl(server));
        AccountTestSession::seedLoginUser(backend, QJsonObject {{"id", "user"}, {"username", "tester"}});
        QSystemTrayIcon tray;
        MainWindow window(nullptr, tray);
        QVERIFY(attachSnapshotFixture(window, account));
        window.show();
        QTRY_VERIFY(backend.getStorage().getChannelById(QStringLiteral("channel")));
        QTRY_COMPARE(server.accountChannelLookups.size(), 1);

        BackendChannel* cached = backend.getStorage().getChannelById(
            QStringLiteral("channel"));
        // A verified WebSocket replay may refresh read cursors, preferences,
        // and categories, but it must not re-download the channel catalog.
        emit backend.onRealtimeRecovered();
        QTest::qWait(150);
        QCOMPARE(server.accountChannelLookups.size(), 1);
        QCOMPARE(backend.getStorage().getChannelById(QStringLiteral("channel")),
                 cached);
    }

    void lateAccountCatalogResponseDoesNotTouchReplacementTeam()
    {
        Server server;
        server.startupChannels = true;
        server.delayMs = 150;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        Backend backend;
        backend.networkSession().setHost(serverBaseUrl(server));
        auto& storage = backend.getStorage();
        AccountTestSession::seedLoginUser(backend, QJsonObject {{"id", "user"}, {"username", "tester"}});
        QVERIFY(storage.addTeam(QJsonObject {{"id", "team"}, {"name", "old"}}));
        backend.retrieveOwnChannelMemberships();
        QTRY_COMPARE(server.accountChannelLookups.size(), 1);

        // Replace the team's QObject while the original account-wide HTTP
        // response is in flight. The old response must be rejected before it
        // can update Storage, even when the remote team ID is identical.
        storage.eraseTeam(QStringLiteral("team"));
        auto* replacement = storage.addTeam(
            QJsonObject {{"id", "team"}, {"name", "replacement"}});
        auto* retained = storage.addTeamChannel(
            *replacement, QJsonObject {{"id", "retained"}, {"type", "O"}});
        QSignalSpy populated(&backend, &Backend::onAllTeamChannelsPopulated);
        QTRY_COMPARE(server.accountChannelResponses, 1);
        QTest::qWait(40); // Drain the first response, not the replacement fetch.
        QCOMPARE(populated.count(), 0);
        QCOMPARE(replacement->channels.size(), size_t(1));
        QCOMPARE(replacement->channels.front().get(), retained);
        QCOMPARE(storage.getChannelById("retained"), retained);
        QVERIFY(storage.getChannelById("channel") == nullptr);
        // Backend may now retry with the replacement team snapshot.
    }

    void droppingFilesOnComposerAddsAttachmentsInsteadOfText()
    {
        Server server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        SingleAccountTestSession fixture(QStringLiteral("fixture-account"));
        auto& [accountManager, account, backendSession, backend] = fixture;
        backend.networkSession().setHost(serverBaseUrl(server));
        auto& storage = backend.getStorage();
        AccountTestSession::seedLoginUser(backend, QJsonObject{{"id", "user"}, {"username", "tester"}});
        auto* team = storage.addTeam(QJsonObject{{"id", "team"}, {"name", "team"}});
        QVERIFY(team);
        auto* channel = storage.addTeamChannel(*team, QJsonObject{
            {"id", "channel"}, {"team_id", "team"}, {"type", "O"}, {"name", "test"}});
        QVERIFY(channel);

        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const QString firstPath = directory.filePath(QStringLiteral("first file.txt"));
        const QString secondPath = directory.filePath(QStringLiteral("second.txt"));
        for (const auto& path : {firstPath, secondPath}) {
            QFile file(path);
            QVERIFY(file.open(QIODevice::WriteOnly));
            QCOMPARE(file.write("data"), qint64(4));
        }

        ChatArea area(&account, *channel, QString(), false);
        auto* editor = area.findChild<OutgoingPostCreator*>();
        QVERIFY(editor);
        editor->setPlainText(QStringLiteral("draft text"));
        auto* viewport = editor->viewport();
        QMimeData mime;
        mime.setUrls({QUrl::fromLocalFile(firstPath), QUrl::fromLocalFile(secondPath)});
        const auto previousText = selectionColors().composerText;
        const auto restoreText = qScopeGuard([previousText] { selectionColors().composerText = previousText; });
        selectionColors().composerText = QColor("#425671");
        mime.setText(firstPath + QLatin1Char('\n') + secondPath);
#if QT_VERSION >= QT_VERSION_CHECK(6, 12, 0)
        QDragEnterEvent enter(QPointF(4, 4), Qt::CopyAction | Qt::MoveAction,
#else
        QDragEnterEvent enter(QPoint(4, 4), Qt::CopyAction | Qt::MoveAction,
#endif
                             &mime, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(viewport, &enter);
        QVERIFY(enter.isAccepted());
        QCOMPARE(enter.dropAction(), Qt::CopyAction);
        QDropEvent drop(QPointF(4, 4), Qt::CopyAction | Qt::MoveAction,
                        &mime, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(viewport, &drop);
        QVERIFY(drop.isAccepted());
        QCOMPARE(drop.dropAction(), Qt::CopyAction);
        QCOMPARE(editor->toPlainText(), QStringLiteral("draft text"));
        const auto attachments = editor->previewAttachments();
        QCOMPARE(int(attachments.size()), 2);
        auto* staged = area.findChild<OutgoingAttachmentList*>();
        QVERIFY(staged);
        QCOMPARE(staged->palette().color(QPalette::Text), selectionColors().composerText);
        auto* sizeCell = staged->itemWidget(staged->topLevelItem(0), 1);
        QVERIFY(sizeCell);
        QCOMPARE(sizeCell->palette().color(QPalette::WindowText), selectionColors().composerText);
        QCOMPARE(attachments.at(0).path, firstPath);
        QCOMPARE(attachments.at(1).path, secondPath);
        QVERIFY(QFile::exists(firstPath));
        QVERIFY(QFile::exists(secondPath));

        QMimeData invalid;
        invalid.setUrls({QUrl::fromLocalFile(directory.path())});
        QDropEvent invalidDrop(QPointF(4, 4), Qt::CopyAction,
                               &invalid, Qt::LeftButton, Qt::NoModifier);
        editor->onDropEvent(&invalidDrop);
        QVERIFY(!invalidDrop.isAccepted());
        QCOMPARE(int(editor->previewAttachments().size()), 2);

        // A single image waits for confirmation, even with existing attachments.
        const QString photo = directory.filePath(QStringLiteral("image.png"));
        QImage image(80, 80, QImage::Format_RGB32);
        for (int y = 0; y < image.height(); ++y)
            for (int x = 0; x < image.width(); ++x)
                image.setPixel(x, y, qRgb(x, y, 0));
        QVERIFY(image.save(photo));
        QMimeData single;
        single.setUrls({QUrl::fromLocalFile(photo)});
        const auto dropImage = [&](QMimeData* data) {
            QDropEvent event(QPointF(4, 4), Qt::CopyAction, data, Qt::LeftButton, Qt::NoModifier);
            editor->onDropEvent(&event);
            return editor->findChild<QDialog*>(QStringLiteral("attachmentImageDialog"));
        };
        QPointer<QDialog> dialog = dropImage(&single);
        QVERIFY(dialog);
        QCOMPARE(int(editor->previewAttachments().size()), 2);
        dialog->reject();
        QTRY_VERIFY(dialog.isNull());
        QCOMPARE(int(editor->previewAttachments().size()), 2);

        dialog = dropImage(&single);
        QVERIFY(dialog);
        auto* attach = dialog->findChild<QPushButton*>(QStringLiteral("attachImage"));
        QVERIFY(attach);
        QTRY_VERIFY(attach->isEnabled());
        attach->click();
        QTRY_VERIFY(dialog.isNull());
        QCOMPARE(int(editor->previewAttachments().size()), 3);
        QCOMPARE(editor->previewAttachments().last().path, photo);

        // Raw image MIME data uses the same path as a clipboard screenshot.
        QMimeData pixels;
        pixels.setImageData(image);
        dialog = dropImage(&pixels);
        QVERIFY(dialog);
        auto* canvas = dialog->findChild<QWidget*>(QStringLiteral("attachmentCropCanvas"));
        auto* right = dialog->findChild<QPushButton*>(QStringLiteral("rotateRight"));
        attach = dialog->findChild<QPushButton*>(QStringLiteral("attachImage"));
        QVERIFY(canvas && right && attach);
        for (const auto* name : {"rotateLeft", "rotateRight", "resetImage", "attachImage"}) {
            auto* action = dialog->findChild<QPushButton*>(QString::fromLatin1(name));
            QVERIFY(action);
            QVERIFY(!action->icon().pixmap(action->iconSize()).isNull());
        }
        QTRY_VERIFY(canvas->isVisible());
        const QPoint center = canvas->rect().center();
        const int quarter = (qMin(canvas->width(), canvas->height()) - 20) / 4;
        QTest::mousePress(canvas, Qt::LeftButton, Qt::NoModifier, center - QPoint(quarter, quarter));
        QTest::mouseRelease(canvas, Qt::LeftButton, Qt::NoModifier, center + QPoint(quarter, 0));
        right->click();
        attach->click();
        QTRY_COMPARE(int(editor->previewAttachments().size()), 4);
        const auto edited = editor->previewAttachments().last().path;
        QVERIFY(AttachmentUploadService::isManagedLocalFile(edited));
        const QImage result(edited);
        const auto expected = image.copy(20, 20, 40, 20).transformed(QTransform().rotate(90));
        QCOMPARE(result.size(), expected.size());
        QCOMPARE(result.pixel(0, 0), expected.pixel(0, 0));
        QCOMPARE(result.pixel(19, 39), expected.pixel(19, 39));
        QCOMPARE(editor->toPlainText(), QStringLiteral("draft text"));
        QCOMPARE(QImage(photo).pixel(0, 0), image.pixel(0, 0));
    }

    void sidebarAndComposerMenusHaveSymbolicIcons()
    {
        Server server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        SingleAccountTestSession fixture(QStringLiteral("fixture-account"));
        auto& [accountManager, account, backendSession, backend] = fixture;
        backend.networkSession().setHost(serverBaseUrl(server));
        auto& storage = backend.getStorage();
        AccountTestSession::seedLoginUser(backend, QJsonObject {
            {QStringLiteral("id"), QStringLiteral("user")},
            {QStringLiteral("username"), QStringLiteral("tester")}
        });
        auto* team = storage.addTeam(QJsonObject {
            {QStringLiteral("id"), QStringLiteral("team")},
            {QStringLiteral("name"), QStringLiteral("team")}
        });
        QVERIFY(team);
        auto* channel = storage.addTeamChannel(*team, QJsonObject {
            {QStringLiteral("id"), QStringLiteral("channel")},
            {QStringLiteral("team_id"), QStringLiteral("team")},
            {QStringLiteral("type"), QStringLiteral("O")},
            {QStringLiteral("name"), QStringLiteral("test")}
        });
        QVERIFY(channel);

        QSystemTrayIcon tray;
        MainWindow window(nullptr, tray);
        QVERIFY(attachSnapshotFixture(window, account));
        auto* sidebar = window.findChild<QMenu*>(
            QStringLiteral("sidebarMainMenu"));
        QVERIFY(sidebar);
        QVERIFY(!sidebar->findChild<QMenu*>(QStringLiteral("sidebarFileMenu")));
        QVERIFY(!sidebar->findChild<QAction*>(QStringLiteral("sidebarLogoutAction")));
        auto* help = sidebar->findChild<QMenu*>(
            QStringLiteral("sidebarHelpMenu"));
        QVERIFY(help);
        const auto actions = sidebar->actions();
        QVERIFY(actions.size() >= 2);
        auto* quit = actions.constLast();
        QCOMPARE(quit->objectName(), QStringLiteral("sidebarQuitAction"));
        QVERIFY(actions.at(actions.size() - 2)->isSeparator());
        QCOMPARE(quit->shortcut(), QKeySequence(QStringLiteral("Ctrl+Shift+Q")));
        QCOMPARE(quit->shortcutContext(), Qt::ApplicationShortcut);
        QCOMPARE(quit->menuRole(), QAction::QuitRole);
        QVERIFY(window.actions().contains(quit));

        const auto verifyAllIcons = [](QMenu* menu) {
            QVERIFY(menu);
            for (QAction* action : menu->actions()) {
                if (action->isSeparator()) {
                    continue;
                }
                QVERIFY2(!action->icon().isNull(),
                         qPrintable(action->text()));
                QVERIFY2(!action->property(
                    "matterleastMenuIconPath").toString().isEmpty(),
                    qPrintable(action->text()));
            }
        };
        verifyAllIcons(sidebar);
        verifyAllIcons(help);


        ChatArea area(&account, *channel, QString(), false);
        auto* attachMenu = area.findChild<QMenu*>(
            QStringLiteral("composerAttachMenu"));
        QVERIFY(attachMenu);
        auto* attachFile = attachMenu->findChild<QAction*>(
            QStringLiteral("composerAttachFileAction"));
        auto* attachPoll = attachMenu->findChild<QAction*>(
            QStringLiteral("composerAttachPollAction"));
        auto* ktalk = attachMenu->findChild<QAction*>(
            QStringLiteral("composerKTalkAction"));
        QVERIFY(attachFile);
        QVERIFY(attachPoll);
        QVERIFY(ktalk);
        QVERIFY(!attachFile->icon().isNull());
        QVERIFY(!attachPoll->icon().isNull());
        QVERIFY(attachFile->property("matterleastMenuIconPath")
                    .toString().endsWith(QStringLiteral("menu-file")));
        QVERIFY(attachPoll->property("matterleastMenuIconPath")
                    .toString().endsWith(QStringLiteral("menu-poll")));

        // Resource refresh must not overwrite KTalk's plugin-provided icon.
        const QIcon ktalkIcon = ktalk->icon();
        emit attachMenu->aboutToShow();
        QCOMPARE(ktalk->icon().cacheKey(), ktalkIcon.cacheKey());
    }

    void sessionRestoresTabOrderDockAndDetachedWindow()
    {
        const auto tabCloseButton = [](QTabBar* bar, int index) {
            return qobject_cast<QToolButton*>(bar->tabButton(index, QTabBar::RightSide));
        };
        Server server;
        server.startupChannels = true;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        const QString key = sessionKey(serverBaseUrl(server));
        MLOptions::instance()->setValue(key, QByteArray());
        QSystemTrayIcon tray;
        {
            SingleAccountTestSession fixture(QStringLiteral("fixture-account"));
            auto& [accountManager, account, backendSession, backend] = fixture;
        backend.networkSession().setHost(serverBaseUrl(server));
            AccountTestSession::seedLoginUser(backend, QJsonObject {{"id", "user"}, {"username", "tester"}});
            MainWindow window(nullptr, tray);
            QVERIFY(attachSnapshotFixture(window, account));
            window.show();
            QTRY_VERIFY(window.findChild<QTabBar*>(QStringLiteral("navigationTabs")));
            QTRY_VERIFY(backend.getStorage().getChannelById("channel"));
            QTRY_VERIFY(account.conversations().teamState("team")
                        && account.conversations().teamState("team")->category("dm"));
            auto& ui = NavigationUiController::instance(window);
            auto& navigation = account.navigation();
            navigation.openChannelInTab("channel");
            // A checkable menu action adds a checkmark column that shifts all
            // header-menu icons. Pin state must be expressed by icon + label.
            auto* pinAction = window.findChild<QAction*>(
                QStringLiteral("tabPinAction"));
            QVERIFY(pinAction);
            QVERIFY(!pinAction->isCheckable());
            QVERIFY(!pinAction->icon().isNull());
            QCOMPARE(pinAction->text(), QStringLiteral("Pin tab"));
            pinAction->trigger();
            QCOMPARE(pinAction->text(), QStringLiteral("Unpin tab"));
            pinAction->trigger();
            QCOMPARE(pinAction->text(), QStringLiteral("Pin tab"));
            navigation.openThreadInTab("channel", rootId(201));
            navigation.openThreadInTab("channel", rootId(202));
            auto* tabs = window.findChild<QTabBar*>(QStringLiteral("navigationTabs"));
            QCOMPARE(tabs->count(), 3);
            auto* thread = ui.findThread("channel", rootId(202));
            QVERIFY(thread);
            auto* threadPin = thread->findChild<QAction*>(QStringLiteral("tabPinAction"));
            QVERIFY(threadPin && threadPin->isVisible() && threadPin->isEnabled());
            QCOMPARE(threadPin->text(), QStringLiteral("Pin tab"));
            threadPin->trigger();
            QCOMPARE(threadPin->text(), QStringLiteral("Unpin tab"));
            auto* close = tabCloseButton(tabs, 2);
            QVERIFY(close && !close->isHidden());
            QCOMPARE(close->text(), QString::fromUtf8("×"));
            tabs->moveTab(2, 1);
            QCOMPARE(tabCloseButton(tabs, 1), close);
            tabs->setCurrentIndex(1);
            auto* channel = backend.getStorage().getChannelById("channel");
            QVERIFY(channel);
            auto* dock = new ChatArea(&account, *channel, rootId(203), nullptr);
            ui.presentThread(dock);
            auto* detached = new ChatArea(&account, *channel, rootId(204), nullptr);
            const auto cleanupDetached = qScopeGuard([area = QPointer<ChatArea>(detached)] { delete area.data(); });
            detached->setProperty("threadDetached", true);
            detached->resize(640, 480);
            ui.presentThread(detached);
            QTRY_VERIFY(channel->postIdToPost.contains(rootId(204)));
            tabs->setCurrentIndex(1);
            ui.saveSession();
            const auto saved = QJsonDocument::fromJson(MLOptions::instance()->value<QByteArray>(key)).object();
            QCOMPARE(saved.value("tabs").toArray().size(), 3);
            QCOMPARE(saved.value("tabs").toArray().at(1).toObject().value("root").toString(), rootId(202));
            QVERIFY(saved.value("tabs").toArray().at(1).toObject().value("pinned").toBool());
            QCOMPARE(saved.value("active_tab").toObject().value("root").toString(), rootId(202));
            QCOMPARE(saved.value("threads").toArray().size(), 2);
        }
        {
            SingleAccountTestSession fixture(QStringLiteral("fixture-account"));
            auto& [accountManager, account, backendSession, backend] = fixture;
        backend.networkSession().setHost(serverBaseUrl(server));
            AccountTestSession::seedLoginUser(backend, QJsonObject {{"id", "user"}, {"username", "tester"}});
            MainWindow window(nullptr, tray);
            QVERIFY(attachSnapshotFixture(window, account));
            window.show();
            // No manual restore call: exercise the real startup readiness path.
            QTRY_VERIFY(NavigationUiController::instance(window).findThread("channel", rootId(204)));
            auto& ui = NavigationUiController::instance(window);
            auto* detached = ui.findThread("channel", rootId(204));
            const auto cleanupDetached = qScopeGuard([area = QPointer<ChatArea>(detached)] { delete area.data(); });
            auto* tabs = window.findChild<QTabBar*>(QStringLiteral("navigationTabs"));
            QCOMPARE(tabs->count(), 3);
            QCOMPARE(tabs->currentIndex(), 1);
            auto* restoredThread = ui.findThread("channel", rootId(202));
            QVERIFY(restoredThread && restoredThread->property("threadTabbed").toBool());
            auto* restoredPin = restoredThread->findChild<QAction*>(QStringLiteral("tabPinAction"));
            QVERIFY(restoredPin && restoredPin->isVisible() && restoredPin->isEnabled());
            QCOMPARE(restoredPin->text(), QStringLiteral("Unpin tab"));
            restoredPin->trigger();
            QCOMPARE(restoredPin->text(), QStringLiteral("Pin tab"));
            auto* dock = ui.findThread("channel", rootId(203));
            QVERIFY(dock);
            auto* stack = window.findChild<QStackedWidget*>(QStringLiteral("threadStack"));
            QCOMPARE(stack->currentWidget(), dock);
            QVERIFY(!stack->isHidden());
            QVERIFY(detached->isWindow());
            checkChatHeader(detached, detached->palette().color(QPalette::Window));
            QVERIFY(detached->property("threadDetached").toBool());
            QCOMPARE(detached->size(), QSize(640, 480));
            QTRY_VERIFY(backend.getStorage().getChannelById("channel")->postIdToPost.contains(rootId(202)));
            ui.saveSession();
            const auto saved = QJsonDocument::fromJson(MLOptions::instance()->value<QByteArray>(key)).object();
            QCOMPARE(saved.value("tabs").toArray().at(2).toObject().value("root").toString(), rootId(201));
            QTest::mouseClick(tabs, Qt::MiddleButton, Qt::NoModifier, tabs->tabRect(2).center());
            QTRY_COMPARE(tabs->count(), 2);
            ui.saveSession();
            QCOMPARE(QJsonDocument::fromJson(MLOptions::instance()->value<QByteArray>(key))
                         .object().value("tabs").toArray().size(), 2);
            auto* close = tabCloseButton(tabs, 1);
            QVERIFY(close && close->isVisible());
            QTRY_COMPARE(tabs->childAt(close->mapTo(tabs, close->rect().center())), close);
            QVERIFY(tabs->tabRect(1).contains(close->mapTo(tabs, close->rect().center())));
            QVERIFY(tabs->styleSheet().isEmpty());
            QVERIFY(tabs->tabRect(1).contains(close->geometry()));
            {
                // View changes insert tabs directly while the bar's signals are blocked.
                QSignalBlocker blocker(tabs);
                tabs->insertTab(0, QStringLiteral("Channel A"));
                auto* inserted = tabCloseButton(tabs, 0);
                QVERIFY(inserted && inserted->isVisible());
                QCOMPARE(inserted->text(), QString::fromUtf8("×"));
                QTRY_COMPARE(tabs->childAt(inserted->mapTo(tabs, inserted->rect().center())), inserted);
                QCOMPARE(inserted->width(), inserted->height());
                QVERIFY(inserted->width() >= 18);
                if (qApp->style()->objectName() == QLatin1String("fusion")) {
                    // Compare the two visible insets, excluding the invisible
                    // hit area around the cross. Measure a non-elided title.
                    const int oldMinimum = tabs->minimumWidth();
                    tabs->setMinimumWidth(tabs->sizeHint().width());
                    const auto rect = tabs->tabRect(0);
                    const auto tabPalette = tabs->palette();
                    const auto before = tabs->grab(rect).toImage();
                    auto accent = tabPalette;
                    for (auto role : {QPalette::PlaceholderText, QPalette::WindowText, QPalette::ButtonText})
                        accent.setColor(role, Qt::red);
                    tabs->setPalette(accent);
                    const auto after = tabs->grab(rect).toImage();
                    tabs->setPalette(tabPalette);
                    const auto scale = before.devicePixelRatio();
                    const auto button = inserted->geometry().translated(-rect.topLeft());
                    QRect ink;
                    for (int x = 0; x < qRound(button.left() * scale); ++x) {
                        for (int y = 0; y < before.height(); ++y) {
                            if (before.pixel(x, y) != after.pixel(x, y))
                                ink |= QRect(x, y, 1, 1);
                        }
                    }
                    QVERIFY(!ink.isEmpty());
                    const int mark = inserted->fontMetrics().tightBoundingRect(inserted->text()).width();
                    const int inset = (button.width() - mark) / 2;
                    const int leading = qRound(ink.left() / scale);
                    const int trailing = rect.width() - 1 - button.right() + inset;
                    const int gap = button.left() + inset - qRound((ink.right() + 1) / scale);
                    QVERIFY(qAbs(leading - trailing) <= 3);
                    QVERIFY(gap > 0 && gap < trailing);
                    tabs->setMinimumWidth(oldMinimum);
                }
                tabs->removeTab(0);
            }
            tabs->moveTab(1, 0);
            QSignalSpy requested(tabs, &QTabBar::tabCloseRequested);
            QTest::mouseClick(close, Qt::LeftButton);
            QCOMPARE(requested.count(), 1);
            QCOMPARE(requested.first().first().toInt(), 0);
            QCOMPARE(tabs->count(), 1);
        }
    }

    void profileDmRestoresWindowBeforeReplacingChannel()
    {
        auto* resize = MLOptions::instance()->optionObject<bool>(
            THREAD_SIDEBAR_RESIZE_WINDOW, THREAD_SIDEBAR_RESIZE_WINDOW_DEFAULT);
        auto* follows = MLOptions::instance()->optionObject<bool>(
            THREAD_SIDEBAR_FOLLOWS_CHANNEL, THREAD_SIDEBAR_FOLLOWS_CHANNEL_DEFAULT);
        const auto oldResize = resize->value();
        const auto oldFollows = follows->value();
        const auto restore = qScopeGuard([&] {
            resize->setValue(oldResize);
            follows->setValue(oldFollows);
        });
        resize->setValue(true);
        follows->setValue(true);
        Server server;
        server.startupChannels = true;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        MLOptions::instance()->setValue(sessionKey(serverBaseUrl(server)), QByteArray());
        SingleAccountTestSession fixture(QStringLiteral("profile-dm"));
        auto& account = fixture.account;
        auto& backend = fixture.backend;
        backend.networkSession().setHost(serverBaseUrl(server));
        auto& storage = backend.getStorage();
        AccountTestSession::seedLoginUser(backend, {{"id", "user"}, {"username", "tester"}});
        QSystemTrayIcon tray;
        MainWindow window(nullptr, tray);
        QVERIFY(attachSnapshotFixture(window, account));
        window.showNormal();
        window.resize(960, 600);
        auto* tree = window.findChild<ChannelTree*>("channelList");
        auto* splitter = window.findChild<QSplitter*>("contentSplitter");
        auto* dock = window.findChild<QStackedWidget*>("threadStack");
        QVERIFY(tree && splitter && dock);
        QTRY_VERIFY(storage.getChannelById("channel"));
        QTRY_VERIFY(account.conversations().teamState("team")
                    && account.conversations().teamState("team")->category("dm"));
        auto& controller = NavigationUiController::instance(window);
        controller.restoreSession();
        QVERIFY(tree->openChannelForAccount("channel", account.id()));
        QTRY_VERIFY(tree->getCurrentPage());
        auto* previous = tree->getCurrentPage();
        QCOMPARE(previous->getChannel().id, QStringLiteral("channel"));
        QVERIFY(storage.addUser({{"id", "peer"}, {"username", "peer"}}));
        auto* dm = storage.addDirectChannel({
            {"id", "old-dm"}, {"name", "peer__user"}, {"type", "D"}});
        QVERIFY(dm);
        QPointer<ChatArea> thread = new ChatArea(&account, previous->getChannel(), rootId(401), nullptr);
        controller.presentThread(thread);
        QTRY_VERIFY(splitter->sizes().value(1) > 0);
        const bool wayland = QApplication::platformName().startsWith(QStringLiteral("wayland"));
        if (wayland) {
            QVERIFY(QTest::qWaitForWindowExposed(&window));
            QTRY_COMPARE(QGuiApplication::focusWindow(), window.windowHandle());
            QTest::qWait(200);
        }
        UserProfileDialog profile(account, *storage.getUserById("peer"), previous);
        profile.show();
        if (wayland) {
            QVERIFY(QTest::qWaitForWindowExposed(&profile));
            QTRY_COMPARE(QGuiApplication::focusWindow(), profile.windowHandle());
            QTest::qWait(200);
        }
        auto* message = profile.findChild<QPushButton*>("messageButton");
        QTRY_VERIFY(message && message->isEnabled());
        const int expanded = window.width();
        const int target = expanded - splitter->sizes().at(1) - splitter->handleWidth();
        bool closedOnPreviousPage = false;
        connect(dock, &QStackedWidget::widgetRemoved, &profile, [&](int) {
            closedOnPreviousPage = tree->getCurrentPage() == previous && dock->isHidden();
        });
        // The fixture can still activate its startup channel. Count only
        // presentations of this DM and verify the account-scoped selection.
        int dmActivations = 0;
        connect(tree, &ChannelTree::channelActivated, &profile, [&] {
            if (tree->getCurrentPage() && &tree->getCurrentPage()->getChannel() == dm)
                ++dmActivations;
        });
        QSignalSpy selections(tree, &ChannelTree::storedChannelOpenFinished);
        QSignalSpy postRequests(&account.navigation(), &AppNavigationService::channelRequested);
        QTest::mouseClick(message, Qt::LeftButton);
        QTRY_COMPARE(selections.size(), 1);
        QCOMPARE(selections.first().at(0).toString(), account.id());
        QCOMPARE(selections.first().at(1).toString(), dm->id);
        QVERIFY(selections.first().at(2).toBool());
        QCOMPARE(postRequests.size(), 0);
        QTRY_VERIFY(tree->getCurrentPage() && &tree->getCurrentPage()->getChannel() == dm);
        QVERIFY(closedOnPreviousPage);
        QVERIFY(!profile.isVisible());
        QTRY_VERIFY(thread.isNull());
        QCOMPARE(dmActivations, 1);
        if (wayland) {
            // Wait past focus return: KWin can send the old size after
            // the synchronous resize has already reached its target.
            QTRY_COMPARE(QGuiApplication::focusWindow(), window.windowHandle());
            QTest::qWait(350);
        }
        const int minimum = qMax(window.minimumWidth(), window.minimumSizeHint().width());
        QTRY_VERIFY(qAbs(window.width() - qMin(expanded, qMax(target, minimum))) <= 1);
        if (wayland) {
            // After the focus transition, deliberately returning to the
            // original width must not trigger a second correction.
            window.resize(expanded, window.height());
            QTest::qWait(150);
            QCOMPARE(window.width(), expanded);
        }
    }

    void replacingDockDisposesOldThreadView_data()
    {
        QTest::addColumn<bool>("resizeWindow");
        QTest::addColumn<int>("bubbleColumns");
        QTest::addColumn<bool>("nearRightEdge");
        QTest::newRow("automatic-resize") << true << 60 << false;
        QTest::newRow("automatic-capped-bubble") << true << 20 << false;
        QTest::newRow("automatic-right-edge") << true << 60 << true;
        QTest::newRow("fixed-window") << false << 60 << false;
    }

    void replacingDockDisposesOldThreadView()
    {
        QFETCH(bool, resizeWindow);
        QFETCH(int, bubbleColumns);
        QFETCH(bool, nearRightEdge);
        auto* resizeOption = MLOptions::instance()->optionObject<bool>(
            THREAD_SIDEBAR_RESIZE_WINDOW, THREAD_SIDEBAR_RESIZE_WINDOW_DEFAULT);
        const auto savedResize = resizeOption->value();
        const auto restoreResize = qScopeGuard([&] { resizeOption->setValue(savedResize); });
        resizeOption->setValue(resizeWindow);
        auto* columns = MLOptions::instance()->optionObject<int>(
            CHAT_BUBBLE_COLUMNS, CHAT_BUBBLE_COLUMNS_DEFAULT);
        const auto savedColumns = columns->value();
        const auto restoreColumns = qScopeGuard([&] { columns->setValue(savedColumns); });
        columns->setValue(bubbleColumns);
        Server server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        // Explicitly establish a blank persisted session for this isolated
        // fixture. saveSession() otherwise intentionally refuses to write
        // before the one-time restoreSession() readiness gate has run.
        MLOptions::instance()->setValue(sessionKey(serverBaseUrl(server)), QByteArray());
        SingleAccountTestSession fixture(QStringLiteral("fixture-account"));
        auto& [accountManager, account, backendSession, backend] = fixture;
        backend.networkSession().setHost(serverBaseUrl(server));
        auto& storage = backend.getStorage();
        AccountTestSession::seedLoginUser(backend, QJsonObject {{"id", "user"}, {"username", "tester"}});
        auto* channel = storage.addGroupChannel(
            QJsonObject {{"id", "channel"}, {"type", "G"}});
        QVERIFY(channel);
        QSystemTrayIcon tray;
        MainWindow window(nullptr, tray);
        QVERIFY(attachSnapshotFixture(window, account));
        window.show();

        auto& controller = NavigationUiController::instance(window);
        controller.restoreSession();
        auto* splitter = window.findChild<QSplitter*>(QStringLiteral("contentSplitter"));
        auto* sidebar = window.findChild<QSplitter*>(QStringLiteral("sidebarSplitter"));
        QVERIFY(splitter && sidebar);
        window.showNormal();
        window.resize(760, 600);
        QCoreApplication::processEvents();
        const bool positionKnown = !QApplication::platformName().startsWith(QLatin1String("wayland"));
        const QRect originalScreen = window.screen() ? window.screen()->availableGeometry() : QRect();
        if (nearRightEdge && positionKnown && originalScreen.isValid()
            && window.frameGeometry().width() <= originalScreen.width()) {
            window.move(originalScreen.right() - window.frameGeometry().width() + 1,
                        window.pos().y());
            QCoreApplication::processEvents();
        }
        const QRect frameBefore = window.frameGeometry();
        const int frameLimit = availableThreadFrameWidth(frameBefore.left(), originalScreen, positionKnown);
        const int before = window.width();
        const QRect geometryBefore = window.geometry();
        const int sidebarBefore = sidebar->sizes().value(0);
        const int channelBefore = splitter->sizes().value(0);
        QVERIFY(channelBefore > 0);
        QPointer<ChatArea> old = new ChatArea(&account, *channel, rootId(401), nullptr);
        controller.presentThread(old);
        QVERIFY(old);
        if (frameLimit >= frameBefore.width())
            QVERIFY(window.width() >= before);
        if (!resizeWindow)
            QCOMPARE(window.geometry(), geometryBefore);
        QVERIFY(splitter->sizes().value(0) > 0 && splitter->sizes().value(1) > 0);
        // The original screen/frame-position limit is respected unless a
        // real top-level widget minimum makes fitting impossible.
        if (resizeWindow && frameLimit > 0) {
            const int frameExtra = qMax(0, window.frameGeometry().width() - window.width());
            const int minimum = qMax(window.minimumWidth(), window.minimumSizeHint().width());
            QVERIFY(window.frameGeometry().width() <= qMax(frameLimit, minimum + frameExtra));
            if (positionKnown && frameBefore.right() <= originalScreen.right()
                && minimum + frameExtra <= frameLimit) {
                QCOMPARE(window.frameGeometry().left(), frameBefore.left());
                QVERIFY(window.frameGeometry().right() <= originalScreen.right());
            }
        }
        QCOMPARE(sidebar->sizes().value(0), sidebarBefore);
        const int total = splitter->sizes().value(0) + splitter->sizes().value(1);
        if (resizeWindow) {
            QFont font;
            if (!font.fromString(MLOptions::instance()->value<QString>(
                    CHAT_FONT, QApplication::font().toString())))
                font = QApplication::font();
            const int comfortable = qMax(280, PostWidget::comfortableTimelineWidth(
                font, splitter, bubbleColumns) + 4
                + window.style()->pixelMetric(QStyle::PM_ScrollBarExtent, nullptr, &window));
            const auto expected = preservedChannelPaneSizes(total, channelBefore, 280, comfortable);
            QVERIFY(qAbs(splitter->sizes().value(0) - expected.value(0)) <= 1);
            QVERIFY(splitter->sizes().value(1) <= qMax(280, qMin(channelBefore, comfortable)) + 1);
        }
        const int manualRight = qMin(total - 1, qMax(280, total / 2 + 40));
        splitter->setSizes({total - manualRight, manualRight});
        const auto manualSizes = splitter->sizes();
        const int openedWidth = window.width();
        auto* replacement = new ChatArea(&account, *channel, rootId(402), nullptr);
        controller.presentThread(replacement);
        QCOMPARE(window.width(), openedWidth);
        QCOMPARE(splitter->sizes(), manualSizes);
        QTRY_VERIFY(old.isNull());
        QCOMPARE(controller.findThread("channel", rootId(402)), replacement);
        auto* stack = window.findChild<QStackedWidget*>(
            QStringLiteral("threadStack"));
        QVERIFY(stack);
        QCOMPARE(stack->count(), 1);
        controller.saveSession();
        const QJsonObject persisted = QJsonDocument::fromJson(
            MLOptions::instance()->value<QByteArray>(sessionKey(serverBaseUrl(server)))).object();
        QCOMPARE(persisted.value("threads").toArray().size(), 1);

        auto* close = replacement->findChild<QToolButton*>(QStringLiteral("threadCloseButton"));
        QVERIFY(close);
        auto* detach = replacement->findChild<QToolButton*>(QStringLiteral("threadPresentationButton"));
        QVERIFY(detach);
        QVERIFY(!close->icon().isNull());
        QCOMPARE(close->iconSize(), detach->iconSize());
        QCOMPARE(close->toolButtonStyle(), Qt::ToolButtonIconOnly);
        close->click();
        QTRY_VERIFY(stack->isHidden());
        // Qt 5 may update splitter geometry on the next layout event.
        QTRY_COMPARE(splitter->sizes().value(1), 0);
        QVERIFY(window.width() <= openedWidth);
        if (!resizeWindow) {
            QCOMPARE(window.geometry(), geometryBefore);
        } else {
            const int requested = openedWidth - manualSizes.at(1) - splitter->handleWidth();
            const int minimum = qMax(window.minimumWidth(), window.minimumSizeHint().width());
            QVERIFY(qAbs(window.width() - qMin(openedWidth, qMax(requested, minimum))) <= 1);
            if (requested >= minimum)
                QVERIFY(qAbs(splitter->sizes().value(0) - manualSizes.at(0)) <= 1);
        }
        QCOMPARE(sidebar->sizes().value(0), sidebarBefore);
    }

    void replacingDockRetainsConfirmedPartialThreadHistory()
    {
        Server server;
        server.replyCount = 107;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        MLOptions::instance()->setValue(sessionKey(serverBaseUrl(server)), QByteArray());
        SingleAccountTestSession fixture(QStringLiteral("fixture-account"));
        auto& [manager, account, backendSession, backend] = fixture;
        backend.networkSession().setHost(serverBaseUrl(server));
        auto& storage = backend.getStorage();
        AccountTestSession::seedLoginUser(backend, QJsonObject {{"id", "user"}, {"username", "tester"}});
        auto* channel = storage.addGroupChannel(
            QJsonObject {{"id", "channel"}, {"type", "G"}});
        QVERIFY(channel);
        for (int number : {401, 402}) {
            auto root = post(number);
            root.insert("reply_count", server.replyCount);
            root.insert("last_reply_at", 1000000000000LL + number * 1000 + server.replyCount);
            channel->addPost(root);
        }
        QSystemTrayIcon tray;
        MainWindow window(nullptr, tray);
        QVERIFY(attachSnapshotFixture(window, account));
        window.resize(1000, 700);
        window.show();
        auto& controller = NavigationUiController::instance(window);
        controller.restoreSession();

        const auto present = [&](int number) {
            auto* area = new ChatArea(&account, *channel, rootId(number), nullptr);
            controller.presentThread(area);
            return area;
        };
        QPointer<ChatArea> first = present(401);
        auto* firstLog = first->findChild<ChatLogWidget*>("listWidget");
        QVERIFY(firstLog);
        QTRY_VERIFY(firstLog->findPost(replyId(401, server.replyCount)));
        QTRY_VERIFY(firstLog->source()->authoritativeSource()
                        ->isPostPositionAuthoritative(replyId(401, server.replyCount)));
        QPointer<AbstractPostSource> firstSource = firstLog->source();
        QTRY_VERIFY(server.threadLookups.contains(rootId(401)));
        // A confirmed visible tail does not imply that every demand has
        // finished. The idle cache deliberately rejects unresolved sources.
        // Synchronize with the same predicate as production admission.
        auto* firstThread = qobject_cast<ThreadPostSource*>(firstSource->authoritativeSource());
        QVERIFY(firstThread);
        QTRY_VERIFY(firstThread->canReuse());

        QPointer<ChatArea> second = present(402);
        auto* secondLog = second->findChild<ChatLogWidget*>("listWidget");
        QVERIFY(secondLog);
        QTRY_VERIFY(first.isNull());
        QTRY_VERIFY(secondLog->findPost(replyId(402, server.replyCount)));
        QTRY_VERIFY(secondLog->source()->authoritativeSource()
                        ->isPostPositionAuthoritative(replyId(402, server.replyCount)));
        QPointer<AbstractPostSource> secondSource = secondLog->source();
        auto* secondThread = qobject_cast<ThreadPostSource*>(secondSource->authoritativeSource());
        QVERIFY(secondThread);
        QTRY_VERIFY(secondThread->canReuse());
        QVERIFY(firstSource);
        const int firstRequests = server.threadLookups.count(rootId(401));
        const int secondRequests = server.threadLookups.count(rootId(402));

        QPointer<ChatArea> previous = second;
        for (int number : {401, 402, 401, 402}) {
            // WA_DeleteOnClose retires the old view asynchronously. Even a
            // fully cached new view can satisfy all its readiness checks
            // synchronously, before DeferredDelete transfers the old source.
            // Wait for that ownership transfer before reopening its thread.
            QPointer<ChatArea> reopened = present(number);
            auto* log = reopened->findChild<ChatLogWidget*>("listWidget");
            QVERIFY(log);
            QVERIFY2(number == 401 ? bool(firstSource) : bool(secondSource),
                     "Expected retained thread source was destroyed");
            QCOMPARE(log->source(), number == 401 ? firstSource.data() : secondSource.data());
            QTRY_VERIFY(previous.isNull());
            QVERIFY(firstSource);
            QVERIFY(secondSource);
            QTRY_VERIFY(log->findPost(replyId(number, server.replyCount)));
            auto* thread = qobject_cast<ThreadPostSource*>(log->source()->authoritativeSource());
            QVERIFY(thread);
            QTRY_VERIFY(thread->canReuse());
            previous = reopened;
        }
        QCOMPARE(server.threadLookups.count(rootId(401)), firstRequests);
        QCOMPARE(server.threadLookups.count(rootId(402)), secondRequests);
        QCOMPARE(window.findChild<QStackedWidget*>("threadStack")->count(), 1);
    }

    void startupOnlyMaterializesSelectedTabAndVisibleDock()
    {
        Server server;
        server.startupChannels = true;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        const QJsonObject tab1 {{"channel", "channel"}, {"root", rootId(301)},
                                {"post", replyId(301, 2)}};
        const QJsonObject tab2 {{"channel", "channel"}, {"root", rootId(302)}};
        const QJsonObject oldDock {{"channel", "channel"}, {"root", rootId(303)},
                                   {"mode", "dock"}};
        const QJsonObject activeDock {{"channel", "channel"}, {"root", rootId(304)},
                                      {"mode", "dock"}};
        const QJsonObject snapshot {{"version", 1},
            {"tabs", QJsonArray {tab1, tab2}}, {"active_tab", tab2},
            {"central", QJsonObject {{"channel", "channel"}}},
            {"threads", QJsonArray {oldDock, activeDock}},
            {"active_dock", activeDock}, {"dock_visible", true}};
        MLOptions::instance()->setValue(
            sessionKey(serverBaseUrl(server)), QJsonDocument(snapshot).toJson(QJsonDocument::Compact));

        SingleAccountTestSession fixture(QStringLiteral("fixture-account"));
        auto& [accountManager, account, backendSession, backend] = fixture;
        backend.networkSession().setHost(serverBaseUrl(server));
        AccountTestSession::seedLoginUser(backend, QJsonObject {{"id", "user"}, {"username", "tester"}});
        QSystemTrayIcon tray;
        MainWindow window(nullptr, tray);
        QVERIFY(attachSnapshotFixture(window, account));
        window.show();
        auto& ui = NavigationUiController::instance(window);
        auto* tabs = window.findChild<QTabBar*>(QStringLiteral("navigationTabs"));
        QVERIFY(tabs);
        QTRY_VERIFY(ui.findThread("channel", rootId(302)));
        QTRY_VERIFY(ui.findThread("channel", rootId(304)));
        QCOMPARE(tabs->count(), 2);
        QCOMPARE(tabs->currentIndex(), 1);
        QVERIFY(!ui.findThread("channel", rootId(301)));
        QVERIFY(!ui.findThread("channel", rootId(303)));

        ui.saveSession();
        const QJsonObject persisted = QJsonDocument::fromJson(
            MLOptions::instance()->value<QByteArray>(sessionKey(serverBaseUrl(server)))).object();
        QCOMPARE(persisted.value("tabs").toArray().size(), 2);
        QCOMPARE(persisted.value("threads").toArray().size(), 1);
        QVERIFY(!persisted.contains("central")); // Hidden channel is not a session surface.
        QVERIFY(!persisted.value("tabs").toArray().at(0).toObject().contains("post"));
        QVERIFY(!persisted.value("threads").toArray().at(0).toObject().contains("post"));

        // The dormant tab is constructed only when the user selects it.
        tabs->setCurrentIndex(0);
        QTRY_VERIFY(ui.findThread("channel", rootId(301)));
    }

    void coldChannelSessionRestoresPostRelativeViewport()
    {
        // Exercise semantic navigation independently of the native window
        // manager's asynchronous resize/clamp when the thread dock opens.
        // Dock auto-resizing has its own integration/geometry tests.
        auto* resize = MLOptions::instance()->optionObject<bool>(
            THREAD_SIDEBAR_RESIZE_WINDOW, THREAD_SIDEBAR_RESIZE_WINDOW_DEFAULT);
        const auto savedResize = resize->value();
        const auto restoreResize = qScopeGuard([&] { resize->setValue(savedResize); });
        resize->setValue(false);
        Server server;
        server.startupChannels = true;
        server.channelRootCount = 48;
        QVERIFY(server.listen(QHostAddress::LocalHost));

        const QString targetId = channelPostId(24);
        const QJsonObject savedAnchor {
            {"post", targetId}, {"bottom", false}, {"fraction", 0.0}};
        const QJsonObject destination {
            {"channel", "channel"}, {"root", ""},
            {"anchor", savedAnchor}};
        MLOptions::instance()->setValue(sessionKey(serverBaseUrl(server)),
            QJsonDocument(QJsonObject {
                {"version", 2}, {"tabs", QJsonArray {destination}},
                {"active_tab", destination}})
                .toJson(QJsonDocument::Compact));

        SingleAccountTestSession fixture(QStringLiteral("fixture-account"));
        auto& [accountManager, account, backendSession, backend] = fixture;
        backend.networkSession().setHost(serverBaseUrl(server));
        AccountTestSession::seedLoginUser(backend, QJsonObject {{"id", "user"}, {"username", "tester"}});
        QSystemTrayIcon tray;
        MainWindow window(nullptr, tray);
        QVERIFY(attachSnapshotFixture(window, account));
        window.resize(1000, 700);
        window.show();
        // The navigation controller owns the tab bar and is constructed lazily.
        // Do not inspect it before establishing that owner.
        auto& ui = NavigationUiController::instance(window);

        auto* tabs = window.findChild<QTabBar*>(
            QStringLiteral("navigationTabs"));
        QVERIFY(tabs);
        QTRY_COMPARE(tabs->count(), 1);
        auto* tree = window.findChild<ChannelTree*>(
            QStringLiteral("channelList"));
        QVERIFY(tree);
        QTRY_VERIFY(tree->getCurrentPage()
            && tree->getCurrentPage()->getChannel().id == "channel");
        auto* log = tree->getCurrentPage()->findChild<ChatLogWidget*>(
            QStringLiteral("listWidget"));
        QVERIFY(log);
        QTRY_VERIFY(server.channelContextRequests.contains(targetId));
        // Wait for the session restore to finish, not just for the post to
        // become visible. A pending bookmark can otherwise be retried when
        // opening the dock changes the materialized range.
        QTRY_VERIFY(tree->getCurrentPage()->property("sessionBookmark").toString().isEmpty());

        // A body-only post lookup cannot assign ChannelPostSource an exact
        // position. The existing server-context adoption must materialize
        // the saved post at its relative viewport centre.
        qreal fraction = 0;
        QTRY_VERIFY(log->findPost(targetId)
            && log->source()->indexOfPost(targetId) >= 0
            && log->captureSemanticAnchorFraction(
                log->source()->indexOfPost(targetId),
                LongListWidget::SemanticAnchorPoint::ItemCenter,
                fraction)
            && qAbs(fraction) < 0.07);
        QVERIFY(!log->isAtEnd());

        ui.saveSession();
        const QJsonObject saved = QJsonDocument::fromJson(
            MLOptions::instance()->value<QByteArray>(sessionKey(serverBaseUrl(server)))).object();
        QCOMPARE(saved.value("tabs").toArray().at(0).toObject()
                     .value("anchor").toObject().value("post").toString(), targetId);

        // A message click is not a jump to its root. Keep an off-centre
        // position within the visible timeline and do not start a highlight.
        const ChatLogWidget::SemanticViewportBookmark clickedPosition {
            targetId, LongListWidget::SemanticAnchorPoint::ItemCenter, -0.3};
        // Directly positioning the test list does not emit userScrollStarted.
        // Match real user navigation by canceling stale activation bookmarks.
        tree->getCurrentPage()->preparePostNavigation();
        QVERIFY(log->restoreSemanticViewportBookmark(clickedPosition));
        QTRY_VERIFY(semanticBookmarkRestored(log, clickedPosition));
        QVERIFY(!log->findPost(targetId)->findChild<QVariantAnimation*>(
            QString(), Qt::FindDirectChildrenOnly));
        QSignalSpy threadNavigation(&account.navigation(), &AppNavigationService::channelRequested);
        log->findPost(targetId)->activateDefault();
        QTRY_VERIFY(ui.findThread(QStringLiteral("channel"), targetId));
        QCOMPARE(threadNavigation.count(), 1);
        QCOMPARE(threadNavigation.first().at(2).toString(), targetId);
        QVERIFY(!threadNavigation.first().at(7).toBool()); // No parent-root reveal.
        // The unwanted reveal is scheduled after presenting the dock.
        // Allow any deferred splitter/layout work to complete as well.
        QTest::qWait(150);
        QTRY_VERIFY(semanticBookmarkRestored(log, clickedPosition));
        QVERIFY(!log->findPost(targetId)->findChild<QVariantAnimation*>(
            QString(), Qt::FindDirectChildrenOnly));
        emit tree->getCurrentPage()->threadToggleRequested(targetId);
        QTRY_VERIFY(!ui.findThread(QStringLiteral("channel"), targetId));

        // Reuse the measured parent timeline. Both a normal dock opening and
        // an explicit root jump must move the channel away from its live edge.
        for (bool explicitRoot : {false, true}) {
            log->scrollToEnd();
            QTRY_VERIFY(log->isAtEnd());
            window.beginSemanticNavigation();
            window.openChannelPostForBackend(backend, QStringLiteral("channel"),
                explicitRoot ? targetId : QString(), targetId, {}, false, true, !explicitRoot);
            QTRY_VERIFY(ui.findThread(QStringLiteral("channel"), targetId));
            QTRY_VERIFY(log->findPost(targetId)
                && log->captureSemanticAnchorFraction(
                    log->source()->indexOfPost(targetId),
                    LongListWidget::SemanticAnchorPoint::ItemCenter, fraction)
                && qAbs(fraction) < 0.07);
            QVERIFY(!log->isAtEnd());
        }
    }

    void sidebarSwitchAfterScrollingToNewestOverridesRestoredBookmark()
    {
        Server server;
        server.startupChannels = true;
        server.secondChannel = true;
        server.channelRootCount = 48;
        QVERIFY(server.listen(QHostAddress::LocalHost));

        const QString targetId = channelPostId(24);
        const QJsonObject destination {
            {"channel", "channel"}, {"root", ""},
            {"anchor", QJsonObject {
                {"post", targetId}, {"bottom", false}, {"fraction", 0.0}}}};
        MLOptions::instance()->setValue(sessionKey(serverBaseUrl(server)),
            QJsonDocument(QJsonObject {
                {"version", 2}, {"tabs", QJsonArray {destination}},
                {"active_tab", destination}})
                .toJson(QJsonDocument::Compact));

        SingleAccountTestSession fixture(QStringLiteral("fixture-account"));
        auto& [accountManager, account, backendSession, backend] = fixture;
        backend.networkSession().setHost(serverBaseUrl(server));
        AccountTestSession::seedLoginUser(backend, QJsonObject {{"id", "user"}, {"username", "tester"}});
        QSystemTrayIcon tray;
        MainWindow window(nullptr, tray);
        QVERIFY(attachSnapshotFixture(window, account));
        window.resize(1000, 700);
        window.show();
        auto& ui = NavigationUiController::instance(window);
        auto* tree = window.findChild<ChannelTree*>(
            QStringLiteral("channelList"));
        QVERIFY(tree);
        QTRY_VERIFY(tree->getCurrentPage()
            && tree->getCurrentPage()->getChannel().id == "channel");
        auto* firstArea = tree->getCurrentPage();
        auto* log = firstArea->findChild<ChatLogWidget*>(
            QStringLiteral("listWidget"));
        QVERIFY(log);

        qreal fraction = 0;
        QTRY_VERIFY(log->findPost(targetId)
            && log->captureSemanticAnchorFraction(
                log->source()->indexOfPost(targetId),
                LongListWidget::SemanticAnchorPoint::ItemCenter, fraction)
            && qAbs(fraction) < 0.07);
        QVERIFY(!log->isAtEnd());

        // A scrollbar action is user input: it must supersede a stale
        // restoration intent even if source materialization is still ongoing.
        log->verticalScrollBar()->triggerAction(
            QAbstractSlider::SliderToMaximum);
        QTRY_VERIFY(log->isAtEnd());
        QVERIFY(firstArea->property("sessionBookmark").toString().isEmpty());

        QVERIFY(tree->openChannelForAccount(QStringLiteral("channel_other"), account.id()));
        QTRY_VERIFY(tree->getCurrentPage()
            && tree->getCurrentPage()->getChannel().id == "channel_other");
        QVERIFY(tree->openChannelForAccount(QStringLiteral("channel"), account.id()));
        QTRY_COMPARE(tree->getCurrentPage(), firstArea);
        QTRY_VERIFY(log->isAtEnd());

        ui.saveSession();
        const QJsonObject saved = QJsonDocument::fromJson(
            MLOptions::instance()->value<QByteArray>(sessionKey(serverBaseUrl(server)))).object();
        const QJsonObject snapshot = saved.value("active_tab").toObject();
        QCOMPARE(snapshot.value("channel").toString(), QStringLiteral("channel"));
        const QJsonObject edgeAnchor = snapshot.value("anchor").toObject();
        // A cold live edge may have no concrete bottommost PostWidget yet.
        // In that case an absent bookmark means 'reopen newest', not the
        // stale middle-of-log bookmark from the previous session.
        QVERIFY(edgeAnchor.isEmpty()
            || (edgeAnchor.value("bottom").toBool()
                && edgeAnchor.value("post").toString() != targetId));
    }

    void semanticBookmarksSurviveRestartOnlyForOpenSurfaces()
    {
        Server server;
        server.startupChannels = true;
        // Use enough content above and below the saved target for the center
        // coordinate to be physically attainable at both Qt5 and Qt6 metrics.
        server.replyCount = 48;
        QVERIFY(server.listen(QHostAddress::LocalHost));

        auto location = [](int thread, int reply, bool bottom, double fraction) {
            return QJsonObject {
                {"channel", "channel"},
                {"root", rootId(thread)},
                {"anchor", QJsonObject {
                    {"post", replyId(thread, reply)},
                    {"bottom", bottom},
                    {"fraction", fraction}}}};
        };
        const QJsonObject active = location(41, 24, false, -0.14);
        const QJsonObject inactive = location(42, 20, true, -0.03);
        QJsonObject detached = location(43, 24, false, 0.0);
        detached.insert("mode", "window");
        detached.insert("geometry", QString());

        const QString key = sessionKey(serverBaseUrl(server));
        MLOptions::instance()->setValue(key,
            QJsonDocument(QJsonObject {
                {"version", 2},
                {"tabs", QJsonArray {active, inactive}},
                {"active_tab", active},
                {"threads", QJsonArray {detached}},
                {"focused_window", detached}})
                .toJson(QJsonDocument::Compact));

        SingleAccountTestSession fixture(QStringLiteral("fixture-account"));
        auto& [accountManager, account, backendSession, backend] = fixture;
        backend.networkSession().setHost(serverBaseUrl(server));
        AccountTestSession::seedLoginUser(backend, QJsonObject {{"id", "user"}, {"username", "tester"}});
        QSystemTrayIcon tray;
        MainWindow window(nullptr, tray);
        QVERIFY(attachSnapshotFixture(window, account));
        window.show();
        auto& ui = NavigationUiController::instance(window);
        auto* tabs = window.findChild<QTabBar*>(QStringLiteral("navigationTabs"));
        QVERIFY(tabs);
        QTRY_COMPARE(tabs->count(), 2);
        QTRY_VERIFY(ui.findThread("channel", rootId(41)));
        QTRY_VERIFY(ui.findThread("channel", rootId(43)));
        // Detached windows are not owned by MainWindow. Guarantee their
        // destruction even when a QtTest assertion aborts this test early.
        QScopedPointer<ChatArea> detachedOwner(ui.findThread("channel", rootId(43)));
        // Inactive tabs are restored as semantic entries, not ChatAreas.
        QVERIFY(!ui.findThread("channel", rootId(42)));
        QTRY_VERIFY(server.postLookups.contains(replyId(41, 24)));
        QTRY_VERIFY(server.postLookups.contains(replyId(43, 24)));
        // Test the persisted measured anchor, not the temporary initial
        // viewport before the detached post has finished materializing.
        auto* detachedLog = ui.findThread("channel", rootId(43))
                                ->findChild<ChatLogWidget*>(QStringLiteral("listWidget"));
        QVERIFY(detachedLog);
        QTRY_VERIFY(detachedLog->findPost(replyId(43, 24)));

        // Restart must restore the same measured post/geometry rather than
        // merely serializing a plausible-looking JSON bookmark.
        auto* activeLog = ui.findThread("channel", rootId(41))
                              ->findChild<ChatLogWidget*>(QStringLiteral("listWidget"));
        QVERIFY(activeLog);
        qreal activeFraction = 0;
        const auto activeAnchored = [&] {
            if (!activeLog->findPost(replyId(41, 24))) return false;
            if (!activeLog->captureSemanticAnchorFraction(
                    activeLog->source()->indexOfPost(replyId(41, 24)),
                    LongListWidget::SemanticAnchorPoint::ItemCenter,
                    activeFraction)) return false;
            return qAbs(activeFraction + 0.14) < 0.07;
        };
        for (int elapsed = 0; elapsed < 15000 && !activeAnchored(); elapsed += 50) {
            QTest::qWait(50);
        }
        if (!activeAnchored()) {
            qWarning() << "Active thread anchor mismatch"
                       << "fraction=" << activeFraction
                       << "scroll=" << activeLog->verticalScrollBar()->value()
                       << "maximum=" << activeLog->verticalScrollBar()->maximum()
                       << "targetIndex=" << activeLog->source()->indexOfPost(replyId(41, 24));
        }
        QVERIFY(activeAnchored());
        qreal detachedFraction = 0;
        QTRY_VERIFY(detachedLog->captureSemanticAnchorFraction(
            detachedLog->source()->indexOfPost(replyId(43, 24)),
            LongListWidget::SemanticAnchorPoint::ItemCenter,
            detachedFraction)
            && qAbs(detachedFraction) < 0.07);

        ui.saveSession();
        QJsonObject saved = QJsonDocument::fromJson(
            MLOptions::instance()->value<QByteArray>(key)).object();
        QCOMPARE(saved.value("version").toInt(), 2);
        QCOMPARE(saved.value("tabs").toArray().size(), 2);
        ChatLogWidget::SemanticViewportBookmark visibleActive;
        ChatLogWidget::SemanticViewportBookmark visibleDetached;
        QVERIFY(activeLog->captureSemanticViewportBookmark(visibleActive));
        QVERIFY(detachedLog->captureSemanticViewportBookmark(visibleDetached));
        const QJsonObject savedActive = saved.value("tabs").toArray().at(0)
                                              .toObject().value("anchor").toObject();
        const auto matchesViewportOrPending = [](
            const QJsonObject& serialized,
            const ChatLogWidget::SemanticViewportBookmark& measured,
            const QString& requestedPost, qreal requestedFraction) {
            // While an asynchronous bookmark is settling, saveSession()
            // intentionally preserves the requested semantic anchor. Once
            // settled, it captures the centre post currently under the
            // viewport. Both represent the same visible position.
            const bool measuredAnchor =
                serialized.value("post").toString() == measured.postId
                && serialized.value("bottom").toBool()
                    == (measured.point == LongListWidget::SemanticAnchorPoint::ItemBottom)
                && qAbs(serialized.value("fraction").toDouble()
                        - measured.fraction) < 0.02;
            const bool pendingAnchor =
                serialized.value("post").toString() == requestedPost
                && !serialized.value("bottom").toBool()
                && qAbs(serialized.value("fraction").toDouble()
                        - requestedFraction) < 0.02;
            return measuredAnchor || pendingAnchor;
        };
        QVERIFY(matchesViewportOrPending(
            savedActive, visibleActive, replyId(41, 24), -0.14));
        // Inactive tabs preserve their original semantic bookmark verbatim.
        QCOMPARE(saved.value("tabs").toArray().at(1).toObject()
                     .value("anchor").toObject().value("post").toString(),
                 replyId(42, 20));
        QCOMPARE(saved.value("threads").toArray().size(), 1);
        const QJsonObject savedDetached = saved.value("threads").toArray().at(0)
                                                .toObject().value("anchor").toObject();
        QVERIFY(matchesViewportOrPending(
            savedDetached, visibleDetached, replyId(43, 24), 0.0));

        // Closing a tab removes its bookmark too; the snapshot must contain
        // only still-open presentation surfaces.
        QTest::mouseClick(tabs, Qt::MiddleButton, Qt::NoModifier,
                          tabs->tabRect(1).center());
        QTRY_COMPARE(tabs->count(), 1);
        ui.saveSession();
        saved = QJsonDocument::fromJson(
            MLOptions::instance()->value<QByteArray>(key)).object();
        QCOMPARE(saved.value("tabs").toArray().size(), 1);
        QVERIFY(activeLog->captureSemanticViewportBookmark(visibleActive));
        QVERIFY(matchesViewportOrPending(
            saved.value("tabs").toArray().at(0).toObject()
                 .value("anchor").toObject(),
            visibleActive, replyId(41, 24), -0.14));
    }

    void sessionDoesNotRestoreLegacyViewportBookmark()
    {
        Server server;
        server.startupChannels = true;
        server.replyCount = 731;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        const QJsonObject destination {{"channel", "channel"}, {"root", rootId(205)},
                                       {"post", replyId(205, 365)}};
        const QJsonObject snapshot {{"version", 1}, {"tabs", QJsonArray {destination}},
                                    {"active_tab", destination}};
        MLOptions::instance()->setValue(sessionKey(serverBaseUrl(server)), QJsonDocument(snapshot).toJson());
        SingleAccountTestSession fixture(QStringLiteral("fixture-account"));
        auto& [accountManager, account, backendSession, backend] = fixture;
        backend.networkSession().setHost(serverBaseUrl(server));
        AccountTestSession::seedLoginUser(backend, QJsonObject {{"id", "user"}, {"username", "tester"}});
        QSystemTrayIcon tray;
        MainWindow window(nullptr, tray);
        QVERIFY(attachSnapshotFixture(window, account));
        window.show();
        auto& ui = NavigationUiController::instance(window);
        QTRY_VERIFY(ui.findThread("channel", rootId(205)));
        auto* area = ui.findThread("channel", rootId(205));
        auto* log = area->findChild<ChatLogWidget*>(QStringLiteral("listWidget"));
        // A saved legacy post bookmark must not trigger random-seek traffic
        // or override the newest viewport at application launch.
        QTRY_VERIFY(log->isAtEnd());
        QVERIFY(!server.postLookups.contains(replyId(205, 365)));
        ui.saveSession();
        const auto saved = QJsonDocument::fromJson(
            MLOptions::instance()->value<QByteArray>(sessionKey(serverBaseUrl(server)))).object();
        QVERIFY(!saved.value("tabs").toArray().at(0).toObject().contains("post"));
        QVERIFY(!MLOptions::instance()->contains(sessionKey(serverBaseUrl(server), "other-user")));
    }

    void sessionDoesNotRestoreAnotherAccount()
    {
        Server server;
        server.startupChannels = true;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        const QJsonObject destination {{"channel", "channel"}, {"root", rootId(299)}};
        const QByteArray original = QJsonDocument(QJsonObject {{"version", 1},
            {"tabs", QJsonArray {destination}}, {"active_tab", destination}}).toJson();
        MLOptions::instance()->setValue(sessionKey(serverBaseUrl(server)), original);
        SingleAccountTestSession fixture(QStringLiteral("fixture-account"));
        auto& [accountManager, account, backendSession, backend] = fixture;
        backend.networkSession().setHost(serverBaseUrl(server));
        AccountTestSession::seedLoginUser(backend, QJsonObject {{"id", "other-user"}, {"username", "other"}});
        QSystemTrayIcon tray;
        MainWindow window(nullptr, tray);
        QVERIFY(attachSnapshotFixture(window, account));
        window.show();
        QTRY_VERIFY(account.conversations().teamState("team")
                    && account.conversations().teamState("team")->category("dm"));
        auto& ui = NavigationUiController::instance(window);
        QVERIFY(!ui.findThread("channel", rootId(299)));
        ui.saveSession();
        QCOMPARE(MLOptions::instance()->value<QByteArray>(sessionKey(serverBaseUrl(server))), original);
        QVERIFY(MLOptions::instance()->contains(sessionKey(serverBaseUrl(server), "other-user")));
    }

    void cachedRootAttentionTargetExcludesRepliesOwnPostsAndReadHistory()
    {
        // Synthetic posts only: no IDs, timestamps or message contents from
        // production conversations or diagnostic logs.
        Backend backend;
        auto& storage = backend.getStorage();
        AccountTestSession::seedLoginUser(backend, QJsonObject {{"id", "tester"}, {"username", "me"}});
        storage.addUser(QJsonObject {{"id", "sender"}, {"username", "colleague"}});
        auto* channel = storage.addGroupChannel(
            QJsonObject {{"id", "test-channel"}, {"type", "G"}});
        QVERIFY(channel);

        auto append = [channel](const QString& id, const QString& user,
                                std::uint64_t createdAt, const QString& root = QString()) {
            return channel->addPost(QJsonObject {
                {"id", id}, {"channel_id", "test-channel"},
                {"user_id", user}, {"root_id", root},
                {"create_at", static_cast<qint64>(createdAt)},
                {"update_at", static_cast<qint64>(createdAt)}
            });
        };
        QVERIFY(append("root-read", "sender", 100));
        QVERIFY(append("reply-newer", "sender", 170, "root-read"));
        QVERIFY(append("root-latest", "sender", 160));
        QVERIFY(append("root-first", "sender", 130));
        QVERIFY(append("root-own", "tester", 125));

        QCOMPARE(firstCachedUnreadRootPostId(*channel, 110),
                 QStringLiteral("root-first"));
        const QHash<QString, quint64> readRoots{{QStringLiteral("root-first"), 130}};
        QCOMPARE(firstCachedUnreadRootPostId(*channel, 110, 0, {}, readRoots),
                 QStringLiteral("root-latest"));
        QCOMPARE(firstCachedUnreadRootPostId(*channel, 135),
                 QStringLiteral("root-latest"));
        QCOMPARE(firstCachedUnreadRootPostId(*channel, 110, 130, "root-first"),
                 QStringLiteral("root-latest"));
        QVERIFY(firstCachedUnreadRootPostId(*channel, 165).isEmpty());
        QVERIFY(firstCachedUnreadRootPostId(*channel, 110, 160, "root-latest").isEmpty());

        FollowingModel::Entry cursor;
        cursor.resumeState = FollowingModel::ResumeState::FirstUnread;
        cursor.firstUnreadPostId = QStringLiteral("reply-newer");
        QVERIFY(followingConversationResumePostId(*channel, cursor, true).isEmpty());
        QCOMPARE(followingConversationResumePostId(*channel, cursor, false), cursor.firstUnreadPostId);
        cursor.firstUnreadPostId = QStringLiteral("root-first");
        QCOMPARE(followingConversationResumePostId(*channel, cursor, true), cursor.firstUnreadPostId);
        QVERIFY(followingConversationResumePostId(*channel, cursor, true, false, readRoots).isEmpty());
        cursor.firstUnreadPostId = QStringLiteral("not-cached");
        QVERIFY(followingConversationResumePostId(*channel, cursor, true).isEmpty());
        QVERIFY(followingConversationResumePostId(*channel, cursor, false, true).isEmpty());
        QCOMPARE(followingConversationResumePostId(*channel, cursor, false), cursor.firstUnreadPostId);
    }

    void crtReplyMentionDoesNotMakeParentDmUnread()
    {
        Server server;
        server.crtMentionFixture = true;
        QVERIFY(server.listen(QHostAddress::LocalHost));

        SingleAccountTestSession fixture(QStringLiteral("fixture-account"));
        auto& [accountManager, account, backendSession, backend] = fixture;
        backend.networkSession().setHost(serverBaseUrl(server));
        auto& storage = backend.getStorage();
        AccountTestSession::seedLoginUser(backend, QJsonObject {{"id", "user"}, {"username", "tester"}});
        storage.addUser(QJsonObject {{"id", "peer"}, {"username", "peer"}});
        auto* channel = storage.addGroupChannel(QJsonObject {
            {"id", "channel"}, {"type", "G"}, {"display_name", "Test DM"},
            {"total_msg_count", 5}, {"total_msg_count_root", 5},
            {"last_post_at", 1000}, {"last_root_post_at", 1000}
        });
        QVERIFY(channel);

        auto& sidebar = account.conversations();
        QSystemTrayIcon tray;
        MainWindow window(nullptr, tray);
        QVERIFY(attachSnapshotFixture(window, account));
        sidebar.retrieveChannelMemberships();
        QTRY_VERIFY(sidebar.usesRootUnreadCounts(*channel));
        QVERIFY(!sidebar.isChannelUnread(*channel));
        QVERIFY(!sidebar.hasUnreadMention(channel->id));

        // This is a real MainWindow notification callback, not just a
        // ChannelActivityTracker unit test. A mentioned reply must belong to
        // its CRT thread without contaminating the parent GM's root mentions.
        QJsonObject reply = post(101, 1);
        reply.insert("user_id", "peer");
        reply.insert("_mmqt_current_user_mentioned", true);
        BackendPost* replyPost = channel->addPost(reply);
        QVERIFY(replyPost);
        emit backend.onNewPost(*channel, *replyPost);
        QVERIFY(!sidebar.isChannelUnread(*channel));
        QVERIFY(!sidebar.hasUnreadMention(channel->id));

        // A genuinely mentioned root still marks the parent conversation.
        QJsonObject root = post(102);
        root.insert("user_id", "peer");
        root.insert("_mmqt_current_user_mentioned", true);
        BackendPost* rootPost = channel->addPost(root);
        QVERIFY(rootPost);
        emit backend.onNewPost(*channel, *rootPost);
        QVERIFY(sidebar.isChannelUnread(*channel));
        QVERIFY(sidebar.hasUnreadMention(channel->id));
    }

    void invalidCategorySnapshotKeepsCachedSidebar()
    {
        Server server;
        server.startupChannels = true;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        AccountManager manager;
        auto& account = AccountTestSession::createAccount(manager, QStringLiteral("sidebar-fixture"));
        auto session = AccountTestSession::create(account);
        session->networkSession().setHost(serverBaseUrl(server));
        auto& storage = session->getStorage();
        QVERIFY(AccountTestSession::seedLoginUser(*session, QJsonObject{{"id", "user"}, {"username", "tester"}}));
        auto* team = storage.addTeam(QJsonObject{{"id", "team"}, {"name", "team"}});
        QVERIFY(team);
        QVERIFY(storage.addGroupChannel(QJsonObject{{"id", "channel"}, {"type", "G"}}));
        auto& conversations = account.conversations();
        bool loaded = false;
        conversations.retrieveCategories(*team, [&](const SidebarTeamState&) { loaded = true; });
        QTRY_VERIFY(loaded);
        QVERIFY(conversations.teamState("team")->category("dm"));

        server.malformedCategorySnapshot = true;
        bool rejected = false;
        bool accepted = false;
        conversations.retrieveCategories(*team,
            [&](const SidebarTeamState&) { accepted = true; },
            [&] { rejected = true; });
        QTRY_VERIFY(rejected || accepted);
        QVERIFY(rejected);
        QVERIFY(!accepted);
        QVERIFY(conversations.teamState("team")->category("dm"));
    }

    void sidebarDropTransactionsDoNotDependOnAWidget()
    {
        Server server;
        server.startupChannels = true;
        server.sidebarMutationSnapshot = QJsonDocument::fromJson(R"({
            "categories":[
                {"id":"source","team_id":"team","type":"custom","sorting":"manual","channel_ids":["channel"]},
                {"id":"target","team_id":"team","type":"custom","sorting":"manual","channel_ids":["channel_other"]}
            ],"order":["source","target"]})").object();
        QVERIFY(server.listen(QHostAddress::LocalHost));
        SingleAccountTestSession fixture(QStringLiteral("sidebar-mutation"));
        auto& [manager, account, session, backend] = fixture;
        backend.networkSession().setHost(serverBaseUrl(server));
        auto& storage = backend.getStorage();
        QVERIFY(AccountTestSession::seedLoginUser(backend, QJsonObject{{"id", "user"}, {"username", "tester"}}));
        auto* team = storage.addTeam(QJsonObject{{"id", "team"}, {"name", "team"}});
        QVERIFY(team);
        QVERIFY(storage.addGroupChannel(QJsonObject{{"id", "channel"}, {"type", "G"}}));
        QVERIFY(storage.addGroupChannel(QJsonObject{{"id", "channel_other"}, {"type", "G"}}));
        auto& sidebar = account.conversations();
        bool loaded = false;
        sidebar.retrieveCategories(*team, [&](const SidebarTeamState&) { loaded = true; });
        QTRY_VERIFY(loaded);
        QSignalSpy changes(&sidebar, &ConversationsManager::categoriesChanged);

        QVERIFY(sidebar.moveChannelRelative("team", "source", "target",
                                            "channel", "channel_other", false, true));
        QCOMPARE(sidebar.teamState("team")->category("target")->channelIds,
                 (QStringList{"channel", "channel_other"}));
        QVERIFY(sidebar.teamState("team")->category("source")->channelIds.isEmpty());
        QTRY_COMPARE(server.sidebarMutations.size(), 1);
        QTRY_VERIFY(changes.size() >= 2); // optimistic state and verified GET
        const auto move = server.sidebarMutations.first().array();
        QCOMPARE(move.size(), 2);
        QCOMPARE(move.at(0).toObject().value("channel_ids").toArray().size(), 0);
        QCOMPARE(move.at(1).toObject().value("channel_ids").toArray(),
                 (QJsonArray{"channel", "channel_other"}));

        changes.clear();
        server.rejectNextSidebarMutation = true;
        QVERIFY(sidebar.moveChannelRelative("team", "target", "target",
                                            "channel", "channel_other", true, true));
        QCOMPARE(sidebar.teamState("team")->category("target")->channelIds,
                 (QStringList{"channel_other", "channel"}));
        QTRY_COMPARE(server.sidebarMutations.size(), 2);
        QTRY_VERIFY(changes.size() >= 3); // optimistic, immediate rollback, GET
        QCOMPARE(sidebar.teamState("team")->category("target")->channelIds,
                 (QStringList{"channel", "channel_other"}));

        changes.clear();
        QVERIFY(sidebar.moveCategoryRelative("team", "target", "source", false));
        QCOMPARE(sidebar.teamState("team")->order, (QStringList{"target", "source"}));
        QTRY_COMPARE(server.sidebarMutations.size(), 3);
        QTRY_VERIFY(changes.size() >= 2);
        QCOMPARE(server.sidebarMutations.last().array(), (QJsonArray{"target", "source"}));
        QCOMPARE(sidebar.teamState("team")->order, (QStringList{"target", "source"}));

        server.rejectNextSidebarMutation = true;
        sidebar.setCategoryCollapsed("team", "target", true);
        QVERIFY(sidebar.teamState("team")->category("target")->collapsed);
        QTRY_VERIFY(!sidebar.teamState("team")->category("target")->collapsed);
        QCOMPARE(server.sidebarMutations.size(), 4);
    }

    void categoryCollapseKeepsLatestToggleAfterEarlierFailure()
    {
        Server server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        SingleAccountTestSession fixture(QStringLiteral("sidebar-collapse"));
        fixture.backend.networkSession().setHost(serverBaseUrl(server));
        QVERIFY(AccountTestSession::seedLoginUser(fixture.backend, {{"id", "user"}, {"username", "tester"}}));
        auto& sidebar = fixture.account.conversations();
        SidebarCategory category;
        category.teamId = "team";
        category.id = "target";
        category.type = "custom";
        SidebarTeamState state;
        state.categories.insert(category.id, category);
        state.order << category.id;
        sidebar.applyLocalTeamState(category.teamId, state);
        server.sidebarMutationSnapshot = {{"categories", QJsonArray{category.toJson()}}};
        QSignalSpy changes(&sidebar, &ConversationsManager::categoriesChanged);

        // Both later clicks happen before the first response. Its failure
        // must not undo the final click even though the two values match.
        server.rejectNextSidebarMutation = true;
        sidebar.setCategoryCollapsed("team", "target", true);
        sidebar.setCategoryCollapsed("team", "target", false);
        sidebar.setCategoryCollapsed("team", "target", true);
        auto current = [&] { return sidebar.teamState("team")->category("target"); };
        current()->channelIds << "added";
        QTRY_COMPARE(server.sidebarMutations.size(), 2);
        const auto retry = server.sidebarMutations.last().object();
        QVERIFY(retry.value("collapsed").toBool());
        QCOMPARE(retry.value("channel_ids").toArray(), QJsonArray{"added"});
        QVERIFY(current()->collapsed);
        QCOMPARE(changes.count(), 3);

        // Reject the next expansion. Roll back to the successful collapse,
        // preserving a local edit made after the server received its PUT.
        current()->channelIds << "newer";
        server.rejectNextSidebarMutation = true;
        sidebar.setCategoryCollapsed("team", "target", false);
        QVERIFY(!current()->collapsed);
        QTRY_VERIFY(current()->collapsed);
        QCOMPARE(server.sidebarMutations.size(), 3);
        QCOMPARE(current()->channelIds, (QStringList{"added", "newer"}));
        QCOMPARE(changes.count(), 5);
    }

    void autoUnfollowChecksAllPagesAndRevalidatesBeforeDeletion()
    {
        auto* days = MLOptions::instance()->optionObject<int>(THREAD_AUTO_UNFOLLOW_DAYS, 0);
        const auto previous = days->value();
        const auto restore = qScopeGuard([&] { days->setValue(previous); });
        days->setValue(0);
        Server server;
        server.cleanupFixture = true;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        AccountManager manager;
        auto& account = AccountTestSession::createAccount(manager, QStringLiteral("cleanup"));
        auto session = AccountTestSession::create(account);
        session->networkSession().setHost(serverBaseUrl(server));
        QVERIFY(AccountTestSession::seedLoginUser(*session, QJsonObject{{"id", "user"}, {"username", "tester"}}));
        QVERIFY(session->getStorage().addTeam(QJsonObject{{"id", "team"}, {"name", "team"}}));
        emit session->onAllTeamChannelsPopulated();
        account.following().refreshThreads();
        QCOMPARE(server.cleanupPages, 0);
        days->setValue(30);
        // Explicitly following an old thread starts a new period.
        ThreadFollowService::instance(*session).applyServerFollowingState("team", rootId(106), true);
        const auto key = QStringLiteral("threadSubscriptions/") + session->networkSession().cachePartitionId("user");
        QTRY_VERIFY(MLOptions::instance()->value<QVariantMap>(key).contains("initialized"));
        QCOMPARE(server.cleanupPages, 2);
        const auto anchors = MLOptions::instance()->value<QVariantMap>(key);
        QVERIFY(anchors.value(rootId(102)).toLongLong() >= server.recent);
        QCOMPARE(anchors.value(rootId(103)).toLongLong(), server.recent);
        QCOMPARE(anchors.value(rootId(107)).toLongLong(), qint64(0));
        QCOMPARE(server.cleanupLookups.join(','), QStringList({rootId(101), rootId(104), rootId(105)}).join(','));
        // 101 has an old own reply and newer unread replies from others.
        // 102 has no own post, 103 has a recent one, 104 changed during verification.
        // 105 is our old root, 106 was just followed and 107 has a stale history response.
        QCOMPARE(server.cleanupDeletes.join(','), QStringList({rootId(101), rootId(105)}).join(','));

        // Turning off the option while the recheck is in flight cancels the batch.
        server.onCleanupLookup = [days] { days->setValue(0); };
        days->setValue(60);
        QTRY_COMPARE(server.cleanupLookups.size(), 4);
        QTest::qWait(350);
        QCOMPARE(server.cleanupDeletes.size(), 2);
        QCOMPARE(server.cleanupLookups.size(), 4);
    }

    void summaryMissingReplyTime_data()
    {
        QTest::addColumn<QString>("type");
        QTest::addColumn<QString>("name");
        QTest::addColumn<bool>("resident");
        QTest::newRow("personal") << QString("D") << QStringLiteral("user__user") << false;
        QTest::newRow("direct") << QString("D") << QStringLiteral("peer__user") << false;
        QTest::newRow("resident") << QString("D") << QStringLiteral("peer__user") << true;
        QTest::newRow("public") << QString("O") << QStringLiteral("channel-a") << false;
        QTest::newRow("private") << QString("P") << QStringLiteral("channel-b") << false;
        QTest::newRow("group") << QString("G") << QStringLiteral("group-a") << false;
        QTest::newRow("public-resident") << QString("O") << QStringLiteral("channel-c") << true;
    }

    void summaryMissingReplyTime()
    {
        QFETCH(QString, type);
        QFETCH(QString, name);
        QFETCH(bool, resident);
        Server server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        SingleAccountTestSession fixture(QStringLiteral("direct-summary"));
        auto& backend = fixture.backend;
        backend.networkSession().setHost(serverBaseUrl(server));
        auto& storage = backend.getStorage();
        QVERIFY(AccountTestSession::seedLoginUser(backend, {{"id", "user"}, {"username", "user-a"}}));
        QVERIFY(storage.addUser({{"id", "peer"}, {"username", "user-b"}}));
        BackendChannel* channel = nullptr;
        QJsonObject json{{"id", "channel"}, {"type", type}, {"name", name}};
        if (type == "D") channel = storage.addDirectChannel(json);
        else if (type == "G") channel = storage.addGroupChannel(json);
        else {
            auto* team = storage.addTeam({{"id", "team"}, {"name", "team"}});
            QVERIFY(team);
            json.insert("team_id", "team");
            channel = storage.addTeamChannel(*team, json);
        }
        QVERIFY(channel);
        auto body = post(101);
        if (type == "P") body.insert("last_reply_at", 0);
        else body.remove("last_reply_at");
        auto* root = channel->addPost(body);
        QVERIFY(root);
        if (resident) {
            for (int i = 1; i <= 3; ++i) {
                const auto reply = post(101, i);
                channel->mergePostContext({replyId(101, i)}, {{replyId(101, i), reply}});
            }
        }
        auto* options = MLOptions::instance();
        const bool oldTime = options->value<bool>(SHOW_LAST_REPLY_TIME, false);
        const bool oldFormat = options->value<bool>(THREAD_RELATIVE_TIMESTAMPS, true);
        const auto restore = qScopeGuard([&] {
            options->setValue(SHOW_LAST_REPLY_TIME, oldTime);
            options->setValue(THREAD_RELATIVE_TIMESTAMPS, oldFormat);
        });
        options->setValue(SHOW_LAST_REPLY_TIME, false);
        options->setValue(THREAD_RELATIVE_TIMESTAMPS, false);
        ChatArea area(&fixture.account, *channel, {}, false);
        PostWidget widget(fixture.account, *root, nullptr, &area);
        widget.resize(480, 240);
        widget.show();
        QTest::qWait(200);
        QVERIFY(server.threadLookups.isEmpty());
        options->setValue(SHOW_LAST_REPLY_TIME, true);
        const auto expected = post(101, 3).value("create_at").toVariant().toULongLong();
        QTRY_COMPARE(root->last_reply_at, expected);
        auto* label = widget.findChild<QLabel*>("threadLastReplyTime");
        QVERIFY(label && label->isVisible());
        QCOMPARE(label->text(), PostTimestampPresentation::absoluteTime(expected));
        QCOMPARE(server.returnedReplies, resident ? 0 : 1);
        QCOMPARE(server.threadLookups.size(), resident ? 0 : 1);
        QCOMPARE(channel->postIdToPost.size(), resident ? 4 : 1);
        channel->mergePostContext({rootId(101)}, {{rootId(101), body}});
        QCOMPARE(root->last_reply_at, expected);

        if (type == "O" && !resident) {
            // No usable tail. Repaints alone must not cause a retry loop.
            server.replyCount = 0;
            root->last_reply_at = 0;
            emit channel->onThreadSummaryChanged(*root);
            QTRY_COMPARE(server.threadLookups.size(), 2);
            widget.update();
            QTest::qWait(250);
            QCOMPARE(server.threadLookups.size(), 2);
            QCOMPARE(root->last_reply_at, uint64_t(0));

            // A newer live reply wins over the delayed recovery response.
            server.replyCount = 3;
            server.delayMs = 200;
            emit backend.onRealtimeRecovered();
            QTRY_COMPARE(server.threadLookups.size(), 3);
            QVERIFY(channel->addPost(post(101, 4)));
            QTest::qWait(300);
            QCOMPARE(root->last_reply_at, expected + 1);
            QVERIFY(label->isVisible());
        }
    }

    void floatingBellTogglesAndMatchesContextMenu()
    {
        Server server;
        server.threadSnapshotFixture = true;
        server.emptyThreadSnapshot = true;
        server.delayMs = 100;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        SingleAccountTestSession fixture(QStringLiteral("floating-bell-command"));
        auto& backend = fixture.backend;
        backend.networkSession().setHost(serverBaseUrl(server));
        auto& storage = backend.getStorage();
        QVERIFY(AccountTestSession::seedLoginUser(backend, {{"id", "user"}, {"username", "user-a"}}));
        QVERIFY(storage.addTeam({{"id", "team"}, {"name", "team"}}));
        auto* channel = storage.addGroupChannel({{"id", "channel"}, {"type", "G"}});
        QVERIFY(channel);
        auto body = post(101);
        body.remove("reply_count");
        body.remove("last_reply_at");
        auto* root = channel->addPost(body);
        QVERIFY(root);
        ChatArea area(&fixture.account, *channel, QStringLiteral("team"), false);
        PostWidget widget(fixture.account, *root, nullptr, &area);
        QVERIFY(!widget.findChild<QPushButton*>("threadSummaryFollowButton"));
        auto* bell = widget.findChild<QPushButton*>("postThreadFollowButton");
        QVERIFY(bell);
        QPushButton* more = nullptr;
        for (auto* button : widget.findChildren<QPushButton*>())
            if (button->toolTip() == QStringLiteral("More actions"))
                more = button;
        QVERIFY(more);
        widget.resize(480, 240);
        widget.show();
        widget.setHovered(true, true);
        QTest::qWait(150);
        QCOMPARE(server.membershipRequests, 0);
        QVERIFY(bell->isEnabled());

        // An unknown root must be queried only after the click, then toggled.
        bell->click();
        QVERIFY(!bell->isEnabled());
        QVERIFY(!QApplication::activePopupWidget());
        bell->click(); // Disabled while the membership request is in flight.
        QTRY_COMPARE(server.membershipRequests, 1);
        QTRY_VERIFY(bell->isEnabled());
        QCOMPARE(server.followMutations, QList<QByteArray>{"PUT"});
        QCOMPARE(bell->property(ThemeIconResourceProperty).toString(), QStringLiteral(":/icons/bell-filled"));
        QCOMPARE(bell->toolTip(), QStringLiteral("Unfollow thread"));

        const auto menuLabel = [&] {
            QString label;
            QTimer inspect;
            inspect.setSingleShot(true);
            connect(&inspect, &QTimer::timeout, &widget, [&] {
                for (auto* menu : widget.findChildren<QMenu*>()) {
                    if (auto* action = menu->findChild<QAction*>("postThreadFollowAction"))
                        label = action->text();
                    if (menu->isVisible())
                        menu->close();
                }
            });
            inspect.start(0);
            more->click();
            return label;
        };
        QCOMPARE(menuLabel(), bell->toolTip() + QStringLiteral("\tF"));
        bell->click();
        QVERIFY(!bell->isEnabled());
        QVERIFY(!QApplication::activePopupWidget());
        QTRY_VERIFY(bell->isEnabled());
        QCOMPARE(server.followMutations, (QList<QByteArray>{"PUT", "DELETE"}));
        QCOMPARE(bell->property(ThemeIconResourceProperty).toString(), QStringLiteral(":/icons/bell"));
        QCOMPARE(bell->toolTip(), QStringLiteral("Follow thread"));
        QCOMPARE(menuLabel(), bell->toolTip() + QStringLiteral("\tF"));
        QCOMPARE(server.membershipRequests, 1);

        // An unknown membership after recovery cannot mutate on lookup failure.
        auto& service = ThreadFollowService::instance(backend);
        emit backend.onRealtimeRecovered();
        server.threadMembershipStatus = 500;
        bool completed = false;
        bool succeeded = true;
        // Exercise failure without opening the widget's error dialog.
        service.toggleFollowing("team", root->id, [&](bool success) {
            succeeded = success;
            completed = true;
        });
        QTRY_VERIFY(completed);
        QVERIFY(!succeeded);
        QCOMPARE(server.followMutations, (QList<QByteArray>{"PUT", "DELETE"}));
    }

    void followedRootRestoresHeaderAndUsesBubbleCorner()
    {
        auto* theme = MLOptions::instance()->optionObject<QString>(
            CHAT_THEME, QString::fromLatin1(CHAT_THEME_DEFAULT));
        const auto previous = theme->value();
        const auto restore = qScopeGuard([&] { theme->setValue(previous); });
        theme->setValue(QStringLiteral("modern"));
        Server server;
        server.threadSnapshotFixture = true;
        server.emptyThreadSnapshot = true;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        SingleAccountTestSession fixture(QStringLiteral("summary-bell"));
        auto& backend = fixture.backend;
        backend.networkSession().setHost(serverBaseUrl(server));
        auto& storage = backend.getStorage();
        QVERIFY(AccountTestSession::seedLoginUser(backend, {{"id", "user"}, {"username", "user-a"}}));
        QVERIFY(storage.addTeam({{"id", "team"}, {"name", "team"}}));
        auto* channel = storage.addGroupChannel({{"id", "channel"}, {"type", "G"}});
        QVERIFY(channel);
        auto payload = post(101);
        payload.insert("message", "An example message wider than its timestamp and author header.");
        auto* root = channel->addPost(payload);
        QVERIFY(root);
        ChatArea area(&fixture.account, *channel, QStringLiteral("team"), false);
        PostWidget widget(fixture.account, *root, nullptr, &area);
        widget.setAuthorRunContinuation(true);
        widget.resize(480, 240);
        widget.show();
        auto* bell = widget.findChild<QPushButton*>("postThreadFollowButton");
        QVERIFY(bell);
        auto& service = ThreadFollowService::instance(backend);
        QTRY_VERIFY(service.cachedFollowing(root->id).has_value());
        QCOMPARE(server.membershipRequests, 1);
        QVERIFY(widget.authorRunContinuation());
        QVERIFY(!widget.findChild<QLabel*>("postFollowIndicator"));
        bell->click();
        QTRY_VERIFY(!widget.authorRunContinuation());
        auto* indicator = widget.findChild<QLabel*>("postFollowIndicator");
        auto* time = widget.findChild<QLabel*>("time");
        QVERIFY(time && time->isVisible() && indicator && indicator->isVisible());
        QTRY_VERIFY(indicator->x() > time->geometry().right());
        auto* fontOption = MLOptions::instance()->optionObject<QString>(
            CHAT_FONT, QApplication::font().toString());
        const auto oldFont = fontOption->value();
        const auto restoreFont = qScopeGuard([&] { fontOption->setValue(oldFont); });
        for (int points : {16, 11, 8}) {
            auto font = QApplication::font();
            font.setPointSize(points);
            fontOption->setValue(font.toString());
            const auto metrics = time->fontMetrics();
            const auto digits = metrics.tightBoundingRect(QStringLiteral("0123456789"));
            const auto aligned = [&] {
                const qreal baseline = time->y() + (time->height() - metrics.height()) / 2.0
                    + metrics.ascent();
                const qreal digitCentre = baseline + QRectF(digits).center().y();
                const qreal bellCentre = indicator->y() + QRectF(indicator->contentsRect()).center().y();
                return qAbs(bellCentre - digitCentre) <= 0.5;
            };
            QTRY_VERIFY(aligned());
        }
        theme->setValue(QStringLiteral("bubble"));
        QCOMPARE(indicator->contentsRect(), indicator->rect());
        auto* body = indicator->parentWidget();
        const int inset = body->layout()->contentsMargins().top();
        QTRY_COMPARE(indicator->y(), inset);
        QTRY_COMPARE(body->width() - indicator->geometry().right() - 1, inset);
        auto* followOption = MLOptions::instance()->optionObject<bool>(SHOW_THREAD_FOLLOW_ICON, true);
        const auto savedFollow = followOption->value();
        const auto restoreFollow = qScopeGuard([&] { followOption->setValue(savedFollow); });
        const auto withBell = body->maximumWidth();
        followOption->setValue(false);
        QTRY_VERIFY(indicator->isHidden());
        QCOMPARE(body->maximumWidth(), withBell);
        followOption->setValue(true);
        QTRY_VERIFY(indicator->isVisible());
        QCOMPARE(body->maximumWidth(), withBell);
        theme->setValue(QStringLiteral("modern"));
        QTRY_VERIFY(indicator->x() > time->geometry().right());
        QTimer::singleShot(0, &widget, [&widget] {
            for (auto* menu : widget.findChildren<QMenu*>()) {
                if (!menu->isVisible()) continue;
                QTest::keyClick(menu, Qt::Key_F, Qt::ShiftModifier);
                menu->close();
            }
        });
        widget.openHintMenu(widget.mapToGlobal(widget.rect().center()));
        QTRY_VERIFY(widget.authorRunContinuation());
        QVERIFY(indicator->isHidden());
        QCOMPARE(server.followMutations, (QList<QByteArray>{"PUT", "DELETE"}));
        QCOMPARE(server.membershipRequests, 1);
    }

    void unreadReplyCountDoesNotRequireVisibleBell()
    {
        auto* option = MLOptions::instance()->optionObject<bool>(SHOW_THREAD_FOLLOW_ICON, true);
        const auto previous = option->value();
        const auto restore = qScopeGuard([&] { option->setValue(previous); });
        option->setValue(false);
        Server server;
        server.threadSnapshotFixture = true;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        SingleAccountTestSession fixture(QStringLiteral("hidden-summary-bell"));
        auto& backend = fixture.backend;
        backend.networkSession().setHost(serverBaseUrl(server));
        auto& storage = backend.getStorage();
        QVERIFY(AccountTestSession::seedLoginUser(backend, {{"id", "user"}, {"username", "user-a"}}));
        QVERIFY(storage.addTeam({{"id", "team"}, {"name", "team"}}));
        auto* channel = storage.addGroupChannel({{"id", "channel"}, {"type", "G"}});
        QVERIFY(channel);
        auto* root = channel->addPost(post(101));
        QVERIFY(root);
        ChatArea area(&fixture.account, *channel, QStringLiteral("team"), false);
        PostWidget widget(fixture.account, *root, nullptr, &area);
        auto* count = widget.findChild<QLabel*>("threadSummaryCount");
        QVERIFY(count);
        emit backend.onAllTeamChannelsPopulated();
        fixture.account.following().refreshThreads();
        QTRY_VERIFY(count->font().bold());
        QVERIFY(!widget.findChild<QLabel*>("postFollowIndicator"));
        server.emptyThreadSnapshot = true;
        fixture.account.following().refreshThreads();
        QTRY_VERIFY(!count->font().bold());
        QCOMPARE(server.membershipRequests, 0);
    }

    void channelTreeHistoryRequiresStableVisibleDemand()
    {
        Server server;
        server.threadSnapshotFixture = server.pagedThreads = true;
        server.pageTime = QDateTime::currentMSecsSinceEpoch() - 1000;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        SingleAccountTestSession fixture(QStringLiteral("tree-history"));
        auto& account = fixture.account;
        auto& session = fixture.backend;
        session.networkSession().setHost(serverBaseUrl(server));
        QVERIFY(AccountTestSession::seedLoginUser(session, {{"id", "user-a"}, {"username", "user-a"}}));
        auto& storage = session.getStorage();
        QVERIFY(storage.addTeam({{"id", "team-a"}, {"name", "team-a"}}));
        QVERIFY(storage.addGroupChannel({{"id", "channel"}, {"type", "G"}}));
        auto& model = account.following();
        ChannelTree tree;
        QVERIFY(tree.registerAccount(account));
        auto* team = tree.appendNode();
        team->setData(SidebarItem::KindRole, SidebarItem::Team);
        team->setData(SidebarItem::AccountIdRole, account.id());
        team->setData(SidebarItem::IdRole, "team-a");
        tree.show();
        // Let the normal catalog timer issue the initial Following + Unread
        // pair. Calling refreshThreads() here would leave that timer armed.
        emit session.onAllTeamChannelsPopulated();
        QTRY_VERIFY(model.findEntry("channel", rootId(125)));
        QList<QUrl> snapshot;
        for (const auto& url : std::as_const(server.observedRequests))
            if (url.path().contains("/threads")) snapshot.append(url);
        QCOMPARE(snapshot.size(), 2);
        QVERIFY(!QUrlQuery(snapshot.first()).hasQueryItem("unread"));
        QCOMPARE(QUrlQuery(snapshot.last()).queryItemValue("unread"), QStringLiteral("true"));
        const auto startupCount = server.observedRequests.size();
        const auto checkHidden = [&](int number) {
            const auto count = server.observedRequests.size();
            const auto id = rootId(number);
            const auto* entry = model.findEntry("channel", id);
            QVERIFY(entry);
            const QString message = entry->message;
            auto edited = post(number);
            edited.insert("message", "Edited root");
            emit session.serverPostEdited("channel", edited);
            emit session.serverRootDeleted(id);
            tree.hide();
            tree.show();
            // Outlast both the 300 ms snapshot and 400 ms history timers.
            QTest::qWait(500);
            QCOMPARE(server.observedRequests.size(), count);
            QVERIFY(model.findEntry("channel", id));
            QCOMPARE(model.findEntry("channel", id)->message, message);
            QVERIFY(model.threadIndexes("channel").isEmpty());
            QVERIFY(model.historyIds("channel").isEmpty());
            QVERIFY(model.treeHistory().isEmpty());
        };
        checkHidden(125);
        tree.setThreadFilter(1, false);
        tree.setThreadFilter(2, false);
        QTest::qWait(450);
        QVERIFY(server.olderRequests.isEmpty());
        tree.setThreadFilter(1, true);
        QTest::qWait(450);
        QCOMPARE(server.observedRequests.size(), startupCount);
        tree.setThreadFilter(1, false);
        QTRY_VERIFY(model.treeHistory().contains(rootId(100)));
        QCOMPARE(server.olderRequests.size(), 1);
        QVERIFY(model.olderThreads().isEmpty());
        model.loadOlderThreads();
        QTRY_VERIFY(model.olderThreads().contains(rootId(100)));
        QCOMPARE(server.olderRequests.size(), 1);
        model.clearOlderThreads();
        QVERIFY(model.treeHistory().contains(rootId(100)));
        tree.hide();
        tree.show();
        QTest::qWait(450);
        QCOMPARE(server.olderRequests.size(), 1);
        QCOMPARE(server.observedRequests.size(), startupCount + 1);

        // Hide while an ordinary snapshot is in flight. Deletion must win
        // against the stale response without arming a trailing refresh.
        model.refreshThreads();
        emit session.serverRootDeleted(rootId(123));
        QVERIFY(!model.findEntry("channel", rootId(123)));
        tree.setThreadFilter(0, false);
        QTRY_COMPARE(server.observedRequests.size(), startupCount + 3);
        checkHidden(124);
        QCOMPARE(server.observedRequests.mid(startupCount + 1), snapshot);
        QVERIFY(!model.findEntry("channel", rootId(123)));

        // A follow outside the recent page still refreshes Activity, but
        // hidden Channels must not resolve the root or request more history.
        ThreadFollowService::instance(session).applyServerFollowingState("team-a", rootId(99), true);
        QTRY_COMPARE(server.observedRequests.size(), startupCount + 5);
        QTest::qWait(500);
        QCOMPARE(server.observedRequests.mid(startupCount + 3), snapshot);
        QVERIFY(model.treeHistory().isEmpty());
    }

    void historyFailuresAreAccountLocal()
    {
        Server first, second;
        first.failHistoryPage = true;
        first.threadSnapshotFixture = second.threadSnapshotFixture = true;
        first.pagedThreads = second.pagedThreads = true;
        QVERIFY(first.listen(QHostAddress::LocalHost));
        QVERIFY(second.listen(QHostAddress::LocalHost));
        SingleAccountTestSession a(QStringLiteral("history-a")), b(QStringLiteral("history-b"));
        const auto prepare = [](SingleAccountTestSession& fixture, Server& server) {
            auto& backend = fixture.backend;
            backend.networkSession().setHost(serverBaseUrl(server));
            QVERIFY(AccountTestSession::seedLoginUser(backend, {{"id", "user-a"}, {"username", "user-a"}}));
            QVERIFY(backend.getStorage().addTeam({{"id", "team-a"}, {"name", "team-a"}}));
            QVERIFY(backend.getStorage().addGroupChannel({{"id", "channel"}, {"type", "G"}}));
            emit backend.onAllTeamChannelsPopulated();
            fixture.account.following().refreshThreads();
        };
        prepare(a, first);
        prepare(b, second);
        auto& failedModel = a.account.following();
        auto& workingModel = b.account.following();
        QTRY_VERIFY(failedModel.findEntry("channel", rootId(125)));
        QTRY_VERIFY(workingModel.findEntry("channel", rootId(125)));
        const quint64 since = 1000000000000ULL;
        failedModel.setThreadTreeEnabled(true);
        workingModel.setThreadTreeEnabled(true);
        failedModel.requestTreeHistory({"team-a"}, since);
        QTRY_VERIFY(failedModel.treeHistoryFailed());
        workingModel.requestTreeHistory({"team-a"}, since);
        QTRY_VERIFY(workingModel.treeHistory().contains(rootId(100)));
        QVERIFY(!workingModel.treeHistoryFailed());
        first.failHistoryPage = false;
        failedModel.requestTreeHistory({}, since);
        failedModel.requestTreeHistory({"team-a"}, since);
        QTRY_VERIFY(failedModel.treeHistory().contains(rootId(100)));
        QCOMPARE(first.olderRequests.size(), 2);
        QCOMPARE(second.olderRequests.size(), 1);
    }

    void sharedThreadHistory_data()
    {
        QTest::addColumn<bool>("treeFirst");
        QTest::addColumn<bool>("hideDuringRead");
        QTest::newRow("activity-before-tree") << false << false;
        QTest::newRow("concurrent-tree-and-activity") << true << false;
        QTest::newRow("hide-during-shared-read") << true << true;
    }

    void sharedThreadHistory()
    {
        QFETCH(bool, treeFirst);
        QFETCH(bool, hideDuringRead);
        Server server;
        server.threadSnapshotFixture = server.pagedThreads = true;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        SingleAccountTestSession fixture(QStringLiteral("history"));
        auto& backend = fixture.backend;
        backend.networkSession().setHost(serverBaseUrl(server));
        QVERIFY(AccountTestSession::seedLoginUser(backend, {{"id", "user-a"}, {"username", "user-a"}}));
        QVERIFY(backend.getStorage().addTeam({{"id", "team-a"}, {"name", "team-a"}}));
        QVERIFY(backend.getStorage().addGroupChannel({{"id", "channel"}, {"type", "G"}}));
        auto& model = fixture.account.following();
        emit backend.onAllTeamChannelsPopulated();
        model.refreshThreads();
        QTRY_VERIFY(model.findEntry("channel", rootId(125)));
        const quint64 since = 1000000040000ULL;
        model.setThreadTreeEnabled(true);
        if (treeFirst) model.requestTreeHistory({"team-a"}, since);
        model.loadOlderThreads();
        if (hideDuringRead) model.setThreadTreeEnabled(false);
        QTRY_VERIFY(model.olderThreads().contains(rootId(100)));
        if (hideDuringRead) {
            QCOMPARE(server.olderRequests.size(), 1);
            QVERIFY(model.treeHistory().isEmpty());
            return;
        }
        if (!treeFirst) model.requestTreeHistory({"team-a"}, since);
        QTRY_VERIFY(model.historyIds("channel").contains(rootId(100)));
        QCOMPARE(server.olderRequests.size(), 1);
        model.clearOlderThreads();
        QVERIFY(model.olderThreads().isEmpty());
        QSet<QString> removed;
        QObject observer;
        connect(&model, &FollowingModel::treeHistoryChanged, &observer,
                [&](const QSet<QString>& channels, bool) { removed.unite(channels); });
        if (treeFirst) {
            // Frequent updates must not postpone expiry indefinitely.
            for (quint64 delta : {20000ULL, 40000ULL, 60001ULL})
                model.requestTreeHistory({"team-a"}, since + delta);
            QVERIFY(model.historyIds("channel").contains(rootId(101)));
        } else {
            // Recovery ends on the recent page with no continuation to notify the view.
            server.pagedThreads = false;
            server.emptyThreadSnapshot = true;
            emit backend.onRealtimeRecovered();
            model.refreshThreads();
            QTRY_VERIFY(!model.findEntry("channel", rootId(125)));
            model.requestTreeHistory({"team-a"}, since);
        }
        QVERIFY(!model.treeHistory().contains(rootId(100)));
        QVERIFY(!model.historyIds("channel").contains(rootId(100)));
        QVERIFY(removed.contains("channel"));
    }

    void activityPagesAreTemporary()
    {
        Server server;
        server.threadSnapshotFixture = true;
        server.pagedThreads = true;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        AccountManager manager;
        auto& account = AccountTestSession::createAccount(manager, QStringLiteral("snapshot"));
        auto session = AccountTestSession::create(account);
        session->networkSession().setHost(serverBaseUrl(server));
        auto& storage = session->getStorage();
        QVERIFY(AccountTestSession::seedLoginUser(*session, QJsonObject{{"id", "user"}, {"username", "tester"}}));
        QVERIFY(storage.addTeam(QJsonObject{{"id", "team"}, {"name", "team"}}));
        QVERIFY(storage.addGroupChannel(QJsonObject{{"id", "channel"}, {"type", "G"}}));

        auto& model = account.following();
        emit session->onAllTeamChannelsPopulated();
        model.refreshThreads();
        QTRY_VERIFY(model.findEntry("channel", rootId(101))
                    && model.findEntry("channel", rootId(101))->unreadReplies == 2);

        QVERIFY(server.olderRequests.isEmpty());
        model.loadOlderThreads();
        model.loadOlderThreads();
        QTRY_VERIFY(model.olderThreads().contains(rootId(100)));
        QCOMPARE(server.olderRequests, QStringList{rootId(101)});
        QVERIFY(!model.findEntry("channel", rootId(100)));
        QCOMPARE(model.findEntry("channel", rootId(101))->unreadReplies, 2);
        model.clearOlderThreads();
        QVERIFY(model.olderThreads().isEmpty());

        model.loadOlderThreads();
        model.clearOlderThreads();
        QTRY_COMPARE(server.olderRequests.size(), 2);
        model.loadOlderThreads();
        QTRY_VERIFY(model.olderThreads().contains(rootId(100)));
        QCOMPARE(server.olderRequests.size(), 3);
        model.clearOlderThreads();
        model.setThreadTreeEnabled(true);
        model.requestTreeHistory({"team"}, 1000000000000ULL);
        QTRY_VERIFY(model.treeHistory().contains(rootId(100)));
        const QUrlQuery query(server.lastOlderRequest);
        QCOMPARE(query.queryItemValue("per_page"), QString("100"));
        QCOMPARE(query.queryItemValue("extended"), QString("false"));
        QCOMPARE(query.queryItemValue("since"), QString("1000000000000"));
        QVERIFY(model.olderThreads().isEmpty());
        QVERIFY(!model.findEntry("channel", rootId(100)));
        model.requestTreeHistory({"team"}, 1000000000000ULL);
        QCOMPARE(server.olderRequests.size(), 4);
        QMenu historyMenu;
        ConversationActionsMenu::populate(historyMenu, account, "channel", "team", nullptr, rootId(100));
        auto* historyAction = historyMenu.findChild<QAction*>("unfollowThread");
        QVERIFY(historyAction && historyAction->isEnabled());
        ThreadFollowService::instance(*session).applyServerFollowingState("team", rootId(100), false);
        QVERIFY(!historyAction->isEnabled());
        QVERIFY(model.olderThreads().isEmpty());
        QVERIFY(!model.treeHistory().contains(rootId(100)));

        QMenu menu;
        ConversationActionsMenu::populate(menu, account, "channel", "team", nullptr, rootId(101));
        auto* unfollow = menu.findChild<QAction*>("unfollowThread");
        QVERIFY(unfollow && unfollow->isEnabled());
        model.markPostUnread("channel", rootId(101), "reply-a", QDateTime::currentMSecsSinceEpoch());
        const auto lookups = server.membershipRequests;
        unfollow->trigger();
        QVERIFY(!unfollow->isEnabled());
        QTRY_COMPARE(server.followMutations, QList<QByteArray>{"DELETE"});
        QTRY_VERIFY(!ThreadFollowService::instance(*session).followUpdatePending(rootId(101)));
        QVERIFY(!unfollow->isEnabled());
        QCOMPARE(server.membershipRequests, lookups);
        QVERIFY(model.manuallyUnread("channel", rootId(101)));
        QMenu after;
        ConversationActionsMenu::populate(after, account, "channel", "team", nullptr, rootId(101));
        QVERIFY(!after.findChild<QAction*>("unfollowThread"));
    }

    void failedThreadSnapshotDoesNotDiscardUnreadState()
    {
        Server server;
        server.threadSnapshotFixture = true;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        AccountManager manager;
        auto& account = AccountTestSession::createAccount(manager, QStringLiteral("snapshot"));
        auto session = AccountTestSession::create(account);
        session->networkSession().setHost(serverBaseUrl(server));
        auto& storage = session->getStorage();
        QVERIFY(AccountTestSession::seedLoginUser(*session, QJsonObject{{"id", "user"}, {"username", "tester"}}));
        QVERIFY(storage.addTeam(QJsonObject{{"id", "team"}, {"name", "team"}}));
        QVERIFY(storage.addGroupChannel(QJsonObject{{"id", "channel"}, {"type", "G"}}));

        auto& model = account.following();
        emit session->onAllTeamChannelsPopulated();
        model.refreshThreads();
        QTRY_VERIFY(model.findEntry("channel", rootId(101))
                    && model.findEntry("channel", rootId(101))->unreadReplies == 2);

        server.failUnreadThreadSnapshot = true;
        // The protocol callback must distinguish an incomplete snapshot from
        // a successful empty response, even after its followed page succeeded.
        bool completed = false;
        bool succeeded = true;
        ThreadFollowService::instance(*session).queryFollowingThreads(
            [&](bool success, QVector<ThreadFollowService::ThreadSummary>) {
                succeeded = success;
                completed = true;
            });
        model.refreshThreads();
        QTRY_VERIFY(completed);
        QVERIFY(!succeeded);
        QTest::qWait(100);
        const auto* retained = model.findEntry("channel", rootId(101));
        QVERIFY(retained);
        QCOMPARE(retained->unreadReplies, 2);

        server.failUnreadThreadSnapshot = false;
        server.emptyThreadSnapshot = true;
        model.refreshThreads();
        QTRY_VERIFY(!model.findEntry("channel", rootId(101)));

        ThreadFollowModel header;
        ThreadFollowModel postMenu;
        server.threadMembershipStatus = 500;
        header.bind(session.get(), "team", rootId(101));
        QTRY_VERIFY(!header.loading());
        QVERIFY(!header.known() && !header.canToggle());

        server.threadMembershipStatus = 404;
        header.bind(session.get(), "team", rootId(101));
        postMenu.bind(session.get(), "team", rootId(101));
        QTRY_VERIFY(header.canToggle() && postMenu.canToggle());
        QVERIFY(!header.following() && !postMenu.following());
        QCOMPARE(server.membershipRequests, 2); // Failed lookup, then one shared retry.

        postMenu.toggle();
        QVERIFY(!header.canToggle() && !postMenu.canToggle());
        header.toggle();
        QTRY_VERIFY(header.canToggle() && postMenu.canToggle());
        QCOMPARE(server.followMutations, QList<QByteArray>{"PUT"});
        QVERIFY(header.following() && postMenu.following());

        QSignalSpy rejected(&postMenu, &ThreadFollowModel::failed);
        server.rejectFollowMutation = true;
        postMenu.toggle();
        QTRY_COMPARE(rejected.size(), 1);
        QVERIFY(header.canToggle() && postMenu.canToggle());
        QVERIFY(header.following() && postMenu.following());

        server.rejectFollowMutation = false;
        header.toggle();
        QTRY_VERIFY(header.canToggle() && postMenu.canToggle());
        QVERIFY(!header.following() && !postMenu.following());
        QCOMPARE(server.followMutations, (QList<QByteArray>{"PUT", "DELETE", "DELETE"}));
        auto& followService = ThreadFollowService::instance(*session);
        QSignalSpy transitions(&followService, &ThreadFollowService::subscriptionChanged);
        QSignalSpy invalidations(&followService, &ThreadFollowService::followingChanged);
        ThreadFollowService::ThreadSummary row;
        row.id = rootId(101);
        followService.acceptFollowingSnapshot({row});
        QVERIFY(header.following() && postMenu.following());
        QCOMPARE(transitions.size(), 0);
        QCOMPARE(invalidations.size(), 0);

        // A DM/GM event without a team invalidates both the snapshot and open controls.
        followService.applyServerFollowingState({}, row.id, false);
        QVERIFY(!header.following() && !postMenu.following());
        ThreadFollowModel reopened;
        reopened.bind(session.get(), "team", row.id);
        QVERIFY(reopened.known() && !reopened.following());
        QCOMPARE(server.membershipRequests, 2);

        // The GET started after an own reply must not undo a newer unfollow.
        server.threadMembershipStatus = 200;
        server.delayMs = 100;
        followService.refreshFollowing("team", row.id);
        QTRY_COMPARE(server.membershipRequests, 3);
        followService.applyServerFollowingState("team", row.id, false);
        QTest::qWait(250);
        QVERIFY(!header.following() && !postMenu.following() && !reopened.following());
        QCOMPARE(transitions.size(), 2);
        QCOMPARE(invalidations.size(), 2);
        header.clear();
        followService.applyServerFollowingState("team", rootId(101), true);
        QVERIFY(!header.canToggle() && !header.following());
    }

    void threadTabAttentionIsIndependentFromParentChannel()
    {
        Server server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        SingleAccountTestSession fixture(QStringLiteral("fixture-account"));
        auto& [accountManager, account, backendSession, backend] = fixture;
        backend.networkSession().setHost(serverBaseUrl(server));
        auto& storage = backend.getStorage();
        AccountTestSession::seedLoginUser(backend, QJsonObject {{"id", "user"}, {"username", "tester"}});
        auto* team = storage.addTeam(QJsonObject {{"id", "team"}, {"name", "team"}});
        auto* channel = storage.addGroupChannel(QJsonObject {{"id", "channel"}, {"type", "G"},
                                                            {"display_name", "Test chat"}});
        auto* root = channel->addPost(post(101));
        auto* sibling = channel->addPost(post(102));
        auto& model = account.following();
        model.markPostUnread(channel->id, root->id, root->id, root->create_at);
        model.observeReadThrough(channel->id, root->id, *root, true);
        model.markThreadRead(team->id, root->id);
        QVERIFY(!model.findEntry(channel->id, root->id)->requiresAttention());
        model.markPostUnread(channel->id, sibling->id, sibling->id, sibling->create_at);

        auto& sidebar = account.conversations();
        QSystemTrayIcon tray;
        MainWindow window(nullptr, tray);
        QVERIFY(attachSnapshotFixture(window, account));
        window.findChild<ChannelTree*>(QStringLiteral("channelList"))->addTeam(backend, *team);
        NavigationUiController::instance(window);
        sidebar.setChannelMentioned(channel->id, true);
        auto& navigation = account.navigation();
        navigation.openThreadInTab(channel->id, root->id);
        navigation.openThreadInTab(channel->id, sibling->id);
        auto* tabs = window.findChild<QTabBar*>(QStringLiteral("navigationTabs"));
        QVERIFY(tabs);
        QCOMPARE(tabs->count(), 2);
        QVERIFY(!tabs->tabText(0).startsWith(QStringLiteral("★ ")));
        QVERIFY(tabs->tabText(1).startsWith(QStringLiteral("★ ")));

        const auto saved = Aliases::Store::instance().snapshot();
        const auto restore = qScopeGuard([&] { Aliases::Store::instance().replace(saved); });
        Aliases::Store::instance().save(Aliases::key(account.id(), channel->id), QStringLiteral("Channel A"));
        Aliases::Store::instance().save(Aliases::key(account.id(), channel->id, sibling->id), QStringLiteral("Thread B"));
        QCOMPARE(tabs->tabText(0), QStringLiteral("Channel A"));
        QCOMPARE(tabs->tabText(1), QStringLiteral("★ Thread B"));
        QVERIFY(tabs->tabButton(0, QTabBar::LeftSide));
        QVERIFY(tabs->tabButton(1, QTabBar::LeftSide));
        QVERIFY(tabs->tabButton(0, QTabBar::LeftSide)->width() > tabs->tabButton(1, QTabBar::LeftSide)->width());

        QMenu menu;
        ConversationActionsMenu::populate(menu, account, channel->id, team->id, &window, sibling->id);
        QVERIFY(!menu.findChild<QAction*>("toggleConversationFavoriteAction"));
        auto* copy = menu.findChild<QAction*>("copyConversationLinkAction");
        QVERIFY(copy && copy->isEnabled());
        copy->trigger();
        QVERIFY(QApplication::clipboard()->text().endsWith(QStringLiteral("/_redirect/pl/") + sibling->id));

        const auto hover = [&] {
            const auto pos = tabs->tabRect(0).center();
            QHelpEvent help(QEvent::ToolTip, pos, tabs->mapToGlobal(pos));
            QApplication::sendEvent(tabs, &help);
            return QToolTip::text();
        };
        const auto original = root->message;
        root->message = QStringLiteral("Updated <A>");
        QVERIFY(hover().contains(QStringLiteral("Updated &lt;A&gt;")));
        root->isDeleted = true;
        QVERIFY(!hover().contains(QStringLiteral("Updated")));
        root->isDeleted = false;
        root->message = original;
        QToolTip::hideText();

        const auto key = Aliases::key(account.id(), channel->id, root->id);
        auto* prefix = tabs->tabButton(0, QTabBar::LeftSide);
        Aliases::Store::instance().save(key, QStringLiteral("★ A & Б"));
        QCOMPARE(tabs->tabText(0), QStringLiteral("★ A && Б"));
        const auto* bar = static_cast<NavigationTabBar*>(tabs);
        QVERIFY(bar->decoration(0).aliased && !bar->decoration(0).marked);
        QVERIFY(bar->decoration(1).aliased && bar->decoration(1).marked);
        QCOMPARE(tabs->tabButton(0, QTabBar::LeftSide), prefix);
        QCOMPARE(prefix->width(), prefix->height());
        auto* surface = MLOptions::instance()->optionObject(Aliases::tabs, true);
        const auto previous = surface->value();
        const auto restoreSurface = qScopeGuard([&] { surface->setValue(previous); });
        surface->setValue(false);
        QVERIFY(!bar->decoration(0).aliased);
        QVERIFY(prefix->width() > prefix->height());
        surface->setValue(true);
        QCOMPARE(tabs->tabText(0), QStringLiteral("★ A && Б"));
        Aliases::Store::instance().save(key, {});
        QCOMPARE(tabs->tabText(0), QStringLiteral("Channel A"));

        // Parent activity updates must neither mark a read child nor clear
        // another child's independent unread marker.
        sidebar.setChannelMentioned(channel->id, false);
        QVERIFY(!tabs->tabText(0).startsWith(QStringLiteral("★ ")));
        QVERIFY(tabs->tabText(1).startsWith(QStringLiteral("★ ")));

        // Model-only changes must refresh tab titles without any parent event.
        model.markPostUnread(channel->id, root->id, root->id, root->create_at);
        QVERIFY(tabs->tabText(0).startsWith(QStringLiteral("★ ")));
        model.observeReadThrough(channel->id, root->id, *root, true);
        model.markThreadRead(team->id, root->id);
        QVERIFY(!tabs->tabText(0).startsWith(QStringLiteral("★ ")));
        QVERIFY(tabs->tabText(1).startsWith(QStringLiteral("★ ")));

        auto* vim = VimOptions::enabled();
        const auto savedVim = vim->value();
        const auto restoreVim = qScopeGuard([&] { vim->setValue(savedVim); });
        window.show();
        window.activateWindow();
        vim->setValue(true);
        QTRY_VERIFY(window.isActiveWindow());
        auto* active = NavigationUiController::instance(window).findThread(channel->id, sibling->id);
        QVERIFY(active);
        active->chatLog()->setFocus();
        QCOMPARE(tabs->currentIndex(), 1);
        auto colors = tabs->palette();
        colors.setColor(QPalette::PlaceholderText, QColor("#da2772"));
        tabs->setPalette(colors);
        const auto icon = [tabs](int index) {
            auto* widget = tabs->tabButton(index, QTabBar::LeftSide);
            return widget->grab(QRect(0, 0, widget->height(), widget->height())).toImage();
        };
        const auto inactive = icon(0);
        const auto selected = icon(1);
        QVERIFY(inactive != selected);
        for (bool previousTab : {true, false}) {
            QTest::keyClick(QApplication::focusWidget(), Qt::Key_G);
            QTest::keyClick(QApplication::focusWidget(), Qt::Key_T, previousTab ? Qt::ShiftModifier : Qt::NoModifier);
            const int index = previousTab ? 0 : 1;
            QCOMPARE(tabs->currentIndex(), index);
            QCOMPARE(icon(index), selected);
            QCOMPARE(icon(1 - index), inactive);
        }

        for (int i = 103; i <= 112; ++i) {
            auto* another = channel->addPost(post(i));
            QVERIFY(another);
            navigation.openThreadInTab(channel->id, another->id);
        }
        QCOMPARE(tabs->count(), 12);
        Aliases::Store::instance().save(Aliases::key(account.id(), channel->id), QStringLiteral("Channel B"));
        for (int i = 0; i < tabs->count(); ++i)
            QCOMPARE(tabs->tabText(i), i == 1 ? QStringLiteral("★ Thread B") : QStringLiteral("Channel B"));
    }

    void russianAliasHelp()
    {
        QTranslator translator;
        QVERIFY(translator.load(QStringLiteral(MATTERLEAST_TEST_RU_QM)));
        QVERIFY(QCoreApplication::installTranslator(&translator));
        const auto restore = qScopeGuard([&] { QCoreApplication::removeTranslator(&translator); });
        QCOMPARE(QObject::tr("Add thread alias"), QStringLiteral("Добавить псевдоним обсуждения"));
        QCOMPARE(QObject::tr("Edit thread alias"), QStringLiteral("Изменить псевдоним обсуждения"));
        QCOMPARE(ChatArea::tr("Thread"), QStringLiteral("Обсуждение"));
        QCOMPARE(NavigationUiController::tr("Thread"), QStringLiteral("Обсуждение"));

        SettingsWindow settings;
        settings.resize(640, 480);
        settings.show();
        auto* enabled = settings.findChild<QCheckBox*>(Aliases::enabled);
        auto* help = settings.findChild<QLabel*>("aliases/enabledGroupHelp");
        auto* clear = settings.findChild<QPushButton*>("aliases/enabled/action");
        auto* pages = settings.findChild<QStackedWidget*>("settingsPages");
        QVERIFY(enabled && help && clear && pages);
        QCOMPARE(enabled->text(), QStringLiteral("Включить псевдонимы"));
        QVERIFY(help->accessibleDescription().contains(QStringLiteral("на этом устройстве")));
        QCOMPARE(clear->text(), QStringLiteral("Удалить все псевдонимы"));
        for (int i = 0; i < pages->count(); ++i) {
            if (!pages->widget(i)->isAncestorOf(enabled)) continue;
            pages->setCurrentIndex(i);
            break;
        }
        auto* scroll = qobject_cast<QScrollArea*>(pages->currentWidget());
        QVERIFY(scroll);
        QTRY_VERIFY(help->isVisible() && clear->isVisible());
        for (QWidget* control : {static_cast<QWidget*>(help), static_cast<QWidget*>(clear)}) {
            scroll->ensureWidgetVisible(control);
            QTRY_VERIFY(!control->visibleRegion().isEmpty());
        }
        QVERIFY(help->mapTo(&settings, QPoint(help->width(), 0)).x()
                <= clear->mapTo(&settings, QPoint()).x());
    }

    void offlineThreadTabPresentation()
    {
        for (const auto& suffix : {QStringLiteral(" · Thread"), QStringLiteral(" · Ветка")}) {
            const auto saved = QStringLiteral("Local") + suffix;
            QCOMPARE(NavigationTabBar::savedName(saved, "id", true), QStringLiteral("Local"));
            QCOMPARE(NavigationTabBar::savedName(saved, "id", false), saved);
        }
        NavigationTabBar bar(nullptr);
        bar.setLayoutDirection(Qt::RightToLeft);
        bar.addTab("A");
        bar.addTab("B");
        bar.present(0, "A&B", true, true, {true, true});
        bar.moveTab(0, 1);
        QVERIFY(bar.decoration(1).aliased && bar.decoration(1).marked);
        QVERIFY(!bar.decoration(0).aliased);
        QCOMPARE(bar.tabText(1), QStringLiteral("★ A&&B"));
    }

    void aliasSettingsPreserveNames()
    {
        const auto saved = Aliases::Store::instance().snapshot();
        const auto restore = qScopeGuard([&] { Aliases::Store::instance().replace(saved); });
        const auto id = Aliases::key("account-a", "channel-a");
        Aliases::Store::instance().save(id, "  Alias A  ");
        Aliases::Store::instance().save(Aliases::key("account-b", "channel-a"), "Alias B");
        int changes = 0;
        QObject scope;
        connect(&Aliases::Store::instance(), &Aliases::Store::changed, &scope, [&] { ++changes; });
        Aliases::Store::instance().save(id, "Alias A ");
        QCOMPARE(changes, 0);
        Aliases::Store::instance().save(Aliases::key("account-a", "channel-a", "root-a"), "Thread A");
        QVERIFY(Aliases::resolve("account-a", "channel-a", "root-a").threadSpecific);
        const auto other = Aliases::resolve("account-b", "channel-a", "root-a");
        QVERIFY(!other.threadSpecific);
        QCOMPARE(other.name, QStringLiteral("Alias B"));
        SettingsWindow settings;
        auto* enabled = settings.findChild<QCheckBox*>(Aliases::enabled);
        auto* clear = settings.findChild<QPushButton*>("aliases/enabled/action");
        QVERIFY(enabled && enabled->isChecked() && clear && clear->isEnabled());
        QCOMPARE(clear->accessibleName(), clear->text());
        QVERIFY(!clear->toolTip().isEmpty());
        QCOMPARE(enabled->text(), QStringLiteral("Enable aliases"));
        auto* groupHelp = settings.findChild<QLabel*>("aliases/enabledGroupHelp");
        QVERIFY(groupHelp && groupHelp->accessibleDescription().contains(QStringLiteral("on this device")));
        QVERIFY(groupHelp->textInteractionFlags().testFlag(Qt::LinksAccessibleByKeyboard));
        for (const auto& key : {Aliases::enabled, Aliases::channels, Aliases::activity, Aliases::header})
            QVERIFY(!settings.findChild<QLabel*>(key + QStringLiteral("Help")));
        for (const auto& key : {Aliases::thread, Aliases::tabs, Aliases::distinguish}) {
            auto* help = settings.findChild<QLabel*>(key + QStringLiteral("Help"));
            QVERIFY(help && !help->accessibleDescription().isEmpty());
            QVERIFY(!help->toolTip().isEmpty());
            QVERIFY(help->textInteractionFlags().testFlag(Qt::LinksAccessibleByKeyboard));
        }
        enabled->click();
        for (const auto& key : {Aliases::channels, Aliases::activity, Aliases::header,
                                Aliases::thread, Aliases::tabs, Aliases::distinguish}) {
            auto* box = settings.findChild<QCheckBox*>(key);
            QVERIFY(box && !box->isEnabled());
            QCOMPARE(box->isChecked(), key != Aliases::header);
        }
        QVERIFY(!Aliases::active(Aliases::tabs));
        QVERIFY(clear->isEnabled());
        QCOMPARE(Aliases::lookup(id), QStringLiteral("Alias A"));
        enabled->click();
        QVERIFY(Aliases::active(Aliases::tabs));
        QCOMPARE(Aliases::lookup(id), QStringLiteral("Alias A"));
        const auto confirm = [](SettingsWindow& window) {
            QTimer::singleShot(0, &window, [&window] {
                auto* prompt = window.findChild<QMessageBox*>();
                QVERIFY(prompt);
                QVERIFY(prompt->text().contains(QStringLiteral("including offline accounts")));
                prompt->button(QMessageBox::Yes)->click();
            });
            window.findChild<QPushButton*>("aliases/enabled/action")->click();
        };
        confirm(settings);
        QVERIFY(!clear->isEnabled());
        static_cast<QDialog&>(settings).reject();
        QCOMPARE(Aliases::lookup(id), QStringLiteral("Alias A"));
        SettingsWindow accepted;
        confirm(accepted);
        static_cast<QDialog&>(accepted).accept();
        QVERIFY(Aliases::Store::instance().snapshot().isEmpty());
        Aliases::Store::instance().save(id, "Alias A");
        Aliases::Store::instance().save(Aliases::key("account-b", "channel-a"), "Alias B");
        Aliases::Store::instance().save(id, " ");
        QVERIFY(Aliases::lookup(id).isEmpty());
        QCOMPARE(Aliases::lookup(Aliases::key("account-b", "channel-a")), QStringLiteral("Alias B"));
    }

    void shortcutSettingsValidateAndUpdateLive()
    {
        QVector<QKeySequence> keys;
        for (const auto& entry : Shortcuts::commands) {
            const auto key = QKeySequence::fromString(QString::fromLatin1(entry.desktopDefault),
                                                      QKeySequence::PortableText);
            QVERIFY(!key.isEmpty());
            keys.append(key);
        }
        QVERIFY2(Shortcuts::conflict(keys).isEmpty(), qPrintable(Shortcuts::conflict(keys)));
        keys[Shortcuts::Switch] = keys[Shortcuts::Find];
        QVERIFY(!Shortcuts::conflict(keys).isEmpty());
        keys[Shortcuts::Switch] = QKeySequence(QStringLiteral("A"));
        QVERIFY(!Shortcuts::conflict(keys).isEmpty());
        keys[Shortcuts::Switch] = QKeySequence();
        QVERIFY(Shortcuts::conflict(keys).isEmpty());

        QWidget host;
        auto* binding = Shortcuts::bind(&host, Shortcuts::Find);
        auto* option = Shortcuts::option(Shortcuts::Find);
        const auto saved = option->value();
        const auto restore = qScopeGuard([&] { option->setValue(saved); });
        SettingsWindow settings;
        QVERIFY(!settings.findChild<QKeySequenceEdit*>(QStringLiteral("shortcutEditHints")));
        auto* edit = settings.findChild<QKeySequenceEdit*>(QStringLiteral("shortcutEditFind"));
        QVERIFY(edit);
        edit->setKeySequence(QKeySequence(QStringLiteral("F9")));
        QCOMPARE(option->value(), saved);
        settings.applyNewSettings();
        QCOMPARE(binding->key(), QKeySequence(QStringLiteral("F9")));
    }

    void vimBindingConflicts()
    {
        QVector<QKeySequence> keys;
        for (const auto& entry : VimOptions::commands)
            keys.append(QKeySequence::fromString(QString::fromLatin1(entry.initial), QKeySequence::PortableText));
        QVERIFY(VimOptions::conflict(keys).isEmpty());
        for (int pane : {VimOptions::Find, VimOptions::Follow, VimOptions::Newest}) {
            auto custom = keys;
            custom[VimOptions::EditPrevious] = keys[pane];
            QVERIFY(VimOptions::conflict(custom).isEmpty());
            custom[VimOptions::Insert] = keys[pane];
            QVERIFY(!VimOptions::conflict(custom).isEmpty());
        }
        QCOMPARE(VimOptions::reservedHintLetter(QKeySequence(QStringLiteral("Ctrl+K"))), char(0));
        QCOMPARE(VimOptions::reservedHintLetter(QKeySequence(QStringLiteral("Shift+A"))), 'A');
        QCOMPARE(VimOptions::reservedHintLetter(QKeySequence(QStringLiteral("Alt+A"))), char(0));
        const auto switchKey = keys[VimOptions::Back];
        QVERIFY(!VimOptions::conflict(keys, Qt::ShiftModifier, switchKey).isEmpty());
        QVERIFY(!VimOptions::conflict(keys, Qt::ShiftModifier,
                                      QKeySequence(QStringLiteral("T"))).isEmpty());
        keys[VimOptions::Newest] = QKeySequence(QStringLiteral("G"));
        QVERIFY(!VimOptions::conflict(keys).isEmpty());
        keys[VimOptions::Newest] = keys[VimOptions::NextTab];
        QVERIFY(!VimOptions::conflict(keys).isEmpty());
        keys[VimOptions::Newest] = QKeySequence();
        QVERIFY(VimOptions::conflict(keys).isEmpty());
        keys[VimOptions::Cancel] = QKeySequence(QStringLiteral("T"));
        QVERIFY(!VimOptions::conflict(keys).isEmpty());
        keys[VimOptions::Cancel] = QKeySequence();
        QVERIFY(!VimOptions::conflict(keys).isEmpty());
    }

    void vimSettingsApplyOnAcceptance()
    {
        auto* option = VimOptions::enabled();
        const auto saved = option->value();
        const auto restore = qScopeGuard([&] { option->setValue(saved); });
        option->setValue(false);
        SettingsWindow settings;
        auto* enabled = settings.findChild<QCheckBox*>(QStringLiteral("vimEnabled"));
        auto* down = settings.findChild<QKeySequenceEdit*>(QStringLiteral("vimMotion0"));
        auto* distance = settings.findChild<QSpinBox*>(QStringLiteral("vimScrollDistance"));
        QVERIFY(enabled && down && distance);
        auto* pixels = VimOptions::scrollDistance();
        const auto initial = pixels->value();
        const auto restoreDistance = qScopeGuard([&] { pixels->setValue(initial); });
        QVERIFY(!distance->isVisibleTo(enabled->parentWidget()));
        QVERIFY(!down->isVisibleTo(enabled->parentWidget()));
        enabled->click();
        QVERIFY(down->isVisibleTo(enabled->parentWidget()));
        QVERIFY(distance->isVisibleTo(enabled->parentWidget()));
        distance->setValue(37);
        QCOMPARE(pixels->value(), initial);
        QVERIFY(!option->value().toBool());
        settings.applyNewSettings();
        QCOMPARE(pixels->value().toInt(), 37);
        QVERIFY(option->value().toBool());
        auto* reset = settings.findChild<QPushButton*>(QStringLiteral("vimReset"));
        QVERIFY(reset);
        reset->click();
        QCOMPARE(distance->value(), 60);
    }

    void vimZonesAndInput_data()
    {
        QTest::addColumn<bool>("editPrevious");
        QTest::newRow("navigation") << false;
        QTest::newRow("edit-previous") << true;
    }

    void vimZonesAndInput()
    {
        auto* placement = MLOptions::instance()->optionObject<bool>(TOP_RIGHT_TOOLBAR, false);
        const auto restorePlacement = qScopeGuard([placement, saved = placement->value()] {
            placement->setValue(saved);
        });
        placement->setValue(true);
        QFETCH(bool, editPrevious);
        Server server;
        server.useTwoCategories();
        server.latestFromPeer = editPrevious;
        server.channelRootCount = 48;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        MLOptions::instance()->setValue(sessionKey(serverBaseUrl(server)), QByteArray());
        SingleAccountTestSession fixture(QStringLiteral("vim-fixture"));
        auto& [manager, account, backendSession, backend] = fixture;
        backend.networkSession().setHost(serverBaseUrl(server));
        QVERIFY(AccountTestSession::seedLoginUser(backend, QJsonObject{{"id", "user"}, {"username", "tester"}}));

        QSystemTrayIcon tray;
        MainWindow window(nullptr, tray);
        QVERIFY(attachSnapshotFixture(window, account));
        window.resize(1100, 700);
        window.show();
        window.activateWindow();
        QTRY_VERIFY(window.isActiveWindow());
        QTRY_VERIFY(backend.getStorage().getChannelById("channel"));
        auto* channel = backend.getStorage().getChannelById("channel");
        auto& navigation = NavigationUiController::instance(window);
        auto& routes = account.navigation();
        routes.openChannel(channel->id);
        auto* tree = window.findChild<ChannelTree*>(QStringLiteral("channelList"));
        QVERIFY(tree);
        QTRY_VERIFY(tree->getCurrentPage());
        auto* channelArea = tree->getCurrentPage();
        auto* channelComposer = channelArea->findChild<OutgoingPostCreator*>();
        QVERIFY(channelComposer);

        const auto root = rootId(101);
        routes.openThread(channel->id, root);
        QTRY_VERIFY(navigation.findThread(channel->id, root));
        auto* thread = navigation.findThread(channel->id, root);
        auto* composer = thread->findChild<OutgoingPostCreator*>();
        QVERIFY(composer);
        QTRY_VERIFY(channel->postIdToPost.contains(root));
        auto* option = VimOptions::enabled();
        const auto saved = option->value();
        auto* moveRight = VimOptions::option(VimOptions::Right);
        auto* cancel = VimOptions::option(VimOptions::Cancel);
        const auto savedRight = moveRight->value();
        const auto savedCancel = cancel->value();
        const auto restore = qScopeGuard([&] {
            option->setValue(saved);
            moveRight->setValue(savedRight);
            cancel->setValue(savedCancel);
        });
        option->setValue(false);
        option->setValue(true);
        auto* log = channelArea->chatLog();
        auto* replies = thread->chatLog();
        QVERIFY(log && replies);
        QTRY_VERIFY(log->hasFocus());
        const auto checkOutline = [&](ChatArea* area, ChatLogWidget* timeline) {
            auto* frame = area->findChild<QWidget*>(QStringLiteral("vimZone"));
            auto* title = area->findChild<QWidget*>(QStringLiteral("titleLabel"));
            QVERIFY(frame && title && frame->isVisible());
            QCOMPARE(frame->parentWidget(), area);
            QVERIFY(frame->geometry().contains(QRect(title->mapTo(area, QPoint()), title->size())));
            const QRect logBounds(timeline->mapTo(area, QPoint()), timeline->size());
            QVERIFY(frame->geometry().contains(logBounds));
            QCOMPARE(frame->geometry().bottom(), logBounds.bottom() + area->layout()->spacing());
            checkVimFocusColor(frame);
        };
        auto* rounding = MLOptions::instance()->optionObject<bool>(APPEARANCE_ROUNDED_CORNERS, false);
        auto* radius = MLOptions::instance()->optionObject<int>(APPEARANCE_CORNER_RADIUS, CORNER_RADIUS_DEFAULT);
        const auto restoreRounding = qScopeGuard([&, on = rounding->value(), size = radius->value()] {
            radius->setValue(size);
            rounding->setValue(on);
        });
        const auto inkAt = [](QWidget* frame, int x, int y) {
            QImage pixels(frame->size(), QImage::Format_ARGB32_Premultiplied);
            pixels.fill(Qt::transparent);
            frame->render(&pixels, QPoint(), QRegion(), QWidget::DrawChildren);
            return qAlpha(pixels.pixel(x, y));
        };
        auto* team = window.findChild<QWidget*>("teamToolbar");
        auto* composerPanel = channelArea->findChild<QWidget*>("composerPanel");
        QVERIFY(team && composerPanel);
        const auto tint = [](QWidget* widget, QColor color) {
            auto palette = widget->palette();
            palette.setColor(QPalette::Window, color);
            widget->setPalette(palette);
        };
        tint(team, QColor("#132435"));
        tint(composerPanel, QColor("#375169"));
        auto* outline = channelArea->findChild<QWidget*>("vimZone");
        QVERIFY(outline);
        rounding->setValue(true);
        for (int size : {1, 5, 16}) {
            radius->setValue(size);
            QTRY_COMPARE(window.findChild<QTabWidget*>("sidebarTabs")->tabBar()->x(), size);
            if (size > 1) {
                QTRY_COMPARE(inkAt(outline, 0, 0), 0);
                QCOMPARE(inkAt(outline, 0, outline->height() - 1), 0);
            }
            // The edge against the docked thread stays straight.
            QVERIFY(inkAt(outline, outline->width() - 1, 1) > 0);
            checkPaneEdges(outline);
        }
        tint(composerPanel, log->chatBackgroundColor());
        radius->setValue(5);
        QTRY_VERIFY(inkAt(outline, 0, outline->height() - 2) > 0);
        QCOMPARE(inkAt(outline, 0, 0), 0);
        rounding->setValue(false);
        QTRY_VERIFY(inkAt(outline, 0, 1) > 0);
        tint(composerPanel, QColor("#375169"));
        radius->setValue(16);
        checkOutline(channelArea, log);
        QTRY_VERIFY(log->verticalScrollBar()->maximum() > 0 && log->isAtEnd());
        log->verticalScrollBar()->setValue(0);
        QVERIFY(!log->isAtEnd());
        QTest::keyClick(log, Qt::Key_G, Qt::ShiftModifier);
        QTRY_VERIFY(log->isAtEnd());
        QVERIFY(log->hasFocus());
        const auto press = [](Qt::Key key) { QTest::keyClick(QApplication::focusWidget(), key); };
        if (!editPrevious) {
            QJsonArray order;
            QJsonObject pins;
            for (int i = 1; i <= 30; ++i) {
                auto pinned = post(i);
                pinned.insert("is_pinned", true);
                order.append(rootId(i));
                pins.insert(rootId(i), pinned);
            }
            channel->addPinnedPosts(order, pins);
            press(Qt::Key_G);
            press(Qt::Key_P);
            auto* preview = channelArea->findChild<PostCollectionView*>();
            QVERIFY(preview && preview->isVisible());
            auto* list = preview->vimList();
            QTRY_VERIFY(list->hasFocus());
            // Inspect the painted header underneath the Vim outline.
            QImage headerPixels(channelArea->size(), QImage::Format_ARGB32_Premultiplied);
            channelArea->render(&headerPixels, QPoint(), QRegion(), QWidget::DrawWindowBackground);
            const auto header = channelArea->findChild<QWidget*>("headerPanel")->palette().color(QPalette::Window);
            QCOMPARE(headerPixels.pixelColor(preview->x() + 4, preview->y() - 1),
                     header == log->chatBackgroundColor() ? channelArea->palette().color(QPalette::Mid) : header);
            checkPaneEdges(channelArea->findChild<QWidget*>("vimZone", Qt::FindDirectChildrenOnly));
            QTRY_VERIFY(list->verticalScrollBar()->maximum() > 0);
            QTest::keyClick(list, Qt::Key_G, Qt::ShiftModifier);
            QTRY_VERIFY(list->isAtEnd());
            press(Qt::Key_Up);
            QTRY_VERIFY(!list->isAtEnd());
            press(Qt::Key_F);
            auto* hints = list->findChild<QWidget*>("linkHintOverlay");
            QVERIFY(hints && hints->isVisible());
            press(Qt::Key_Escape);
            QVERIFY(preview->isVisible());
            press(Qt::Key_Escape);
            QTRY_VERIFY(log->hasFocus());
            QVERIFY(!preview->isVisible());
            QCOMPARE(list->itemCount(), 0);
            auto* pinButton = channelArea->findChild<QToolButton*>("pinnedPostsButton");
            QVERIFY(pinButton && pinButton->isVisible());
            QTest::mouseClick(pinButton, Qt::LeftButton);
            QTRY_VERIFY(list->hasFocus());
            channel->addPinnedPosts({}, {});
            QTRY_VERIFY(log->hasFocus());
            QVERIFY(log->isAtEnd());

            log->setSmoothScrollingEnabled(false);
            auto* pixels = VimOptions::scrollDistance();
            const auto oldDistance = pixels->value();
            const auto restoreDistance = qScopeGuard([&] { pixels->setValue(oldDistance); });
            pixels->setValue(37);
            auto* bar = log->verticalScrollBar();
            press(Qt::Key_K);
            QCOMPARE(bar->value(), bar->maximum() - 37);
            press(Qt::Key_J);
            QCOMPARE(bar->value(), bar->maximum());
            press(Qt::Key_Up);
            QVERIFY(bar->value() < bar->maximum());
            press(Qt::Key_Down);
            QCOMPARE(bar->value(), bar->maximum());
        }
        const auto checkComposer = [](ChatArea* area, OutgoingPostCreator* input) {
            auto* border = area->findChild<QWidget*>(QStringLiteral("vimZone"));
            auto* panel = area->findChild<QWidget*>(QStringLiteral("composerPanel"));
            QVERIFY(border && panel && border->isVisible());
            QCOMPARE(border->parentWidget(), area);
            QVERIFY(input->hasFocus());
            const auto bounds = [area](QWidget* child) {
                return QRect(child->mapTo(area, QPoint()), child->size());
            };
            QTRY_COMPARE(border->y(), bounds(panel).top() - area->layout()->spacing());
            QVERIFY(border->geometry().contains(bounds(panel)));
            QCOMPARE(border->geometry().left(), 0);
            QCOMPARE(border->geometry().bottomRight(), area->rect().bottomRight());
            checkVimFocusColor(border);
            QTRY_VERIFY(border->geometry().contains(bounds(input)));
            for (auto name : {"attachButton", "addEmojiButton", "sendButton"}) {
                auto* button = area->findChild<QWidget*>(QString::fromLatin1(name));
                QVERIFY(button);
                if (button->isVisible())
                    QTRY_VERIFY2(border->geometry().contains(bounds(button)), name);
            }
        };
        if (editPrevious) {
            const auto checkEditPrevious = [&](OutgoingPostCreator* editor, const QString& expected) {
                press(Qt::Key_G);
                press(Qt::Key_I);
                QVERIFY(editor->hasFocus());
                editor->setPlainText(QStringLiteral("draft"));
                press(Qt::Key_Up);
                QVERIFY(!editor->editingPost());
                press(Qt::Key_X);
                QCOMPARE(editor->toPlainText(), QStringLiteral("draft"));
                editor->clear();
                press(Qt::Key_Up);
                QVERIFY(editor->editingPost());
                QCOMPARE(editor->editingPost()->id, expected);
                QCOMPARE(editor->frameWidth(), 0);
                const auto original = editor->toPlainText();
                QVERIFY(editor->textCursor().atEnd());
                press(Qt::Key_X);
                QCOMPARE(editor->toPlainText(), original + QStringLiteral("x"));
                press(Qt::Key_Escape);
                QVERIFY(!editor->editingPost());
                QVERIFY(editor->hasFocus());
                press(Qt::Key_Escape);
            };
            QTRY_VERIFY(log->findPost(channelPostId(48)));
            checkEditPrevious(channelComposer, channelPostId(47));
            if (QTest::currentTestFailed()) return;
            QVERIFY(log->hasFocus());
            QTRY_VERIFY(replies->findPost(replyId(101, 3)));
            replies->setFocus();
            checkEditPrevious(composer, replyId(101, 3));
            if (QTest::currentTestFailed()) return;
            QVERIFY(replies->hasFocus());

            auto* binding = VimOptions::option(VimOptions::EditPrevious);
            const auto original = binding->value();
            const auto reset = qScopeGuard([&] { binding->setValue(original); });
            binding->setValue(QStringLiteral("Z, E"));
            press(Qt::Key_G);
            press(Qt::Key_I);
            press(Qt::Key_Up);
            QVERIFY(!composer->editingPost());
            press(Qt::Key_Z);
            press(Qt::Key_E);
            QVERIFY(composer->editingPost());
            press(Qt::Key_Escape);
            option->setValue(false);
            QTest::keyClick(composer, Qt::Key_Up);
            QVERIFY(composer->editingPost());
            composer->cancelPostEdit();

            option->setValue(true);
            binding->setValue(original);
            QTemporaryDir files;
            QFile attachment(files.filePath(QStringLiteral("draft.txt")));
            QVERIFY(attachment.open(QIODevice::WriteOnly));
            QCOMPARE(attachment.write("data"), qint64(4));
            attachment.close();
            QMimeData mime;
            mime.setUrls({QUrl::fromLocalFile(attachment.fileName())});
            QDropEvent drop(QPointF(4, 4), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
            channelComposer->onDropEvent(&drop);
            QVERIFY(drop.isAccepted());
            log->setFocus();
            press(Qt::Key_G);
            press(Qt::Key_I);
            QVERIFY(channelComposer->hasFocus());
            press(Qt::Key_Up);
            QVERIFY(!channelComposer->editingPost());
            QCOMPARE(channelComposer->previewAttachments().size(), 1);
            return;
        }
        press(Qt::Key_I);
        checkComposer(channelArea, channelComposer);
        auto* overlayController = channelArea->findChild<FormattingToolbarOverlay*>();
        auto* composerOutline = channelArea->findChild<QWidget*>("vimZone", Qt::FindDirectChildrenOnly);
        QVERIFY(overlayController && composerOutline);
        rounding->setValue(true);
        QTRY_COMPARE(window.findChild<QTabWidget*>("sidebarTabs")->tabBar()->x(), 16);
        QCOMPARE(inkAt(composerOutline, 1, composerOutline->height() - 2), 0);
        checkPaneEdges(composerOutline);
        rounding->setValue(false);
        auto* toolbar = overlayController->panel();
        auto* slide = overlayController->findChild<QVariantAnimation*>();
        QVERIFY(slide);
        overlayController->setPinned(false);
        // Removing the dock row posts a layout request. Wait for the new
        // footer position before driving the animation synchronously.
        auto* footer = channelArea->findChild<QLayout*>("footerLayout");
        QVERIFY(footer);
        QTRY_COMPARE(footer->geometry().top(), 0);
        checkComposer(channelArea, channelComposer);
        for (int cycle = 0; cycle < 2; ++cycle) {
            overlayController->setExpanded(false);
            QTRY_VERIFY(!toolbar->isVisible());
            QEnterEvent enter{QPointF(), QPointF(), QPointF(channelComposer->mapToGlobal(QPoint()))};
            QApplication::sendEvent(channelComposer, &enter);
            overlayController->setExpanded(true);
            slide->setCurrentTime(slide->duration());
            QVERIFY(toolbar->isVisible());
            QCOMPARE(toolbar->parentWidget(), channelArea);
            QTRY_COMPARE(toolbar->geometry().bottom() + 1, channelArea->composerFocusBounds().top());
            QVERIFY(toolbar->geometry().contains(QPoint(4, composerOutline->y())));
            bool modeVisible = false;
            for (auto* badge : channelArea->findChildren<QLabel*>(QString(), Qt::FindDirectChildrenOnly)) {
                if (badge->text() == QStringLiteral("INSERT") && badge->isVisible())
                    modeVisible = badge->geometry().bottom() < toolbar->y();
            }
            QVERIFY(modeVisible);
            // Qt lists sibling widgets in stacking order, topmost last.
            QVERIFY(channelArea->children().indexOf(toolbar) < channelArea->children().indexOf(composerOutline));
            const auto edge = channelArea->grab(QRect(0, composerOutline->y(), 24, 2)).toImage();
            bool visibleStroke = false;
            for (int x = 0; x < edge.width(); ++x)
                visibleStroke |= edge.pixelColor(x, 0) == composerOutline->palette().color(QPalette::Highlight);
            QVERIFY(visibleStroke);
            QVERIFY(channelComposer->hasFocus());
        }
        overlayController->setExpanded(false);
        const int singleLine = channelComposer->height();
        channelComposer->setPlainText(QStringLiteral("Line A\nLine B\nLine C\nLine D"));
        QTRY_VERIFY(channelComposer->height() > singleLine);
        checkComposer(channelArea, channelComposer);
        window.resize(1140, 740);
        checkComposer(channelArea, channelComposer);
        channelComposer->clear();
        const int caretWidth = channelComposer->cursorWidth();
        QVERIFY(caretWidth > 0);
        press(Qt::Key_Escape);
        QVERIFY(log->hasFocus());
        checkOutline(channelArea, log);
        QCOMPARE(channelComposer->cursorWidth(), caretWidth);
        SettingsWindow settings;
        auto* rightEdit = settings.findChild<QKeySequenceEdit*>(QStringLiteral("vimKey_right"));
        auto* cancelEdit = settings.findChild<QKeySequenceEdit*>(QStringLiteral("vimKey_cancel"));
        QVERIFY(rightEdit && cancelEdit);
        rightEdit->setKeySequence(QKeySequence(QStringLiteral("Z, X, Shift+L")));
        cancelEdit->setKeySequence(QKeySequence(QStringLiteral("Ctrl+[")));
        QCOMPARE(moveRight->value(), savedRight);
        settings.applyNewSettings();
        SettingsWindow reopened;
        auto* persisted = reopened.findChild<QKeySequenceEdit*>(QStringLiteral("vimKey_right"));
        QVERIFY(persisted);
        QCOMPARE(persisted->keySequence(), rightEdit->keySequence());
        press(Qt::Key_G);
        press(Qt::Key_L);
        QVERIFY(log->hasFocus());
        press(Qt::Key_Z);
        press(Qt::Key_X);
        QTest::keyClick(log, Qt::Key_L, Qt::ShiftModifier);
        QVERIFY(replies->hasFocus());
        checkOutline(thread, replies);
        auto* channelTitle = channelArea->findChild<QWidget*>(QStringLiteral("titleLabel"));
        auto* threadHeader = thread->findChild<QWidget*>(QStringLiteral("headerPanel"));
        QVERIFY(channelTitle && threadHeader);
        QTest::mouseClick(channelTitle, Qt::LeftButton);
        QTRY_VERIFY(log->hasFocus());
        checkOutline(channelArea, log);
        QTest::mouseClick(threadHeader, Qt::LeftButton, {}, QPoint(1, 1));
        QTRY_VERIFY(replies->hasFocus());
        window.resize(1160, 760);
        checkOutline(thread, replies);
        auto* previous = VimOptions::option(VimOptions::PreviousRow);
        const auto oldPrevious = previous->value();
        const auto restorePrevious = qScopeGuard([&] { previous->setValue(oldPrevious); });
        previous->setValue(QStringLiteral("Z, P"));
        // Count commands, independent of how many animation frames fit between keys.
        replies->setSmoothScrollingEnabled(false);
        QSignalSpy steps(replies, &LongListWidget::userScrollStep);
        press(Qt::Key_Z);
        press(Qt::Key_P);
        press(Qt::Key_Down);
        QCOMPARE(steps.size(), 2);
        QCOMPARE(steps.first().first().toInt(), -1);
        QCOMPARE(steps.last().first().toInt(), 1);
        steps.clear();
        previous->setValue(oldPrevious);
        press(Qt::Key_J);
        QTest::keyClick(replies, Qt::Key_U, Qt::ControlModifier);
        QCOMPARE(steps.count(), 2);
        QCOMPARE(steps.first().first().toInt(), 1);
        QCOMPARE(steps.last().first().toInt(), -1);
        press(Qt::Key_G);
        press(Qt::Key_I);
        QVERIFY(composer->hasFocus());
        QCOMPARE(composer->cursorWidth(), 0);
        checkComposer(thread, composer);
        press(Qt::Key_X);
        press(Qt::Key_J);
        QCOMPARE(composer->toPlainText(), QString());
        press(Qt::Key_I);
        QVERIFY(composer->cursorWidth() > 0);
        checkComposer(thread, composer);
        press(Qt::Key_X);
        QCOMPARE(composer->toPlainText(), QStringLiteral("x"));
        QTest::keyClick(composer, Qt::Key_BracketLeft, Qt::ControlModifier);
        QVERIFY(replies->hasFocus());
        QCOMPARE(composer->toPlainText(), QStringLiteral("x"));
        press(Qt::Key_G);
        press(Qt::Key_I);
        press(Qt::Key_G);
        QTest::keyClick(composer, Qt::Key_BracketLeft, Qt::ControlModifier);
        QVERIFY(composer->hasFocus());
        QTest::keyClick(composer, Qt::Key_BracketLeft, Qt::ControlModifier);
        QVERIFY(replies->hasFocus());
        press(Qt::Key_G);
        press(Qt::Key_C);
        QVERIFY(tree->hasFocus());
        struct SidebarKeyProbe final : QObject {
            int presses = 0;
            bool eventFilter(QObject*, QEvent* event) override
            {
                if (event->type() == QEvent::KeyPress) ++presses;
                return false;
            }
        } probe;
        auto* filter = window.findChild<QLineEdit*>(QStringLiteral("sidebarChannelFilter"));
        QVERIFY(filter);
        const auto checkSidebarOutline = [&](QWidget* list) {
            auto* tabs = window.findChild<QTabWidget*>("sidebarTabs");
            auto* border = window.findChild<QWidget*>("vimZone");
            QVERIFY(tabs && border && border->isVisible());
            QCOMPARE(border->mapTo(&window, QPoint()).y(), channelArea->mapTo(&window, QPoint()).y());
            QCOMPARE(list->mapTo(&window, QPoint()).y(), channelArea->mapTo(&window, QPoint()).y()
                     + conversationHeaderHeight(channelArea->font()));
            QCOMPARE(channelArea->chatLog()->y(), headerToolbarHeight(channelArea->font()));
            QVERIFY(tabs->tabBar()->mapTo(&window, QPoint()).y() < border->mapTo(&window, QPoint()).y());
            auto* parent = border->parentWidget();
            for (auto* widget : {static_cast<QWidget*>(filter), list}) {
                QVERIFY(parent->isAncestorOf(widget));
                QVERIFY(border->geometry().contains(QRect(widget->mapTo(parent, QPoint()), widget->size())));
            }
            QCOMPARE(border->geometry().bottom(), list->mapTo(parent, list->rect().bottomLeft()).y());
            checkVimFocusColor(border);
        };
        checkSidebarOutline(tree);
        rounding->setValue(true);
        auto* sidebarOutline = window.findChild<QWidget*>("vimZone");
        QTRY_COMPARE(inkAt(sidebarOutline, 0, 0), 0);
        QVERIFY(inkAt(sidebarOutline, sidebarOutline->width() - 1, 1) > 0);
        rounding->setValue(false);
        auto* sidebarTabs = window.findChild<QTabWidget*>("sidebarTabs");
        QVERIFY(sidebarTabs);
        auto* sidebarBar = sidebarTabs->tabBar();
        const int channelsIndex = sidebarBar->currentIndex();
        auto* activityList = window.findChild<ChannelQuickList*>("unreadSidebarList");
        QVERIFY(activityList);
        const int activityIndex = sidebarTabs->indexOf(window.findChild<QWidget*>("unreadSidebarPage"));
        QVERIFY(activityIndex >= 0);
        const auto channelsCenter = sidebarBar->tabRect(channelsIndex).center();
        log->setFocus();
        QTest::mouseRelease(sidebarBar, Qt::LeftButton, {}, channelsCenter);
        QCoreApplication::processEvents();
        QVERIFY(log->hasFocus());
        QTest::mousePress(sidebarBar, Qt::LeftButton, {}, channelsCenter);
        const auto away = channelsCenter + QPoint(0, QApplication::startDragDistance() + 1);
        QMouseEvent dragAway(QEvent::MouseMove, QPointF(away), QPointF(sidebarBar->mapToGlobal(away)),
                             Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(sidebarBar, &dragAway);
        log->setFocus();
        QTest::mouseRelease(sidebarBar, Qt::LeftButton, {}, channelsCenter);
        QCoreApplication::processEvents();
        QVERIFY(log->hasFocus());
        QTest::mouseClick(sidebarBar, Qt::LeftButton, {}, channelsCenter);
        QTRY_VERIFY(tree->hasFocus());
        QTest::mouseClick(sidebarBar, Qt::LeftButton, {}, sidebarBar->tabRect(activityIndex).center());
        QTRY_VERIFY(activityList->hasFocus());
        checkSidebarOutline(activityList);
        QTest::mouseClick(sidebarBar, Qt::LeftButton, {}, channelsCenter);
        QTRY_VERIFY(tree->hasFocus());
        const auto checkSearchBindings = [&] {
            press(Qt::Key_Period);
            QVERIFY(tree->hasFocus());
            QKeyEvent russianPosition(QEvent::KeyPress, Qt::Key_Period, Qt::NoModifier,
#if defined(Q_OS_WIN)
                                      0x35, 0,
#else
                                      61, 0x2c,
#endif
                                      0, QStringLiteral("."));
            QApplication::sendEvent(tree, &russianPosition);
            QVERIFY(filter->hasFocus());
            press(Qt::Key_Escape);
            QKeyEvent russianSlash(QEvent::KeyPress, Qt::Key_Slash, Qt::ShiftModifier, QStringLiteral("/"));
            QApplication::sendEvent(tree, &russianSlash);
            QVERIFY(filter->hasFocus());
            press(Qt::Key_Escape);
            press(Qt::Key_Slash);
            QVERIFY(filter->hasFocus());
            QVERIFY(filter->text().isEmpty());
            QTest::keyClicks(filter, "gf");
            press(Qt::Key_Return);
            QVERIFY(filter->hasFocus());
            QCOMPARE(filter->text(), QStringLiteral("gf"));
            press(Qt::Key_Escape);
            QVERIFY(tree->hasFocus());
            QCOMPARE(filter->text(), QStringLiteral("gf"));
            press(Qt::Key_Return);
            QCOMPARE(filter->text(), QStringLiteral("gf"));
            press(Qt::Key_Escape);
            QVERIFY(filter->text().isEmpty());
            QVERIFY(thread->isVisible());
        };
        checkSearchBindings();
        if (QTest::currentTestFailed()) return;
        for (auto* timeline : {log, replies}) {
            timeline->setFocus();
            QTest::keyClick(timeline, Qt::Key_K, Qt::ControlModifier);
            QVERIFY(filter->hasFocus());
            press(Qt::Key_Escape);
            QVERIFY(tree->hasFocus());
            timeline->setFocus();
            QTest::keyClick(timeline, Qt::Key_F, Qt::AltModifier);
            QVERIFY(tree->findChild<QWidget*>(QStringLiteral("vimSidebarHints")));
            QVERIFY(!timeline->findChild<QWidget*>(QStringLiteral("linkHintOverlay")));
            QTest::keyClick(timeline, Qt::Key_BracketLeft, Qt::ControlModifier);
            QVERIFY(timeline->hasFocus());
            auto* edit = timeline == log ? channelComposer : composer;
            press(Qt::Key_G);
            press(Qt::Key_I);
            QVERIFY(edit->hasFocus());
            const auto beforeHints = edit->toPlainText();
            QTest::keyClick(edit, Qt::Key_F, Qt::AltModifier);
            QVERIFY(tree->findChild<QWidget*>(QStringLiteral("vimSidebarHints")));
            QTest::keyClick(edit, Qt::Key_BracketLeft, Qt::ControlModifier);
            QVERIFY(edit->hasFocus());
            QCOMPARE(edit->cursorWidth(), 0);
            QCOMPARE(edit->toPlainText(), beforeHints);
            edit->selectAll();
            const auto draft = edit->toPlainText();
            QTest::keyClick(edit, Qt::Key_K, Qt::ControlModifier);
            QVERIFY(filter->hasFocus());
            QCOMPARE(edit->toPlainText(), draft);
            press(Qt::Key_Escape);
        }
        QTest::keyClick(tree, Qt::Key_K, Qt::ControlModifier);
        QVERIFY(filter->hasFocus());
        QTest::keyClicks(filter, "cha");
        QTRY_COMPARE(tree->highlightedIndex().data(SidebarItem::IdRole).toString(), QStringLiteral("channel_other"));
        QVERIFY(tree->highlightedIndex().isValid());
        QVERIFY(filter->hasFocus());
        const auto top = tree->highlightedIndex();
        QVERIFY(!tree->selectionModel()->isSelected(top));
        QCOMPARE(top.parent().data(SidebarItem::IdRole).toString(), QStringLiteral("fav"));
        QCOMPARE(top.data(SidebarItem::KindRole).toInt(), int(SidebarItem::Channel));
        press(Qt::Key_Down);
        QVERIFY(tree->highlightedIndex() != top);
        QCOMPARE(tree->getCurrentPage(), channelArea);
        press(Qt::Key_Up);
        QCOMPARE(tree->highlightedIndex(), top);
        QVERIFY(filter->hasFocus());
        QTest::keyClicks(filter, "t");
        QCOMPARE(filter->text(), QStringLiteral("chat"));
        press(Qt::Key_Escape);
        QVERIFY(tree->hasFocus());
        QCOMPARE(filter->text(), QStringLiteral("chat"));
        QVERIFY(tree->highlightedIndex().isValid());
        const auto first = tree->highlightedIndex();
        const QPersistentModelIndex favorites = first.parent();
        press(Qt::Key_Down);
        QVERIFY(tree->highlightedIndex() != first);
        QCOMPARE(tree->getCurrentPage(), channelArea);
        press(Qt::Key_Up);
        QCOMPARE(tree->highlightedIndex(), first);
        press(Qt::Key_F);
        auto* overlay = tree->findChild<QWidget*>(QStringLiteral("vimSidebarHints"));
        QVERIFY(overlay);
        // A burst invalidates the old labels immediately and queues one refresh.
        struct RefreshProbe final : QObject {
            int calls = 0;
            bool eventFilter(QObject*, QEvent* event) override
            {
                if (event->type() == QEvent::MetaCall) ++calls;
                return false;
            }
        } refresh;
        overlay->installEventFilter(&refresh);
        for (int i = 0; i < 3; ++i)
            tree->verticalScrollBar()->valueChanged(tree->verticalScrollBar()->value());
        press(Qt::Key_A);
        QCOMPARE(filter->text(), QStringLiteral("chat"));
        QCoreApplication::sendPostedEvents(overlay, QEvent::MetaCall);
        QCOMPARE(refresh.calls, 1);
        QTest::keyClick(tree, Qt::Key_BracketLeft, Qt::ControlModifier);
        QCOMPARE(filter->text(), QStringLiteral("chat"));
        press(Qt::Key_Escape);
        QVERIFY(filter->text().isEmpty());
        QVERIFY(thread->isVisible());
        tree->installEventFilter(&probe);
        const auto selected = tree->currentIndex();
        press(Qt::Key_A);
        press(Qt::Key_Down);
        QCOMPARE(probe.presses, 0);
        QCOMPARE(tree->currentIndex(), selected);
        if (!tree->highlightedIndex().isValid()) press(Qt::Key_Up);
        QVERIFY(tree->highlightedIndex().isValid());
        QCOMPARE(tree->getCurrentPage(), channelArea);
        press(Qt::Key_Escape);
        QVERIFY(!tree->highlightedIndex().isValid());
        QVERIFY(thread->isVisible());
        press(Qt::Key_G);
        press(Qt::Key_A);
        auto* activity = window.findChild<ChannelQuickList*>(QStringLiteral("unreadSidebarList"));
        QVERIFY(activity && activity->hasFocus());
        checkSidebarOutline(activity);
        {
            auto* heart = window.findChild<QPushButton*>(QStringLiteral("unreadFavoritesFilter"));
            QVERIFY(heart && heart->isVisible() && heart->isCheckable());
            QCOMPARE(heart->property(ThemeIconResourceProperty).toString(), QStringLiteral(":/icons/heart-filled"));
            const bool initial = heart->isChecked();
            heart->click();
            QCOMPARE(MLOptions::instance()->value<bool>(UNREAD_VIEW_FAVORITES, initial), !initial);
            heart->click();
            QCOMPARE(MLOptions::instance()->value<bool>(UNREAD_VIEW_FAVORITES, !initial), initial);

            SidebarTreeModel queue;
            SidebarQueueSources projection(nullptr, queue, [] {}, [](const QString&, const BackendUser&) {});
            projection.setAccounts({{account.id(), &account}});
            UnreadViewFilters filters{false, false, false, false};
            const auto before = projection.projectUnread(filters, {}, nullptr);
            filters.favorites = true;
            const auto after = projection.projectUnread(filters, {}, nullptr);
            QCOMPARE(after.count, before.count);
            QCOMPARE(after.rows.size(), before.rows.size() + 1);
            QCOMPARE(after.rows.last().entry.channelId, QStringLiteral("channel_other"));
            filters.direct = true;
            const auto combined = projection.projectUnread(filters, {}, nullptr);
            int occurrences = 0;
            for (const auto& row : combined.rows)
                if (row.entry.channelId == QStringLiteral("channel_other")) ++occurrences;
            QCOMPARE(occurrences, 1);
        }
        filter->setText(QStringLiteral("query"));
        press(Qt::Key_Slash);
        QVERIFY(filter->hasFocus());
        QVERIFY(activity->isVisible());
        QCOMPARE(filter->selectedText(), QStringLiteral("query"));
        press(Qt::Key_Escape);
        QVERIFY(activity->hasFocus());
        QCOMPARE(filter->text(), QStringLiteral("query"));
        press(Qt::Key_Escape);
        QVERIFY(filter->text().isEmpty());
        activity->installEventFilter(&probe);
        press(Qt::Key_A);
        press(Qt::Key_Return);
        QCOMPARE(probe.presses, 0);
        press(Qt::Key_G);
        press(Qt::Key_C);
        QVERIFY(tree->hasFocus());
        // Two conversations precede the category hints. Once Favorites
        // collapses, only one conversation precedes its hint.
        QVERIFY(favorites.isValid());
        QVERIFY(tree->isExpanded(favorites));
        const QPersistentModelIndex current = tree->currentIndex();
        press(Qt::Key_F);
        press(Qt::Key_D);
        QVERIFY(!tree->isExpanded(favorites));
        QVERIFY(tree->hasFocus());
        QCOMPARE(tree->currentIndex(), QModelIndex(current));
        QCOMPARE(tree->getCurrentPage(), channelArea);
        QTest::keyClick(tree, Qt::Key_F, Qt::ShiftModifier);
        press(Qt::Key_S);
        QVERIFY(tree->isExpanded(favorites));
        QVERIFY(tree->hasFocus());
        QCOMPARE(tree->currentIndex(), QModelIndex(current));
        QCOMPARE(tree->getCurrentPage(), channelArea);
        press(Qt::Key_F);
        QVERIFY(tree->findChild<QWidget*>(QStringLiteral("vimSidebarHints")));
        QTest::keyClick(tree, Qt::Key_BracketLeft, Qt::ControlModifier);
        QVERIFY(!tree->findChild<QWidget*>(QStringLiteral("vimSidebarHints")));
        press(Qt::Key_G);
        press(Qt::Key_M);
        QVERIFY(log->hasFocus());
        // A category click must leave both keyboard focus and Vim mode in the composer.
        press(Qt::Key_I);
        for (bool expanded : {false, true}) {
            tree->scrollTo(favorites);
            QTest::mouseClick(tree->viewport(), Qt::LeftButton, Qt::NoModifier,
                              tree->visualRect(favorites).center());
            QCOMPARE(tree->isExpanded(favorites), expanded);
            checkComposer(channelArea, channelComposer);
            QVERIFY(channelComposer->cursorWidth() > 0);
        }
        QTest::keyClick(channelComposer, Qt::Key_BracketLeft, Qt::ControlModifier);
        QVERIFY(log->hasFocus());
        press(Qt::Key_F);
        QVERIFY(log->findChild<QWidget*>(QStringLiteral("linkHintOverlay")));
        QTest::keyClick(log, Qt::Key_BracketLeft, Qt::ControlModifier);
        QVERIFY(!log->findChild<QWidget*>(QStringLiteral("linkHintOverlay"))->isVisible());
        QCOMPARE(composer->toPlainText(), QStringLiteral("x"));
        press(Qt::Key_G);
        press(Qt::Key_C);
        QVERIFY(tree->hasFocus());
        press(Qt::Key_Escape);
        QTRY_VERIFY(!navigation.findThread(channel->id, root));
        QTRY_VERIFY(log->hasFocus());
        checkOutline(channelArea, log);
        press(Qt::Key_F);
        QTest::keyClick(log, Qt::Key_K, Qt::ControlModifier);
        QVERIFY(filter->hasFocus());
        QTest::keyClicks(filter, "other");
        press(Qt::Key_Escape);
        {
            const auto selection = tree->selectionModel()->selectedIndexes();
            const QPersistentModelIndex result = tree->highlightedIndex();
            auto* stale = tree->itemFromIndex(result);
            QVERIFY(stale);
            const auto originalId = result.data(SidebarItem::IdRole);
            stale->setData(SidebarItem::IdRole, QStringLiteral("missing-channel"));
            QSignalSpy tabs(&routes, &AppNavigationService::tabRequested);
            for (auto key : {Qt::Key_Return, Qt::Key_F}) {
                if (key == Qt::Key_Return) press(key);
                else {
                    press(key);
                    press(Qt::Key_A);
                }
                QCOMPARE(filter->text(), QStringLiteral("other"));
                QCOMPARE(tree->highlightedIndex(), QModelIndex(result));
                QCOMPARE(tree->selectionModel()->selectedIndexes(), selection);
                QCOMPARE(tree->getCurrentPage(), channelArea);
            }
            QTest::keyClick(tree, Qt::Key_F, Qt::ShiftModifier);
            press(Qt::Key_A);
            QCOMPARE(tabs.count(), 0);
            QCOMPARE(filter->text(), QStringLiteral("other"));
            option->setValue(false);
            tree->moveHighlight();
            QTest::keyClick(tree, Qt::Key_Return);
            QCOMPARE(filter->text(), QStringLiteral("other"));
            QCOMPARE(tree->getCurrentPage(), channelArea);
            stale->setData(SidebarItem::IdRole, originalId);
            option->setValue(true);
            auto* channelSwitch = Shortcuts::option(Shortcuts::Switch);
            auto* reverseModifier = VimOptions::modifierOption();
            const auto restoreHints = qScopeGuard([=, oldSwitch = channelSwitch->value(),
                                                   oldReverse = reverseModifier->value()] {
                channelSwitch->setValue(oldSwitch);
                reverseModifier->setValue(oldReverse);
            });
            press(Qt::Key_F);
            channelSwitch->setValue(QStringLiteral("Alt+A"));
            QVERIFY(!tree->findChild<QWidget*>(QStringLiteral("vimSidebarHints")));
            routes.openThreadInTab(channel->id, root);
            QTRY_VERIFY(navigation.findThread(channel->id, root)
                        && navigation.findThread(channel->id, root)->isVisible());
            reverseModifier->setValue(int(Qt::AltModifier));
            navigation.findThread(channel->id, root)->chatLog()->setFocus();
            QTest::keyClick(QApplication::focusWidget(), Qt::Key_F, Qt::AltModifier);
            QVERIFY(tree->findChild<QWidget*>(QStringLiteral("vimSidebarHints")));
            press(Qt::Key_A);
            QCOMPARE(filter->text(), QStringLiteral("other"));
            press(Qt::Key_S);
        }
        QTRY_COMPARE(tree->getCurrentPage()->getChannel().id, QStringLiteral("channel_other"));
        QTRY_VERIFY(tree->getCurrentPage()->isVisible());
        QCOMPARE(tree->getCurrentPage()->account(), &account);
        QVERIFY(filter->text().isEmpty());
        QCOMPARE(tree->currentIndex().data(SidebarItem::IdRole).toString(), QStringLiteral("channel_other"));
        QVERIFY(tree->selectionModel()->isSelected(tree->currentIndex()));
        tree->setFocus();
        press(Qt::Key_Down);
        if (!tree->highlightedIndex().isValid()) press(Qt::Key_Up);
        QVERIFY(tree->highlightedIndex().isValid());
        QCOMPARE(tree->highlightedIndex().data(SidebarItem::KindRole).toInt(), int(SidebarItem::Category));
        const QPersistentModelIndex header = tree->highlightedIndex();
        press(Qt::Key_Return);
        QVERIFY(!tree->isExpanded(header));
        QCOMPARE(tree->highlightedIndex(), QModelIndex(header));
        QCOMPARE(tree->getCurrentPage()->getChannel().id, QStringLiteral("channel_other"));
        press(Qt::Key_Return);
        QVERIFY(tree->isExpanded(header));
        press(Qt::Key_Down);
        const QPersistentModelIndex highlighted = tree->highlightedIndex();
        const auto chosen = highlighted.data(SidebarItem::IdRole).toString();
        QSignalSpy activations(tree, &ChannelTree::channelActivated);
        QCOMPARE(tree->getCurrentPage()->getChannel().id, QStringLiteral("channel_other"));
        press(Qt::Key_Return);
        QTRY_COMPARE(tree->getCurrentPage()->getChannel().id, chosen);
        QCOMPARE(activations.count(), 1);
        QCOMPARE(tree->currentIndex(), QModelIndex(highlighted));
        QVERIFY(tree->selectionModel()->isSelected(highlighted));
        QVERIFY(!tree->highlightedIndex().isValid());
        routes.openChannel(QStringLiteral("channel_other"));
        QTRY_COMPARE(tree->getCurrentPage()->getChannel().id, QStringLiteral("channel_other"));
        auto* emptyArea = tree->getCurrentPage();
        emptyArea->chatLog()->setFocus();
        press(Qt::Key_G);
        press(Qt::Key_I);
        QVERIFY(emptyArea->composer()->hasFocus());
        press(Qt::Key_Up);
        press(Qt::Key_X);
        QVERIFY(!emptyArea->composer()->editingPost());
        QVERIFY(emptyArea->composer()->toPlainText().isEmpty());
        const int previousHeightLimit = tree->maximumHeight();
        tree->setMaximumHeight(40);
        QTRY_VERIFY(tree->verticalScrollBar()->maximum() > 0);
        tree->scrollToBottom();
        press(Qt::Key_G);
        press(Qt::Key_G);
        QVERIFY(emptyArea->composer()->hasFocus());
        QCOMPARE(tree->verticalScrollBar()->value(), tree->verticalScrollBar()->maximum());
        press(Qt::Key_G);
        press(Qt::Key_S);
        QVERIFY(tree->hasFocus());
        press(Qt::Key_G);
        press(Qt::Key_G);
        QCOMPARE(tree->verticalScrollBar()->value(), tree->verticalScrollBar()->minimum());
        QTest::keyClick(tree, Qt::Key_G, Qt::ShiftModifier);
        QCOMPARE(tree->verticalScrollBar()->value(), tree->verticalScrollBar()->maximum());
        QVERIFY(tree->hasFocus());
        tree->setMaximumHeight(previousHeightLimit);
        option->setValue(false);
        QVERIFY(!window.findChild<QWidget*>(QStringLiteral("vimZone")));
        QTest::keyClick(emptyArea->chatLog(), Qt::Key_F, Qt::AltModifier);
        QVERIFY(!tree->findChild<QWidget*>(QStringLiteral("vimSidebarHints")));
        QVERIFY(!emptyArea->chatLog()->findChild<QWidget*>(QStringLiteral("linkHintOverlay")));
        tree->setFocus();
        const int before = probe.presses;
        press(Qt::Key_A);
        QCOMPARE(probe.presses, before + 1);
        filter->setFocus();
        QTest::keyClicks(filter, "chat");
        press(Qt::Key_Down);
        QVERIFY(filter->hasFocus());
        QCOMPARE(tree->highlightedIndex().data(SidebarItem::KindRole).toInt(), int(SidebarItem::Category));
        press(Qt::Key_Down);
        // The recently opened group also appears in Direct Messages.
        QCOMPARE(tree->highlightedIndex().parent().data(SidebarItem::IdRole).toString(), QStringLiteral("dm"));
        if (tree->highlightedIndex().data(SidebarItem::IdRole).toString() == QStringLiteral("channel_other"))
            press(Qt::Key_Down);
        QCOMPARE(tree->highlightedIndex().data(SidebarItem::IdRole).toString(), QStringLiteral("channel"));
        QCOMPARE(tree->getCurrentPage()->getChannel().id, QStringLiteral("channel_other"));
        QVERIFY(filter->hasFocus());
        QTest::keyClick(filter, Qt::Key_Enter, Qt::KeypadModifier);
        QTRY_COMPARE(tree->getCurrentPage()->getChannel().id, QStringLiteral("channel"));
        QVERIFY(filter->text().isEmpty());

        option->setValue(true);
        tree->setFocus();
        auto* stack = window.findChild<QStackedWidget*>("chatAreaStackedWidget");
        QVERIFY(stack);
        server.collectionFixture = true;
        for (auto key : {Qt::Key_D, Qt::Key_S, Qt::Key_M}) {
            press(Qt::Key_G);
            QTest::keyClick(QApplication::focusWidget(), key, Qt::ShiftModifier);
            auto* collection = qobject_cast<PostCollectionView*>(stack->currentWidget());
            QVERIFY(collection);
            QCOMPARE(collection->viewMode(), key == Qt::Key_D ? PostCollectionView::Mode::Drafts
                : key == Qt::Key_S ? PostCollectionView::Mode::Saved : PostCollectionView::Mode::RecentMentions);
            QCOMPARE(collection->account(), &account);
            QVERIFY(collection->vimList());
            QTRY_VERIFY(collection->vimList()->hasFocus());
            auto* collectionOutline = collection->findChild<QWidget*>("vimZone", Qt::FindDirectChildrenOnly);
            checkPaneEdges(collectionOutline);
            QVERIFY(collectionOutline);
            QCOMPARE(collectionOutline->geometry().bottom(), collection->rect().bottom());
            if (key != Qt::Key_D) {
                QTRY_VERIFY(collection->vimList()->itemCount() == 1);
                QTRY_VERIFY(collection->vimList()->itemWidget(0));
                auto* row = collection->vimList()->itemWidget(0);
                for (auto* button : row->findChildren<QPushButton*>(QString(), Qt::FindDirectChildrenOnly))
                    QVERIFY(button->property(ThemeIconResourceProperty).toString() != QStringLiteral(":/icons/trash"));
                auto* message = row->findChild<PostWidget*>();
                QVERIFY(message);
                message->setHovered(true, true);
                auto* bookmark = collection->vimList()->findChild<QPushButton*>("postSaveButton");
                QVERIFY(bookmark);
                QVERIFY(!collection->findChild<QPushButton*>("postUnpinButton"));
                QCOMPARE(bookmark->toolTip(), key == Qt::Key_S ? QStringLiteral("Remove from saved")
                                                              : QStringLiteral("Save message"));
                if (key == Qt::Key_S) {
                    bookmark->click();
                    QTRY_COMPARE(collection->vimList()->itemCount(), 0);
                }
            }
            press(Qt::Key_F);
            auto* hints = collection->findChild<QWidget*>("linkHintOverlay");
            QVERIFY(hints && hints->isVisible());
            QTest::keyClick(collection->vimList(), Qt::Key_BracketLeft, Qt::ControlModifier);
            QVERIFY(!hints->isVisible());
        }
        auto* personal = backend.getStorage().addDirectChannel(
            {{"id", "personal"}, {"name", "user__user"}, {"type", "D"}});
        QVERIFY(personal);
        press(Qt::Key_G);
        QTest::keyClick(QApplication::focusWidget(), Qt::Key_P, Qt::ShiftModifier);
        QTRY_VERIFY(tree->getCurrentPage() && &tree->getCurrentPage()->getChannel() == personal);
        QTRY_VERIFY(tree->getCurrentPage()->chatLog()->hasFocus());

        // Earlier composer exercises can leave other drafts ahead of this target.
        for (const auto& oldDraft : account.drafts().drafts())
            account.drafts().removeDraftByKey(oldDraft.key());
        account.drafts().updateDraft(channel->id, rootId(102), QStringLiteral("Thread draft"), {});
        press(Qt::Key_G);
        QTest::keyClick(QApplication::focusWidget(), Qt::Key_D, Qt::ShiftModifier);
        auto* drafts = qobject_cast<PostCollectionView*>(stack->currentWidget());
        QVERIFY(drafts);
        QTRY_VERIFY(drafts->vimList()->hasFocus());
        QTRY_VERIFY(drafts->vimList()->itemWidget(0) && drafts->vimList()->itemWidget(0)->isVisible());
        auto* draftTitle = drafts->vimList()->itemWidget(0)->findChild<QAbstractButton*>("collectionTitle");
        QVERIFY(draftTitle);
        QTRY_VERIFY(!draftTitle->visibleRegion().isEmpty());
        QCOMPARE(drafts->vimList()->itemCount(), 1);
        QSignalSpy draftJump(drafts, &PostCollectionView::draftActivated);
        auto* tabs = window.findChild<QTabBar*>("navigationTabs");
        QVERIFY(tabs);
        const int beforeTabs = tabs->count();
        QTest::qWait(100);
        QTest::keyClick(drafts->vimList(), Qt::Key_F, Qt::ShiftModifier);
        press(Qt::Key_A);
        QCOMPARE(draftJump.size(), 1);
        QCOMPARE(draftJump.first().at(1).toString(), rootId(102));
        QTRY_COMPARE(tabs->count(), beforeTabs + 1);
        auto* opened = navigation.findThreadForAccount(account, channel->id, rootId(102));
        QVERIFY(opened && opened->isVisible());
        QTRY_COMPARE(opened->composer()->toPlainText(), QStringLiteral("Thread draft"));
        QTRY_VERIFY(opened->composer()->hasFocus());
        press(Qt::Key_X);
        QVERIFY(opened->composer()->toPlainText().contains(QLatin1Char('x')));
        const auto editedDraft = opened->composer()->toPlainText();
        // Finish deferred tab presentation before testing a click on the active tab.
        QCoreApplication::processEvents();
        QTest::mouseClick(opened->composer()->viewport(), Qt::LeftButton);
        QVERIFY(opened->composer()->hasFocus());
        const auto tabCenter = tabs->tabRect(tabs->currentIndex()).center();
        QTest::mouseClick(tabs, Qt::LeftButton, {}, tabCenter);
        QTRY_VERIFY(opened->chatLog()->hasFocus());
        QCOMPARE(opened->composer()->toPlainText(), editedDraft);
        QTest::keyClick(QApplication::focusWidget(), Qt::Key_O, Qt::ControlModifier);
        QTRY_VERIFY(drafts->isVisible());
        QVERIFY(!tabs->isVisible());
        for (int i = 0; i < 14; ++i)
            account.drafts().updateDraft(channel->id, rootId(103 + i), QStringLiteral("Draft %1").arg(i), {});
        press(Qt::Key_G);
        QTest::keyClick(QApplication::focusWidget(), Qt::Key_D, Qt::ShiftModifier);
        QTRY_VERIFY(drafts->vimList()->hasFocus());
        auto* draftScroll = drafts->vimList()->verticalScrollBar();
        QTRY_VERIFY(draftScroll->maximum() > 0);
        drafts->vimList()->scrollToIndex(0, LongListWidget::Alignment::Top);
        QTRY_COMPARE(draftScroll->value(), 0);
        press(Qt::Key_J);
        QTRY_VERIFY(draftScroll->value() > 0);
        QTest::keyClick(drafts->vimList(), Qt::Key_G, Qt::ShiftModifier);
        QTRY_VERIFY(drafts->vimList()->isAtEnd());
        press(Qt::Key_Up);
        QTRY_VERIFY(!drafts->vimList()->isAtEnd());
    }

    void escapeClosesVisibleThreadWithoutDiscardingDrafts()
    {
        Server server;
        server.channelRootCount = 3;
        server.startupChannels = true;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        MLOptions::instance()->setValue(sessionKey(serverBaseUrl(server)), QByteArray());
        SingleAccountTestSession fixture(QStringLiteral("escape-thread-fixture"));
        auto& [manager, account, backendSession, backend] = fixture;
        backend.networkSession().setHost(serverBaseUrl(server));
        QVERIFY(AccountTestSession::seedLoginUser(backend, QJsonObject{{"id", "user"}, {"username", "tester"}}));

        QSystemTrayIcon tray;
        MainWindow window(nullptr, tray);
        QVERIFY(attachSnapshotFixture(window, account));
        window.resize(1100, 700);
        window.show();
        window.activateWindow();
        QTRY_VERIFY(window.isActiveWindow());
        QTRY_VERIFY(backend.getStorage().getChannelById("channel"));
        auto* channel = backend.getStorage().getChannelById("channel");
        auto& navigation = NavigationUiController::instance(window);
        auto& routes = account.navigation();
        routes.openChannel(channel->id);
        auto* tree = window.findChild<ChannelTree*>(QStringLiteral("channelList"));
        QVERIFY(tree);
        QTRY_VERIFY(tree->getCurrentPage());
        auto* channelArea = tree->getCurrentPage();
        auto* channelComposer = channelArea->findChild<OutgoingPostCreator*>();
        QVERIFY(channelComposer);

        const auto root = rootId(101);
        routes.openThread(channel->id, root);
        QTRY_VERIFY(navigation.findThread(channel->id, root));
        auto* thread = navigation.findThread(channel->id, root);
        auto* composer = thread->findChild<OutgoingPostCreator*>();
        QVERIFY(composer);
        QTRY_VERIFY(channel->postIdToPost.contains(root));
        composer->setPlainText(QStringLiteral("Thread draft"));
        composer->setProperty(PostProps::ReplyToPostId, root);
        thread->chatLog()->setFocus();
        QTRY_VERIFY(thread->chatLog()->hasFocus());
        struct FocusObserver final : QObject {
            Qt::FocusReason reason = Qt::NoFocusReason;
            bool eventFilter(QObject*, QEvent* event) override
            {
                if (event->type() == QEvent::FocusIn)
                    reason = static_cast<QFocusEvent*>(event)->reason();
                return false;
            }
        } observer;
        composer->installEventFilter(&observer);
        composer->focusForTyping();
        QTRY_VERIFY(composer->hasFocus());
        QCOMPARE(observer.reason, Qt::OtherFocusReason);
        composer->removeEventFilter(&observer);
        auto* previewRow = thread->findChild<QWidget*>(QStringLiteral("composerContextPreviewRow"));
        auto* composerLayout = thread->findChild<QLayout*>(QStringLiteral("composerLayout"));
        auto* editorRow = thread->findChild<QLayout*>(QStringLiteral("composerEditorRow"));
        auto* send = thread->findChild<QWidget*>(QStringLiteral("sendButton"));
        QVERIFY(previewRow && composerLayout && editorRow && send);
        QTRY_VERIFY(previewRow->isVisible());
        QCOMPARE(composer->frameWidth(), 0);
        QTRY_COMPARE(previewRow->geometry().right(), send->geometry().right());
        QTRY_COMPARE(editorRow->geometry().top() - previewRow->geometry().bottom() - 1,
                     composerLayout->contentsMargins().top());
        QTest::keyClick(composer, Qt::Key_Escape);
        QVERIFY(composer->property(PostProps::ReplyToPostId).toString().isEmpty());
        QVERIFY(previewRow->isHidden());
        QCOMPARE(composer->toPlainText(), QStringLiteral("Thread draft"));
        QCOMPARE(navigation.findThread(channel->id, root), thread);

        // The first idle Escape focuses the relevant timeline; Return
        // restores focus only after release and must not submit the draft.
        auto* channelLog = channelArea->findChild<ChatLogWidget*>();
        QVERIFY(channelLog);
        channelComposer->setPlainText(QStringLiteral("Channel draft"));
        auto* threadLog = thread->findChild<ChatLogWidget*>();
        QVERIFY(threadLog);
        QTRY_VERIFY(channelLog->source()->indexOfPost(channelPostId(1)) >= 0);
        QTRY_VERIFY(channelLog->source()->indexOfPost(channelPostId(2)) >= 0);
        QTRY_VERIFY(threadLog->source()->indexOfPost(replyId(101, 2)) >= 0);
        channelLog->beginMessageSelectionDrag(channelPostId(1), channelPostId(2));
        channelLog->finishMessageSelectionDrag();
        threadLog->beginMessageSelectionDrag(replyId(101, 1), replyId(101, 2));
        threadLog->finishMessageSelectionDrag();
        QVERIFY(channelLog->isMessageSelectionMode());
        QVERIFY(threadLog->isMessageSelectionMode());
        channelComposer->setFocus();
        QTRY_VERIFY(channelComposer->hasFocus());
        QTest::keyClick(channelComposer, Qt::Key_Escape);
        QVERIFY(!channelLog->isMessageSelectionMode());
        QVERIFY(threadLog->isMessageSelectionMode());
        QVERIFY(channelComposer->hasFocus());
        QKeyEvent heldEscape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier, QString(), true);
        QApplication::sendEvent(channelComposer, &heldEscape);
        QVERIFY(threadLog->isMessageSelectionMode());
        threadLog->setFocus();
        QTRY_VERIFY(threadLog->hasFocus());
        QTest::keyClick(threadLog, Qt::Key_Escape);
        QVERIFY(!threadLog->isMessageSelectionMode());
        QCoreApplication::processEvents();
        QCOMPARE(navigation.findThread(channel->id, root), thread);
        QCOMPARE(composer->toPlainText(), QStringLiteral("Thread draft"));

        channelComposer->setFocus();
        QTest::keyClick(channelComposer, Qt::Key_Escape);
        QTRY_VERIFY(channelLog->hasFocus());
        QCOMPARE(navigation.findThread(channel->id, root), thread);
        QCOMPARE(channelComposer->toPlainText(), QStringLiteral("Channel draft"));
        QTest::keyPress(channelLog, Qt::Key_Return);
        QKeyEvent repeat(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier,
                         QStringLiteral("\r"), true);
        QApplication::sendEvent(channelLog, &repeat);
        QVERIFY(channelLog->hasFocus());
        QTest::keyRelease(channelLog, Qt::Key_Return);
        QTRY_VERIFY(channelComposer->hasFocus());
        QCOMPARE(channelComposer->toPlainText(), QStringLiteral("Channel draft"));
        QTest::keyClick(channelComposer, Qt::Key_Escape);
        QTRY_VERIFY(channelLog->hasFocus());
        QTest::keyClick(channelLog, Qt::Key_Escape);
        QTRY_VERIFY(!navigation.findThread(channel->id, root));
        QCOMPARE(channelComposer->toPlainText(), QStringLiteral("Channel draft"));

        // Reading mode is available even when no thread is visible.
        channelComposer->setFocus();
        QTRY_VERIFY(channelComposer->hasFocus());
        QTest::keyClick(channelComposer, Qt::Key_Escape);
        QTRY_VERIFY(channelLog->hasFocus());
        QTest::keyClick(channelLog, Qt::Key_Return);
        QTRY_VERIFY(channelComposer->hasFocus());
        QCOMPARE(channelComposer->toPlainText(), QStringLiteral("Channel draft"));

        routes.openThread(channel->id, root);
        QTRY_VERIFY(navigation.findThread(channel->id, root));
        thread = navigation.findThread(channel->id, root);
        composer = thread->findChild<OutgoingPostCreator*>();
        QVERIFY(composer);
        QTRY_COMPARE(composer->toPlainText(), QStringLiteral("Thread draft"));
        auto* log = thread->findChild<ChatLogWidget*>();
        QVERIFY(log);
        log->setFocus();
        QTRY_VERIFY(log->hasFocus());
        QTest::keyClick(log, Qt::Key_Escape);
        QTRY_VERIFY(!navigation.findThread(channel->id, root));
        QTRY_VERIFY(channelLog->hasFocus());
        QTest::keyClick(QApplication::focusWidget(), Qt::Key_Return);
        QTRY_VERIFY(channelComposer->hasFocus());
        QCOMPARE(channelComposer->toPlainText(), QStringLiteral("Channel draft"));

        routes.openThread(channel->id, root);
        QTRY_VERIFY(navigation.findThread(channel->id, root));
        thread = navigation.findThread(channel->id, root);
        auto* closeButton = thread->findChild<QToolButton*>(QStringLiteral("threadCloseButton"));
        QVERIFY(closeButton && closeButton->isVisible());
        tree->setFocus();
        QTRY_VERIFY(tree->hasFocus());
        QTest::mouseClick(closeButton, Qt::LeftButton);
        QTRY_VERIFY(!navigation.findThread(channel->id, root));
        QTRY_VERIFY(channelLog->hasFocus());

        // A thread tab uses the existing close-tab path, leaving the channel.
        routes.openThreadInTab(channel->id, root);
        QTRY_VERIFY(navigation.findThread(channel->id, root));
        thread = navigation.findThread(channel->id, root);
        QVERIFY(thread->property("threadTabbed").toBool());
        composer = thread->findChild<OutgoingPostCreator*>();
        QVERIFY(composer);
        composer->setFocus();
        QTRY_VERIFY(composer->hasFocus());
        QTest::keyClick(composer, Qt::Key_Escape);
        auto* tabLog = thread->findChild<ChatLogWidget*>();
        QVERIFY(tabLog);
        QTRY_VERIFY(tabLog->hasFocus());
        QCOMPARE(navigation.findThread(channel->id, root), thread);
        QTest::keyClick(tabLog, Qt::Key_Escape);
        QTRY_VERIFY(!navigation.findThread(channel->id, root));
        QTRY_VERIFY(channelArea->isVisible());
        QTRY_VERIFY(channelLog->hasFocus());

        // Detached threads close their own window, not the main channel.
        auto* detached = new ChatArea(&account, *channel, rootId(102), nullptr);
        detached->setProperty("threadDetached", true);
        navigation.presentThread(detached);
        QTRY_VERIFY(detached->isVisible());
        auto* detachedComposer = detached->findChild<OutgoingPostCreator*>();
        QVERIFY(detachedComposer);
        QTest::keyClick(detachedComposer, Qt::Key_Escape);
        QCOMPARE(navigation.findThread(channel->id, rootId(102)), detached);
        auto* detachedLog = detached->findChild<ChatLogWidget*>();
        QVERIFY(detachedLog);
        QTest::keyClick(detachedLog, Qt::Key_Escape);
        QTRY_VERIFY(!navigation.findThread(channel->id, rootId(102)));
        QVERIFY(window.isVisible() && channelArea->isVisible());
    }

    void searchButtonLeavesOnlySearchVisibleWhenClosingDm()
    {
        Server server;
        server.startupChannels = true;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        SingleAccountTestSession fixture(QStringLiteral("dm-search"));
        auto& account = fixture.account;
        auto& backend = fixture.backend;
        backend.networkSession().setHost(serverBaseUrl(server));
        auto& storage = backend.getStorage();
        QVERIFY(AccountTestSession::seedLoginUser(backend, {{"id", "user"}, {"username", "tester"}}));
        QSystemTrayIcon tray;
        MainWindow window(nullptr, tray);
        QVERIFY(attachSnapshotFixture(window, account));
        window.resize(960, 600);
        window.show();
        window.activateWindow();
        QTRY_VERIFY(window.isActiveWindow());
        auto* tree = window.findChild<ChannelTree*>("channelList");
        auto* stack = window.findChild<QStackedWidget*>("chatAreaStackedWidget");
        auto* button = window.findChild<QToolButton*>("searchButton");
        QVERIFY(tree && stack && button);
        window.showChannelsSidebar();
        QTRY_VERIFY(tree->isVisible() && button->isEnabled());
        QTRY_VERIFY(account.conversations().teamState("team")
                    && account.conversations().teamState("team")->category("dm"));
        QVERIFY(storage.addDirectChannel({{"id", "personal"}, {"name", "user__user"}, {"type", "D"}}));
        QVERIFY(storage.addUser({{"id", "peer"}, {"username", "peer"}}));
        auto* dm = storage.addDirectChannel({{"id", "dm-a"}, {"name", "peer__user"}, {"type", "D"}});
        QVERIFY(dm);
        QVERIFY(tree->openChannelForAccount(dm->id, account.id()));
        QTRY_VERIFY(tree->getCurrentPage() && &tree->getCurrentPage()->getChannel() == dm);
        auto* area = tree->getCurrentPage();
        auto* composer = area->findChild<OutgoingPostCreator*>();
        auto* log = area->findChild<ChatLogWidget*>();
        QVERIFY(composer && log && log->source());

        // Force the focus path that otherwise depends on the platform and tab order.
        button->setFocusPolicy(Qt::TabFocus);
        QWidget::setTabOrder(composer, tree);
        composer->setFocus();
        QTRY_VERIFY(composer->hasFocus());
        QSignalSpy activations(&ChannelPageHost::instance(*stack), &ChannelPageHost::channelActivated);
        QTest::mouseClick(button, Qt::LeftButton);
        auto* search = qobject_cast<PostCollectionView*>(stack->currentWidget());
        QVERIFY(search && search->viewMode() == PostCollectionView::Mode::Search);
        auto* input = search->findChild<QTextEdit*>("messageSearchEdit");
        QVERIFY(input);
        window.resize(1080, 680);
        QTRY_VERIFY(input->isVisible() && input->hasFocus());
        QCOMPARE(activations.size(), 0);
        QVERIFY(!tree->currentItem());
        QVERIFY(area->isHidden() && !log->source());
        // A nested activation can leave Personal visible even when the original
        // DM is hidden and currentWidget() correctly reports Search.
        for (int i = 0; i < stack->count(); ++i)
            QCOMPARE(stack->widget(i)->isVisible(), stack->widget(i) == search);

        auto* vim = VimOptions::enabled();
        const auto previous = vim->value();
        const auto restoreVim = qScopeGuard([&] { vim->setValue(previous); });
        vim->setValue(false);
        QTest::keyClick(input, Qt::Key_Return);
        QVERIFY(input->hasFocus());
        vim->setValue(true);
        QTest::mouseClick(button, Qt::LeftButton);
        QTRY_VERIFY(input->hasFocus());
        QTRY_VERIFY(input->findChild<QWidget*>("vimZone"));
        server.collectionFixture = true;
        QTest::keyClicks(input, "find");
        QTest::keyClick(input, Qt::Key_Escape);
        auto* results = search->vimList();
        QVERIFY(results && results->hasFocus());
        checkPaneEdges(search->findChild<QWidget*>("vimZone", Qt::FindDirectChildrenOnly));
        QCOMPARE(input->toPlainText(), QStringLiteral("find"));
        QTest::keyPress(results, Qt::Key_I);
        QVERIFY(input->hasFocus());
        QKeyEvent repeat(QEvent::KeyPress, Qt::Key_I, Qt::NoModifier, QStringLiteral("i"), true);
        QApplication::sendEvent(input, &repeat);
        QTest::keyRelease(input, Qt::Key_I);
        QCOMPARE(input->toPlainText(), QStringLiteral("find"));
        auto* editor = dynamic_cast<InteractiveTextEdit*>(input);
        QVERIFY(editor);
        input->selectAll();
        QTest::keyClicks(input, "in:");
        QTRY_VERIFY(editor->completionPopupVisible());
        QTest::keyClick(input, Qt::Key_Escape);
        QVERIFY(!editor->completionPopupVisible());
        QVERIFY(input->hasFocus());
        input->setPlainText(QStringLiteral("find"));
        QTest::keyClick(input, Qt::Key_Return);
        QTRY_COMPARE(results->itemCount(), 1);
        QTRY_VERIFY(results->itemWidget(0));
        QVERIFY(results->hasFocus());
        auto* result = results->itemWidget(0);
        auto* title = result->findChild<QAbstractButton*>("collectionTitle");
        QVERIFY(title && title->isVisible() && !title->text().isEmpty());
        auto* message = result->findChild<PostWidget*>();
        QVERIFY(message && message->menuHintAnchor());
        {
            const char* key = "_matterleast_effectiveColorScheme";
            const auto saved = qApp->property(key);
            const auto original = results->palette();
            const auto restore = qScopeGuard([&] {
                qApp->setProperty(key, saved);
                results->setPalette(original);
            });
            const auto mixed = AppearancePalette::builtinForScheme(QStringLiteral("mattermostish"));
            qApp->setProperty(key, QStringLiteral("mattermostish"));
            results->setPalette(mixed.widgetPalette());
            QCOMPARE(title->palette().color(QPalette::WindowText), mixed.selection.messageText);
            QCOMPARE(title->palette().color(QPalette::Base), mixed.chat.background);
            auto* excerpt = static_cast<CollectionRow*>(result)->excerpt;
            QVERIFY(excerpt);
            QCOMPARE(excerpt->palette().color(QPalette::PlaceholderText), QColor("#686c77"));
            const auto image = title->grab().toImage();
            bool readable = false;
            for (int y = 0; y < image.height() && !readable; ++y)
                for (int x = 0; x < image.width(); ++x)
                    if (image.pixelColor(x, y).alpha() > 200 && image.pixelColor(x, y).rgb() == mixed.selection.messageText.rgb())
                        readable = true;
            QVERIFY(readable);
        }
        const auto buttons = result->findChildren<QPushButton*>(QString(), Qt::FindDirectChildrenOnly);
        QCOMPARE(buttons.size(), 1);
        QCOMPARE(buttons.first()->property(ThemeIconResourceProperty).toString(),
                 QStringLiteral(":/icons/message-balloon"));
        QTest::keyClick(results, Qt::Key_F);
        QTRY_VERIFY(results->findChild<QWidget*>("linkHintOverlay"));
        QTest::keyClick(results, Qt::Key_Escape);
        QCOMPARE(stack->currentWidget(), search);
        QTest::keyClick(results, Qt::Key_Escape);
        QTRY_VERIFY(stack->currentWidget() != search);
    }

    void findShortcutUsesFocusedConversationAndSearchesOlderReplies()
    {
        Server server;
        server.startupChannels = true;
        server.replyCount = 70;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        SingleAccountTestSession fixture(QStringLiteral("find-fixture"));
        auto& [manager, account, backendSession, backend] = fixture;
        backend.networkSession().setHost(serverBaseUrl(server));
        QVERIFY(AccountTestSession::seedLoginUser(backend, QJsonObject{{"id", "user"}, {"username", "tester"}}));

        QSystemTrayIcon tray;
        MainWindow window(nullptr, tray);
        QVERIFY(attachSnapshotFixture(window, account));
        window.resize(1100, 700);
        window.show();
        window.activateWindow();
        QTRY_VERIFY(window.isActiveWindow());
        QTRY_VERIFY(backend.getStorage().getChannelById("channel"));
        auto* channel = backend.getStorage().getChannelById("channel");
        auto& navigation = NavigationUiController::instance(window);
        auto& routes = account.navigation();
        routes.openChannel(channel->id);
        auto* tree = window.findChild<ChannelTree*>(QStringLiteral("channelList"));
        QVERIFY(tree);
        QTRY_VERIFY(tree->getCurrentPage());
        auto* channelArea = tree->getCurrentPage();
        auto* channelComposer = channelArea->findChild<OutgoingPostCreator*>();
        QVERIFY(channelComposer);
        channelComposer->setFocus();
        QTRY_VERIFY(channelComposer->hasFocus());
        QTest::keyClick(channelComposer, Qt::Key_K, Qt::ControlModifier);
        auto* filter = window.findChild<QLineEdit*>(QStringLiteral("sidebarChannelFilter"));
        QVERIFY(filter);
        QTRY_VERIFY(filter->hasFocus());
        channelComposer->setFocus();
        QTest::keyClick(channelComposer, Qt::Key_F, Qt::ControlModifier);
        QTRY_VERIFY(window.findChild<QTextEdit*>(QStringLiteral("messageSearchEdit")));
        auto* channelSearch = window.findChild<QTextEdit*>(QStringLiteral("messageSearchEdit"));
        QTRY_VERIFY(channelSearch->isVisible() && channelSearch->hasFocus());
        QVERIFY(channelSearch->toPlainText().startsWith(QStringLiteral("in:")));

        routes.openChannel(channel->id);
        QTRY_VERIFY(channelArea->isVisible());
        const auto root = rootId(101);
        routes.openThread(channel->id, root);
        QTRY_VERIFY(navigation.findThread(channel->id, root));
        auto* thread = navigation.findThread(channel->id, root);
        auto* composer = thread->findChild<OutgoingPostCreator*>();
        QVERIFY(composer);
        composer->setFocus();
        QTRY_VERIFY(composer->hasFocus());
        QTest::keyClick(composer, Qt::Key_F, Qt::ControlModifier);
        QTRY_VERIFY(thread->findChild<QLineEdit*>(QStringLiteral("threadFindInput")));
        auto* input = thread->findChild<QLineEdit*>(QStringLiteral("threadFindInput"));
        QTRY_VERIFY(input->isVisible() && input->hasFocus());
        QVERIFY(!channelSearch->isVisible());
        auto* log = thread->findChild<ChatLogWidget*>();
        QVERIFY(log);
        const auto olderReply = replyId(101, 19);
        QVERIFY(!log->findPost(olderReply));
        input->setText(QStringLiteral("discard this query"));
        QTest::keyClick(input, Qt::Key_Return);
        input->setText(QStringLiteral("post 1"));
        QTest::keyClick(input, Qt::Key_Return);
        auto* status = thread->findChild<QLabel*>(QStringLiteral("threadFindStatus"));
        QVERIFY(status);
        QTRY_VERIFY(status->text().startsWith(QStringLiteral("Match 1")));
        QTRY_VERIFY(log->findPost(olderReply));
        QVERIFY(input->hasFocus());
        QTest::keyClick(input, Qt::Key_Return);
        QTRY_VERIFY(status->text().startsWith(QStringLiteral("Match 2")));

        QTest::keyClick(input, Qt::Key_Escape);
        QTRY_VERIFY(!input->isVisible());
        const auto* menu = thread->headerActionsMenu();
        QVERIFY(menu);
        auto* findAction = menu->findChild<QAction*>(QStringLiteral("searchConversationAction"));
        QVERIFY(findAction);
        findAction->trigger();
        QTRY_VERIFY(input->isVisible() && input->hasFocus());

        QTest::keyClick(input, Qt::Key_Escape);
        QTRY_VERIFY(!input->isVisible());
        QCOMPARE(thread->window(), static_cast<QWidget*>(&window));

        const auto tabRoot = rootId(102);
        routes.openThreadInTab(channel->id, tabRoot);
        QTRY_VERIFY(navigation.findThread(channel->id, tabRoot));
        auto* tabbed = navigation.findThread(channel->id, tabRoot);
        QVERIFY(tabbed->property("threadTabbed").toBool());
        QCOMPARE(tabbed->window(), static_cast<QWidget*>(&window));
        auto* tabComposer = tabbed->findChild<OutgoingPostCreator*>();
        QVERIFY(tabComposer);
        tabComposer->setFocus();
        QTRY_VERIFY(tabComposer->hasFocus());
        QTest::keyClick(tabComposer, Qt::Key_F, Qt::ControlModifier);
        QTRY_VERIFY(tabbed->findChild<QLineEdit*>(QStringLiteral("threadFindInput")));
        QVERIFY(tabbed->findChild<QLineEdit*>(QStringLiteral("threadFindInput"))->hasFocus());
    }

    void channelTopicMovesBetweenTitleAndSecondRow()
    {
        SingleAccountTestSession fixture(QStringLiteral("fixture-account"));
        AccountTestSession::seedLoginUser(fixture.backend, {{"id", "user"}, {"username", "user-a"}});
        auto* group = fixture.account.storage()->addGroupChannel({{"id", "group"}, {"type", "G"}});
        QVERIFY(group);
        ChatArea area(&fixture.account, *group, QString(), false);
        auto* title = area.findChild<QLabel*>("titleLabel");
        auto* topic = area.findChild<ChannelHeaderTextLabel*>("statusLabel");
        auto* separator = area.findChild<QLabel*>("topicSeparator");
        QVERIFY(title && topic && separator);
        title->setText(QStringLiteral("Channel A"));
        topic->setText(QStringLiteral("Topic A · Topic B · Topic C · Topic D\n")
                       + QString(500, QLatin1Char('x')));
        const int wide = topic->previewWidth() + 600;
        area.resize(wide, 600);
        area.show();
        QTRY_VERIFY(separator->isVisible());
        QTRY_VERIFY(topic->x() > title->geometry().right()
                    && topic->geometry().contains(topic->x(), title->geometry().center().y())
                    && topic->width() >= topic->previewWidth());
        QCOMPARE(separator->text(), QStringLiteral("·"));
        QCOMPARE(topic->indent(), 0);
        const auto baseline = [](QLabel* label) {
            const auto metrics = label->fontMetrics();
            return label->y() + label->contentsRect().center().y()
                + (metrics.ascent() - metrics.descent()) / 2;
        };
        QVERIFY(qAbs(baseline(title) - baseline(topic)) <= 1);
        const int leftGap = separator->x() + separator->contentsRect().left()
            - title->geometry().right() - 1;
        const int rightGap = topic->x() + topic->contentsRect().left()
            - separator->x() - separator->contentsRect().right() - 1;
        QVERIFY(qAbs(leftGap - rightGap) <= 1);
        auto* bookmarks = area.findChild<QWidget*>("channelBookmarkBar");
        QVERIFY(bookmarks);
        const int timelineTop = headerToolbarHeight(topic->font());
        const int fullHeight = conversationHeaderHeight(topic->font());
        QTRY_COMPARE(area.chatLog()->y(), timelineTop);
        bookmarks->show();
        QCOMPARE(bookmarks->property(ButtonZoneProperty).toInt(), int(ButtonZone::Header));
        QCOMPARE(bookmarks->palette().color(QPalette::ButtonText), topic->parentWidget()->palette().color(QPalette::ButtonText));
        QTRY_COMPARE(bookmarks->y(), timelineTop);
        QTRY_COMPARE(area.chatLog()->y(), fullHeight);
        bookmarks->hide();
        QTRY_COMPARE(area.chatLog()->y(), timelineTop);

        area.resize(topic->previewWidth(), 600);
        QTRY_VERIFY(!separator->isVisible());
        QTRY_VERIFY(topic->y() > title->geometry().bottom());
        QTRY_COMPARE(area.chatLog()->y(), fullHeight);
        area.resize(wide, 600);
        QTRY_VERIFY(separator->isVisible());
        QTRY_COMPARE(area.chatLog()->y(), timelineTop);
        topic->setText(QString());
        QTRY_VERIFY(!separator->isVisible());
        QVERIFY(topic->isHidden());
        QTRY_COMPARE(area.chatLog()->y(), timelineTop);
    }

    void delayedHeaderControlsKeepTimelinePosition()
    {
        SingleAccountTestSession fixture(QStringLiteral("fixture-account"));
        auto& storage = *fixture.account.storage();
        AccountTestSession::seedLoginUser(fixture.backend, {{"id", "user"}, {"username", "user-a"}});
        auto* group = storage.addGroupChannel({{"id", "group"}, {"type", "G"}, {"header", "Topic"}});
        auto* dm = storage.addDirectChannel({{"id", "direct"}, {"name", "peer__user"}, {"type", "D"}});
        QVERIFY(group && dm);
        auto* option = MLOptions::instance()->optionObject<QString>(INTERFACE_FONT, QString());
        const auto saved = option->value();
        const auto original = QApplication::font();
        const auto restore = qScopeGuard([&] {
            QApplication::setFont(original);
            option->setValue(saved);
        });
        for (auto* channel : {group, dm}) {
            ChatArea area(&fixture.account, *channel, QString(), false);
            area.resize(800, 600);
            auto* list = area.chatLog();
            auto* header = area.findChild<QLayout*>("headerLayout");
            QVERIFY(header);
            const QStringList controls = channel == dm ? QStringList{"userAvatar"}
                                                       : QStringList{"usersButton", "pinnedPostsButton"};
            for (int points : {10, 20, 10}) {
                area.hide();
                QFont font = original;
                font.setPointSize(points);
                QApplication::setFont(font);
                option->setValue(font.toString());
                area.show();
                QCoreApplication::processEvents();
                const int top = list->y();
                const int height = header->geometry().height();
                struct MoveTracker final : QObject {
                    bool moved = false;
                    bool eventFilter(QObject*, QEvent* event) override
                    {
                        if (event->type() == QEvent::Move) {
                            auto* move = static_cast<QMoveEvent*>(event);
                            moved |= move->pos().y() != move->oldPos().y();
                        }
                        return false;
                    }
                } tracker;
                list->installEventFilter(&tracker);
                for (const auto& name : controls) {
                    auto* control = area.findChild<QWidget*>(name);
                    QVERIFY(control);
                    if (auto* button = qobject_cast<QToolButton*>(control))
                        button->setText(QStringLiteral("123"));
                    for (bool visible : {true, false}) {
                        control->setVisible(visible);
                        QCoreApplication::processEvents();
                        QVERIFY(!tracker.moved);
                        QCOMPARE(list->y(), top);
                        QCOMPARE(header->geometry().height(), height);
                    }
                }
            }
        }
    }

    void dockedThreadCoexistsWithActiveThreadTab()
    {
        auto* placement = MLOptions::instance()->optionObject<bool>(TOP_RIGHT_TOOLBAR, false);
        const auto restorePlacement = qScopeGuard([placement, saved = placement->value()] {
            placement->setValue(saved);
        });
        placement->setValue(true);
        Server server;
        server.startupChannels = true;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        MLOptions::instance()->setValue(sessionKey(serverBaseUrl(server)), QByteArray());

        // This intentionally tests the independent-pane mode. A foreign
        // dock is forbidden when the contextual single-channel option is on.
        const bool original = MLOptions::instance()->value<bool>(
            THREAD_SIDEBAR_FOLLOWS_CHANNEL, THREAD_SIDEBAR_FOLLOWS_CHANNEL_DEFAULT);
        struct RestorePolicy {
            bool value;
            ~RestorePolicy()
            {
                MLOptions::instance()->setValue(
                    THREAD_SIDEBAR_FOLLOWS_CHANNEL, value);
            }
        } restore {original};
        MLOptions::instance()->setValue(THREAD_SIDEBAR_FOLLOWS_CHANNEL, false);

        SingleAccountTestSession fixture(QStringLiteral("fixture-account"));
        auto& [accountManager, account, backendSession, backend] = fixture;
        backend.networkSession().setHost(serverBaseUrl(server));
        auto& storage = backend.getStorage();
        AccountTestSession::seedLoginUser(backend, QJsonObject {{"id", "user"}, {"username", "tester"}});
        QSystemTrayIcon tray;
        MainWindow window(nullptr, tray);
        QVERIFY(attachSnapshotFixture(window, account));
        window.resize(1100, 700);
        window.show();

        QTRY_VERIFY(storage.getChannelById(QStringLiteral("channel")));
        QTRY_VERIFY(storage.getTeamById(QStringLiteral("team")));
        QTRY_VERIFY(account.conversations().teamState(QStringLiteral("team")));
        BackendChannel* channel = storage.getChannelById(QStringLiteral("channel"));
        QVERIFY(channel);
        channel->addPost(post(110));

        auto* team = storage.getTeamById(QStringLiteral("team"));
        QVERIFY(team);
        BackendChannel* other = storage.addTeamChannel(
            *team, QJsonObject {{"id", "other-channel"}, {"type", "O"},
                               {"display_name", "Other chat"}});
        QVERIFY(other);
        QJsonObject otherRoot = post(111);
        otherRoot.insert(QStringLiteral("channel_id"), other->id);
        otherRoot.insert(QStringLiteral("reply_count"), 0);
        otherRoot.insert(QStringLiteral("last_reply_at"),
                         otherRoot.value(QStringLiteral("create_at")));
        other->addPost(otherRoot);

        auto& navigationUi = NavigationUiController::instance(window);
        auto& navigation = account.navigation();
        navigation.openChannel(channel->id);
        QTRY_VERIFY(window.findChild<ChannelTree*>(QStringLiteral("channelList"))->getCurrentPage());

        const char* schemeKey = "_matterleast_effectiveColorScheme";
        const auto restoreScheme = qScopeGuard([schemeKey, original = qApp->property(schemeKey),
                                                originalPalette = QApplication::palette()] {
            qApp->setProperty(schemeKey, original);
            QApplication::setPalette(originalPalette);
        });
        qApp->setProperty(schemeKey, QStringLiteral("light"));
        const auto light = AppearancePalette::forScheme(QStringLiteral("light"));
        QApplication::setPalette(light.widgetPalette());
        QCoreApplication::processEvents();
        auto* opened = window.findChild<ChannelTree*>("channelList")->getCurrentPage();
        checkChatHeader(opened, light.header);
        auto* tabs = window.findChild<QTabBar*>("navigationTabs");
        QVERIFY(tabs && tabs->isHidden());
        auto* row = tabs->parentWidget();
        const auto hiddenRow = row->grab().toImage();
        // Read the offscreen backing store without forcing a fresh widget render.
        if (QGuiApplication::platformName() == QStringLiteral("offscreen")) {
            auto* headerLayout = opened->findChild<QLayout*>("headerLayout");
            QVERIFY(headerLayout);
            const auto margins = headerLayout->contentsMargins();
            const int initialTop = opened->chatLog()->y();
            const auto checkEdge = [&] {
                const auto screen = window.windowHandle()->screen()->grabWindow(window.winId()).toImage();
                QVERIFY(!screen.isNull());
                const int top = opened->chatLog()->y();
                const auto pixel = [&](int y) {
                    const auto point = opened->mapTo(&window, QPoint(0, y));
                    return screen.pixel(point * screen.devicePixelRatio());
                };
                QCOMPARE(pixel(top - 1), light.header.rgba());
                QCOMPARE(pixel(top - 2), light.header.rgba());
            };
            headerLayout->setContentsMargins(margins + QMargins(0, 0, 0, 3));
            QTRY_COMPARE(opened->chatLog()->y(), initialTop);
            QCoreApplication::processEvents();
            checkEdge();
            headerLayout->setContentsMargins(margins);
            QTRY_COMPARE(opened->chatLog()->y(), initialTop);
            QCoreApplication::processEvents();
            checkEdge();
        }

        navigation.openThreadInTab(channel->id, rootId(110));
        QTRY_VERIFY(navigationUi.findThread(channel->id, rootId(110)));
        ChatArea* tabbed = navigationUi.findThread(channel->id, rootId(110));
        QVERIFY(tabbed->property("threadTabbed").toBool());
        auto* surfaceStack = window.findChild<QStackedWidget*>(
            QStringLiteral("navigationSurfaceStack"));
        auto* threadStack = window.findChild<QStackedWidget*>(QStringLiteral("threadStack"));
        QVERIFY(surfaceStack);
        QVERIFY(threadStack);
        QVERIFY(tabs);
        QCOMPARE(surfaceStack->currentWidget(), static_cast<QWidget*>(tabbed));
        const int tabCount = tabs->count();

        // This is the path used by an ordinary Following/Attention activation.
        // With contextual mode disabled, the central thread tab belongs to
        // channel A while the independent right-hand pane may show channel B.
        navigation.openThread(other->id, rootId(111));
        QTRY_VERIFY(navigationUi.findThread(other->id, rootId(111)));
        ChatArea* docked = navigationUi.findThread(other->id, rootId(111));
        QCOMPARE(tabs->count(), tabCount);
        QCOMPARE(surfaceStack->currentWidget(), static_cast<QWidget*>(tabbed));
        QTRY_VERIFY(!threadStack->isHidden());
        QCOMPARE(threadStack->currentWidget(), static_cast<QWidget*>(docked));
        QVERIFY(tabbed->isVisible());
        QVERIFY(docked->isVisible());
        QVERIFY(!docked->property("threadTabbed").toBool());

        QTRY_COMPARE(opened->chatLog()->y(), headerToolbarHeight(opened->font()));
        QTRY_COMPARE(tabbed->chatLog()->y(), conversationHeaderHeight(tabbed->font()));
        QTRY_COMPARE(docked->chatLog()->y(), tabbed->chatLog()->y());
        auto* split = window.findChild<QSplitter*>("contentSplitter");
        QVERIFY(split);
        QTRY_COMPARE(tabbed->chatLog()->geometry().right(), tabbed->width() - 1);
        QTRY_COMPARE(docked->chatLog()->x(), 0);
        auto* footer = tabbed->findChild<QWidget*>("composerPanel");
        QVERIFY(footer);
        QCOMPARE(footer->geometry().right(), tabbed->width() - 1);
        const auto* handle = split->handle(1);
        QCOMPARE(handle->contentsRect().width(), 1);
        const auto panesImage = split->grab().toImage();
        const int seamX = handle->mapTo(split, handle->contentsRect().topLeft()).x();
        for (int y : {5, split->height() / 2, footer->y() - 1, footer->y() + 1})
            QCOMPARE(panesImage.pixelColor(QPoint(seamX, y) * panesImage.devicePixelRatio()),
                     handle->palette().color(QPalette::Mid));
        auto* searchAction = window.findChild<QToolButton*>("searchButton");
        QVERIFY(searchAction);
        QTRY_VERIFY(tabs->mapTo(&window, QPoint()).x() + tabs->width()
                    <= searchAction->mapTo(&window, QPoint()).x());

        // Leave an exposed portion of the native base even with wide fonts.
        tabs->setMinimumWidth(tabs->sizeHint().width() + 12);
        QCoreApplication::processEvents();
        const auto checkDivider = [&] {
            auto* panes = window.findChild<QSplitter*>("sidebarSplitter");
            auto* avatar = window.findChild<QWidget*>("usericon_label");
            QVERIFY(panes && avatar);
            QCOMPARE(window.width() - avatar->mapTo(&window, QPoint(avatar->width(), 0)).x(), 6);
            const auto toolbar = row->grab().toImage();
            // Compare the exposed native base to the gap beside the toolbar
            // and the right inset. Include the last pixel to catch a second rule.
            const auto native = tabs->grab().toImage();
            const auto scale = toolbar.devicePixelRatio();
            const int gap = qRound((searchAction->mapTo(row, QPoint()).x() - 3) * scale);
            for (int offset = 1; offset <= qRound(2 * scale); ++offset) {
                const auto expected = native.pixelColor(native.width() - 4, native.height() - offset);
                QCOMPARE(toolbar.pixelColor(gap, toolbar.height() - offset), expected);
                QCOMPARE(toolbar.pixelColor(toolbar.width() - 3, toolbar.height() - offset), expected);
            }
            QCOMPARE(panes->widget(0)->width() + panes->widget(1)->width(), panes->width());
            QVERIFY(panes->handle(1)->contentsRect().isEmpty());
            QVERIFY(panes->handle(1)->width() > 0);
        };
        checkDivider();
        const auto visibleRow = row->grab().toImage();
        QCOMPARE(hiddenRow.height(), visibleRow.height());
        for (int offset = 1; offset <= qRound(2 * hiddenRow.devicePixelRatio()); ++offset) {
            const int y = hiddenRow.height() - offset;
            QCOMPARE(hiddenRow.pixelColor(10, y), visibleRow.pixelColor(visibleRow.width() - 3, y));
            QCOMPARE(hiddenRow.pixelColor(hiddenRow.width() - 3, y), hiddenRow.pixelColor(10, y));
        }

        tabs->setMinimumWidth(0);
        tabs->setMaximumWidth(96);
        QCoreApplication::processEvents();
        QVERIFY(tabs->width() < tabs->sizeHint().width());
        const auto overflow = row->grab().toImage();
        QCOMPARE(overflow.copy(overflow.width() - 3, 0, 3, overflow.height()),
                 visibleRow.copy(visibleRow.width() - 3, 0, 3, visibleRow.height()));
        tabs->setMaximumWidth(QWIDGETSIZE_MAX);
        tabs->setMinimumWidth(tabs->sizeHint().width() + 12);
        QCoreApplication::processEvents();

        // Re-activating the same thread must reuse the existing pane rather than
        // materialize a second ChatArea or disturb the central thread tab.
        navigation.openThread(other->id, rootId(111));
        QCOMPARE(navigationUi.findThread(other->id, rootId(111)), docked);
        QCOMPARE(threadStack->currentWidget(), static_cast<QWidget*>(docked));
        QCOMPARE(surfaceStack->currentWidget(), static_cast<QWidget*>(tabbed));

        // Exercise the real navigation-owned header buttons on already-open
        // thread tabs and docked panes, not just standalone palette helpers.
        qApp->setProperty(schemeKey, QStringLiteral("lavender"));
        const auto lavender = AppearancePalette::forScheme(QStringLiteral("lavender")).widgetPalette();
        QApplication::setPalette(lavender);
        QCoreApplication::processEvents();
        const auto hasTint = [](QToolButton* button, const QColor& color) {
            const QImage image = button->icon().pixmap(16, 16).toImage();
            for (int y = 0; y < image.height(); ++y)
                for (int x = 0; x < image.width(); ++x)
                    if (image.pixelColor(x, y) == color)
                        return true;
            return false;
        };
        for (auto* area : {tabbed, docked}) {
            for (const auto* name : {"threadTabButton", "threadPresentationButton", "threadCloseButton"}) {
                auto* button = area->findChild<QToolButton*>(QString::fromLatin1(name));
                QVERIFY(button);
                QTRY_VERIFY(hasTint(button, lavender.color(QPalette::ButtonText)));
                // Explicit widget palettes can survive application palette
                // changes (e.g. style sheets or detached-window reparenting).
                button->setPalette(lavender);
            }
        }
        auto* header = window.findChild<QWidget*>(QStringLiteral("lefttop_frame"));
        QVERIFY(header);
        auto* menu = header->findChild<QToolButton*>(QStringLiteral("toolButton"));
        auto* search = header->findChild<QToolButton*>(QStringLiteral("searchButton"));
        QVERIFY(menu && search);
        // A thin SVG stroke can have no fully opaque pixel at 16px.
        const auto checkHeaderIcon = [](QToolButton* button, const QString& path, const QColor& tint) {
            const auto icon = IconUtils::tintedSymbolicIcon(path, tint);
            const auto size = button->iconSize();
            QVERIFY(!icon.isNull());
            QTRY_COMPARE(button->icon().pixmap(size).toImage(), icon.pixmap(size).toImage());
        };
        // Simulate a menu-indicator stylesheet retaining the previous palette.
        menu->setPalette(lavender);
        for (const auto& scheme : {QStringLiteral("forest"), QStringLiteral("twilight"),
                                   QStringLiteral("lavender")}) {
            qApp->setProperty(schemeKey, scheme);
            const auto colors = AppearancePalette::forScheme(scheme);
            const auto expected = colors.widgetPalette();
            QApplication::setPalette(expected);
            QCoreApplication::processEvents();
            checkTabPalette(tabs, tabbed, colors.header, colors.surface);
            checkDivider();
            checkChatHeader(tabbed, colors.header);
            checkChatHeader(docked, colors.header);
            checkHeaderIcon(menu, QStringLiteral(":/icons/burger"), expected.color(QPalette::ButtonText));
            checkHeaderIcon(search, QStringLiteral(":/icons/search"), expected.color(QPalette::ButtonText));
            for (auto* area : {tabbed, docked}) {
                auto* composer = area->findChild<QLayout*>(QStringLiteral("composerLayout"));
                QVERIFY(composer);
                QCOMPARE(composer->contentsMargins().left(), 3);
                auto* title = area->findChild<QLabel*>(QStringLiteral("titleLabel"));
                auto* topic = area->findChild<QLabel*>(QStringLiteral("statusLabel"));
                QVERIFY(title && topic);
                QTRY_VERIFY(title->text().contains(expected.color(QPalette::Link).name()));
                if (!topic->text().isEmpty())
                    QTRY_VERIFY(topic->text().contains(expected.color(QPalette::WindowText).name()));
                for (const auto* name : {"threadTabButton", "threadPresentationButton", "threadCloseButton"}) {
                    auto* button = area->findChild<QToolButton*>(QString::fromLatin1(name));
                    QVERIFY(button);
                    QTRY_VERIFY(hasTint(button, expected.color(QPalette::ButtonText)));
                }
            }
        }
        checkTabSubtext(tabs, true);

        // Deliberately invert the header against the rest of the window.
        auto custom = AppearancePalette::builtinForScheme(QStringLiteral("twilight"));
        custom.header = custom.text;
        custom.headerText = QColor("#183456");
        custom.link = custom.header;
        QApplication::setPalette(custom.widgetPalette());
        for (auto* area : {opened, tabbed, docked}) {
            auto* title = area->findChild<QLabel*>("titleLabel");
            auto* actions = area->findChild<QToolButton*>("chatActionsButton");
            QVERIFY(title && actions);
            QTRY_COMPARE(title->palette().color(QPalette::WindowText), custom.headerText);
            QCOMPARE(title->palette().color(QPalette::Window), custom.header);
            QCOMPARE(actions->palette().color(QPalette::ButtonText), custom.headerText);
            checkHeaderIcon(actions, QStringLiteral(":/icons/burger"), custom.headerText);
            QCOMPARE(area->palette().color(QPalette::WindowText), custom.text);
            if (area != opened) {
                QTRY_VERIFY(title->text().contains(custom.headerText.name()));
                auto* close = area->findChild<QToolButton*>("threadCloseButton");
                QVERIFY(close);
                checkHeaderIcon(close, QStringLiteral(":/icons/close"), custom.headerText);
            }
        }
        auto* close = tabs->tabButton(tabs->currentIndex(), QTabBar::RightSide);
        QVERIFY(close);
        QTRY_COMPARE(close->palette().color(QPalette::ButtonText), custom.headerText);

        auto* rounding = MLOptions::instance()->optionObject<bool>(APPEARANCE_ROUNDED_CORNERS, false);
        const auto restoreRounding = qScopeGuard([rounding, saved = rounding->value()] { rounding->setValue(saved); });
        auto* sidebar = window.findChild<ChannelTree*>("channelList");
        QVERIFY(sidebar);
        // Finish the queued sidebar refresh from the palette switch above.
        QCoreApplication::processEvents();
        const QColor body("#215374");
        const QColor input("#643521");
        auto surface = sidebar->viewport()->palette();
        surface.setColor(QPalette::Base, body);
        sidebar->viewport()->setPalette(surface);
        for (auto* area : {tabbed, docked}) {
            auto* panel = area->findChild<QWidget*>("composerPanel");
            QVERIFY(panel && panel->isVisible());
            auto colors = panel->palette();
            colors.setColor(QPalette::Window, input);
            panel->setPalette(colors);
        }
        const auto corner = [](ChatArea* area, Qt::Corner edge) {
            auto* log = area->chatLog();
            const QPoint point(edge == Qt::TopLeftCorner || edge == Qt::BottomLeftCorner ? 0 : log->width() - 1,
                               edge == Qt::TopLeftCorner || edge == Qt::TopRightCorner ? 0 : log->height() - 1);
            return log->grab(QRect(point, QSize(1, 1))).toImage().pixelColor(0, 0);
        };
        rounding->setValue(true);
        QTRY_COMPARE(corner(tabbed, Qt::TopLeftCorner), body);
        QCOMPARE(corner(tabbed, Qt::BottomLeftCorner), body);
        QCOMPARE(corner(docked, Qt::TopRightCorner), custom.header);
        QCOMPARE(corner(docked, Qt::BottomRightCorner), input);
        QVERIFY(corner(tabbed, Qt::TopRightCorner) != custom.header);
        QVERIFY(corner(tabbed, Qt::BottomRightCorner) != input);
        QVERIFY(corner(docked, Qt::TopLeftCorner) != body);
        QVERIFY(corner(docked, Qt::BottomLeftCorner) != body);
        auto* closeDock = docked->findChild<QToolButton*>("threadCloseButton");
        QVERIFY(closeDock);
        closeDock->click();
        QTRY_VERIFY(threadStack->isHidden());
        QTRY_COMPARE(corner(tabbed, Qt::TopRightCorner), custom.header);
        QCOMPARE(corner(tabbed, Qt::BottomRightCorner), input);
        QCOMPARE(corner(tabbed, Qt::TopLeftCorner), body);
        QCOMPARE(corner(tabbed, Qt::BottomLeftCorner), body);
        surface.setColor(QPalette::Base, QColor("#472631"));
        sidebar->viewport()->setPalette(surface);
        QTRY_COMPARE(corner(tabbed, Qt::TopLeftCorner), QColor("#472631"));
        QCOMPARE(corner(tabbed, Qt::BottomLeftCorner), QColor("#472631"));
    }

    void scrollingUpFromLiveEdgeRestoresMeasuredPositionAfterTabSwitch()
    {
        Server server;
        // Fully measured compact replies must still exceed the viewport.
        server.replyCount = 48;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        SingleAccountTestSession fixture(QStringLiteral("fixture-account"));
        auto& [accountManager, account, backendSession, backend] = fixture;
        backend.networkSession().setHost(serverBaseUrl(server));
        auto& storage = backend.getStorage();
        AccountTestSession::seedLoginUser(backend, QJsonObject {{"id", "user"}, {"username", "tester"}});
        auto* team = storage.addTeam(QJsonObject {{"id", "team"}, {"name", "team"}});
        auto* channel = storage.addGroupChannel(
            QJsonObject {{"id", "channel"}, {"type", "G"},
                         {"display_name", "Test chat"}});
        QVERIFY(channel);
        QJsonObject root = post(41);
        root.insert("reply_count", server.replyCount);
        root.insert("last_reply_at", 1000000000000LL + 41000 + server.replyCount);
        channel->addPost(root);
        // This fixture tests geometry restoration, not sparse cursor seek.
        // Give both presentations the same complete, resident thread.
        for (int reply = 1; reply <= server.replyCount; ++reply) {
            channel->addPost(post(41, reply));
        }

        QSystemTrayIcon tray;
        qInfo("Viewport restore: construct window");
        MainWindow window(nullptr, tray);
        QVERIFY(attachSnapshotFixture(window, account));
        window.findChild<ChannelTree*>(QStringLiteral("channelList"))->addTeam(backend, *team);
        auto& ui = NavigationUiController::instance(window);
        window.resize(1000, 700);
        qInfo("Viewport restore: show window");
        window.show();
        auto& navigation = account.navigation();
        qInfo("Viewport restore: open first thread");
        navigation.openThreadInTab(channel->id, rootId(41));
        qInfo("Viewport restore: wait for first timeline");
        QTRY_VERIFY(ui.findThread(channel->id, rootId(41)));
        auto* first = ui.findThread(channel->id, rootId(41));
        auto* log = first->findChild<ChatLogWidget*>(QStringLiteral("listWidget"));
        QVERIFY(log);
        QTRY_COMPARE(log->itemCount(), server.replyCount + 1);
        auto* bar = log->verticalScrollBar();
        QVERIFY(bar);
        QTRY_VERIFY(bar->maximum() > 400);
        QTRY_VERIFY(log->findPost(replyId(41, server.replyCount)));
        QPointer<ChatArea> retired = first;
        qInfo("Viewport restore: settle initial layout");
        QTest::qWait(120); // Drain initial deferred newest-position timers.
        qInfo("Viewport restore: scroll to live edge");
        log->scrollToEnd();
        QTRY_VERIFY(log->isAtEnd());

        // This gesture cancels the live-edge intent. The same physical
        // timeline must now be captured as a post-center anchor.
        // Read from a stable middle viewport with room on both sides.
        // Explicit scrollbar ownership must win over activation's weak tail
        // positioning, just as a real user scroll does.
        qInfo("Viewport restore: scroll away from live edge");
        QVERIFY2(bar->maximum() > 0, "Measured fixture must allow scrolling away from the live edge");
        bar->triggerAction(QAbstractSlider::SliderSingleStepSub);
        bar->setValue(bar->maximum() / 2);
        QTRY_VERIFY(bar->value() > 0 && bar->value() < bar->maximum());
        QTRY_VERIFY(!log->isAtEnd());
        ChatLogWidget::SemanticViewportBookmark before;
        QTRY_VERIFY(log->captureSemanticViewportBookmark(before));
        QVERIFY(before.point == LongListWidget::SemanticAnchorPoint::ItemCenter);

        qInfo("Viewport restore: open second thread");
        navigation.openThreadInTab(channel->id, rootId(42));
        qInfo("Viewport restore: wait for retirement of first thread");
        QTRY_VERIFY(ui.findThread(channel->id, rootId(42)));
        // Removing the widget from its presentation owner must make it
        // undiscoverable immediately, even if Qt defers destruction.
        QVERIFY(!ui.findThread(channel->id, rootId(41)));
        QTRY_VERIFY(retired.isNull());

        // Exercise the user's actual tab-bar click path, not a new semantic
        // navigation request through AppNavigationService.
        auto* tabs = window.findChild<QTabBar*>(QStringLiteral("navigationTabs"));
        QVERIFY(tabs);
        QTRY_COMPARE(tabs->count(), 2);
        qInfo("Viewport restore: return to first tab");
        tabs->setCurrentIndex(0);
        qInfo("Viewport restore: wait for restored timeline");
        QTRY_VERIFY(ui.findThread(channel->id, rootId(41)));
        auto* reopened = ui.findThread(channel->id, rootId(41));
        auto* restoredLog = reopened->findChild<ChatLogWidget*>(QStringLiteral("listWidget"));
        QVERIFY(restoredLog);
        QTRY_VERIFY(restoredLog->findPost(before.postId));
        QTRY_VERIFY(!restoredLog->isAtEnd());

        // A different post may cover the viewport centre after reflow.
        // Measure the saved identity itself rather than selecting a new
        // centre post, which can change at row boundaries.
        QTRY_VERIFY(semanticBookmarkRestored(restoredLog, before));
        qInfo("Viewport restore: assertions complete, destroy window");
    }

    void openingSecondTabPreservesOutgoingBookmark_data()
    {
        QTest::addColumn<int>("replies");
        QTest::addColumn<int>("height");
        QTest::newRow("short-700") << 48 << 700;
        QTest::newRow("long-700") << 120 << 700;
        QTest::newRow("long-400") << 120 << 400;
        QTest::newRow("long-950") << 120 << 950;
    }

    void openingSecondTabPreservesOutgoingBookmark()
    {
        Server server;
        QFETCH(int, replies);
        QFETCH(int, height);
        server.replyCount = replies;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        SingleAccountTestSession fixture(QStringLiteral("fixture-account"));
        auto& [accountManager, account, backendSession, backend] = fixture;
        backend.networkSession().setHost(serverBaseUrl(server));
        auto& storage = backend.getStorage();
        AccountTestSession::seedLoginUser(backend, QJsonObject {{"id", "user"}, {"username", "tester"}});
        auto* team = storage.addTeam(QJsonObject {{"id", "team"}, {"name", "team"}});
        auto* channel = storage.addGroupChannel(
            QJsonObject {{"id", "channel"}, {"type", "G"},
                         {"display_name", "Test chat"}});
        QVERIFY(channel);
        QJsonObject root = post(41);
        root.insert("reply_count", server.replyCount);
        root.insert("last_reply_at", 1000000000000LL + 41000 + server.replyCount);
        channel->addPost(root);
        // This fixture tests geometry restoration, not sparse cursor seek.
        // Give both presentations the same complete, resident thread.
        for (int reply = 1; reply <= server.replyCount; ++reply) {
            channel->addPost(post(41, reply));
        }

        QSystemTrayIcon tray;
        MainWindow window(nullptr, tray);
        QVERIFY(attachSnapshotFixture(window, account));
        window.findChild<ChannelTree*>(QStringLiteral("channelList"))->addTeam(backend, *team);
        auto& ui = NavigationUiController::instance(window);
        MLOptions::instance()->setValue(sessionKey(serverBaseUrl(server)), QByteArray());
        ui.restoreSession();
        window.resize(1000, height);
        window.show();
        auto& navigation = account.navigation();
        navigation.openThreadInTab(channel->id, rootId(41));
        QTRY_VERIFY(ui.findThread(channel->id, rootId(41)));
        auto* first = ui.findThread(channel->id, rootId(41));
        auto* log = first->findChild<ChatLogWidget*>(QStringLiteral("listWidget"));
        QVERIFY(log);
        QTRY_COMPARE(log->itemCount(), replies + 1);
        auto* bar = log->verticalScrollBar();
        QVERIFY(bar);
        QTRY_VERIFY(bar->maximum() > 400);
        QTRY_VERIFY(log->findPost(replyId(41, replies)));
        QTest::qWait(120); // Drain initial deferred newest-position timers.
        log->scrollToEnd();
        QTRY_VERIFY(log->isAtEnd());

        // This gesture cancels the live-edge intent. The same physical
        // timeline must now be captured as a post-center anchor.
        // Read from a stable middle viewport with room on both sides.
        // Explicit scrollbar ownership must win over activation's weak tail
        // positioning, just as a real user scroll does.
        QVERIFY2(bar->maximum() > 0, "Measured fixture must allow scrolling away from the live edge");
        bar->triggerAction(QAbstractSlider::SliderSingleStepSub);
        bar->setValue(bar->maximum() / 2);
        QTRY_VERIFY(bar->value() > 0 && bar->value() < bar->maximum());
        QTRY_VERIFY(!log->isAtEnd());
        // Allow initial measurements to finish before taking the baseline.
        QTest::qWait(200);
        bar->setValue(bar->maximum() / 2);
        QTest::qWait(200);
        auto* initialTabs = window.findChild<QTabBar*>(QStringLiteral("navigationTabs"));
        QVERIFY(initialTabs);
        QCOMPARE(initialTabs->count(), 1);
        QVERIFY(initialTabs->isHidden());
        const int oldViewportHeight = log->viewport()->height();
        ChatLogWidget::SemanticViewportBookmark before;
        QTRY_VERIFY(log->captureSemanticViewportBookmark(before));
        QVERIFY(before.point == LongListWidget::SemanticAnchorPoint::ItemCenter);

        navigation.openThreadInTab(channel->id, rootId(42));
        QTRY_VERIFY(ui.findThread(channel->id, rootId(42)));
        ui.saveSession();
        const QJsonObject snapshot = QJsonDocument::fromJson(
            MLOptions::instance()->value<QByteArray>(sessionKey(serverBaseUrl(server)))).object();
        const QJsonArray savedTabs = snapshot.value("tabs").toArray();
        QCOMPARE(savedTabs.size(), 2);
        const QJsonObject anchor = savedTabs.at(0).toObject().value("anchor").toObject();
        // Preserve the actual reading position before the hidden tab bar
        // takes space from the outgoing viewport. Restoration tests alone can
        // miss this change because their reflow tolerance exceeds the shift.
        QCOMPARE(anchor.value("post").toString(), before.postId);
        QCOMPARE(anchor.value("bottom").toBool(), false);
        QVERIFY(qAbs(anchor.value("fraction").toDouble() - before.fraction)
                * oldViewportHeight < 1.0);
        QCOMPARE(initialTabs->count(), 2);
        QVERIFY(!initialTabs->isHidden());
    }

    void unpinnedContextualThreadReusesCurrentTab_data()
    {
        QTest::addColumn<bool>("currentTab");
        QTest::addColumn<bool>("contextual");
        QTest::addColumn<bool>("explicitAction");
        QTest::newRow("explicit-current-tab") << false << true << true;
        QTest::newRow("dock") << false << true << false;
        QTest::newRow("replace-close-parent") << true << true << false;
        QTest::newRow("replace-close-previous") << true << false << false;
    }

    void unpinnedContextualThreadReusesCurrentTab()
    {
        QFETCH(bool, contextual);
        QFETCH(bool, currentTab);
        struct RestoreMode {
            bool previous = ThreadNavigation::currentTab();
            ~RestoreMode() { MLOptions::instance()->setValue(ThreadNavigation::currentTabKey, previous); }
        } restoreMode;
        MLOptions::instance()->setValue(ThreadNavigation::currentTabKey, currentTab);
        Server server;
        server.useTwoCategories();
        QVERIFY(server.listen(QHostAddress::LocalHost));
        MLOptions::instance()->setValue(sessionKey(serverBaseUrl(server)), QByteArray());

        const bool original = MLOptions::instance()->value<bool>(
            THREAD_SIDEBAR_FOLLOWS_CHANNEL, THREAD_SIDEBAR_FOLLOWS_CHANNEL_DEFAULT);
        struct RestorePolicy {
            bool value;
            ~RestorePolicy()
            {
                MLOptions::instance()->setValue(
                    THREAD_SIDEBAR_FOLLOWS_CHANNEL, value);
            }
        } restore {original};
        MLOptions::instance()->setValue(THREAD_SIDEBAR_FOLLOWS_CHANNEL, contextual);

        SingleAccountTestSession fixture(QStringLiteral("fixture-account"));
        auto& [accountManager, account, backendSession, backend] = fixture;
        backend.networkSession().setHost(serverBaseUrl(server));
        auto& storage = backend.getStorage();
        AccountTestSession::seedLoginUser(backend, QJsonObject {{"id", "user"}, {"username", "tester"}});
        QSystemTrayIcon tray;
        MainWindow window(nullptr, tray);
        QVERIFY(attachSnapshotFixture(window, account));
        window.resize(1100, 700);
        window.show();

        auto& navigation = account.navigation();
        auto& ui = NavigationUiController::instance(window);
        auto* channels = window.findChild<ChannelTree*>(
            QStringLiteral("channelList"));
        auto* tabs = window.findChild<QTabBar*>(
            QStringLiteral("navigationTabs"));
        auto* dock = window.findChild<QStackedWidget*>(
            QStringLiteral("threadStack"));
        QVERIFY(channels);
        QVERIFY(tabs);
        QVERIFY(dock);
        QTRY_VERIFY(storage.getChannelById(QStringLiteral("channel")));
        QTRY_VERIFY(storage.getChannelById(QStringLiteral("channel_other")));
        QTRY_VERIFY(account.conversations().teamState(QStringLiteral("team"))
            && account.conversations().teamState(QStringLiteral("team"))
                   ->category(QStringLiteral("dm")));

        auto* foreign = storage.getChannelById(QStringLiteral("channel_other"));
        for (int thread : {721, 723}) {
            QJsonObject root = post(thread);
            root.insert(QStringLiteral("channel_id"), foreign->id);
            foreign->addPost(root);
        }
        storage.getChannelById(QStringLiteral("channel"))->addPost(post(722));

        navigation.openChannel(QStringLiteral("channel"));
        QTRY_COMPARE(tabs->count(), 1);
        QTRY_COMPARE(channels->getCurrentPage()->getChannel().id,
                     QStringLiteral("channel"));
        auto* pin = window.findChild<QAction*>(QStringLiteral("tabPinAction"));
        QVERIFY(pin);
        QCOMPARE(pin->text(), QStringLiteral("Pin tab"));

        QSignalSpy categoryChanges(&account.conversations(), &ConversationsManager::categoriesChanged);
        const auto toggleCategories = [&](QPointer<ChatArea> thread) {
            QVERIFY(thread && thread->isVisible());
            auto* composer = thread->findChild<OutgoingPostCreator*>();
            QVERIFY(composer);
            composer->setPlainText(QStringLiteral("Thread draft"));
            const int tab = tabs->currentIndex();
            const int count = tabs->count();
            auto* unread = MLOptions::instance()->optionObject<bool>(SHOW_UNREAD_IN_COLLAPSED, false);
            const auto reset = qScopeGuard([unread, saved = unread->value()] { unread->setValue(saved); });
            QSignalSpy activations(channels, &ChannelTree::channelActivated);
            for (bool keepUnread : {false, true}) {
                unread->setValue(keepUnread);
                for (const auto& id : {QStringLiteral("dm"), QStringLiteral("fav")}) {
                    QPersistentModelIndex header;
                    for (auto* row : channels->allItems()) {
                        if (row->data(SidebarItem::KindRole).toInt() == SidebarItem::Category
                            && row->data(SidebarItem::IdRole).toString() == id) {
                            header = channels->indexFromItem(row);
                            break;
                        }
                    }
                    QVERIFY(header.isValid());
                    const auto mutations = server.sidebarMutations.size();
                    categoryChanges.clear();
                    // Reopen before the collapse reply arrives.
                    for (bool collapsed : {true, false}) {
                        channels->scrollTo(header);
                        const auto point = channels->visualRect(header).center();
                        QCOMPARE(channels->indexAt(point), QModelIndex(header));
                        QTest::mouseClick(channels->viewport(), Qt::LeftButton, Qt::NoModifier, point);
                        if (!collapsed) {
                            QTRY_COMPARE(server.sidebarMutations.size(), mutations + 2);
                            QCOMPARE(categoryChanges.count(), 2);
                        }
                        QVERIFY(thread && thread->isVisible());
                        QVERIFY(header.isValid());
                        QCOMPARE(channels->categoryIsCollapsed(channels->itemFromIndex(header)), collapsed);
                        QCOMPARE(tabs->count(), count);
                        QCOMPARE(tabs->currentIndex(), tab);
                        QCOMPARE(composer->toPlainText(), QStringLiteral("Thread draft"));
                        QCOMPARE(activations.count(), 0);
                    }
                }
            }
        };

        QFETCH(bool, explicitAction);
        if (explicitAction) {
            emit channels->getCurrentPage()->threadInCurrentTabRequested(rootId(722));
            auto* thread = ui.findThread(QStringLiteral("channel"), rootId(722));
            QVERIFY(thread && thread->property("threadTabbed").toBool());
            QTRY_VERIFY(thread->isVisible());
            QCOMPARE(tabs->count(), 1);
            QVERIFY(dock->isHidden());
            toggleCategories(thread);
            QVERIFY(!ThreadNavigation::currentTab());
            auto* back = window.findChild<QAbstractButton*>(QStringLiteral("navigationBackButton"));
            QTRY_VERIFY(back && back->isEnabled());
            back->click();
            QTRY_VERIFY(channels->getCurrentPage() && channels->getCurrentPage()->isVisible());
            // Re-clicking the selected parent is still a genuine channel activation.
            emit channels->getCurrentPage()->threadInCurrentTabRequested(rootId(722));
            QTRY_VERIFY(!channels->getCurrentPage()->isVisible());
            auto* parent = channels->currentItem();
            QVERIFY(parent && parent->data(SidebarItem::IdRole).toString() == QStringLiteral("channel"));
            QTest::mouseClick(channels->viewport(), Qt::LeftButton, Qt::NoModifier,
                              channels->visualItemRect(parent).center());
            QTRY_VERIFY(channels->getCurrentPage()->isVisible());
            // Direct activation has no mouse release or MainWindow fallback.
            emit channels->getCurrentPage()->threadInCurrentTabRequested(rootId(722));
            QTRY_VERIFY(!channels->getCurrentPage()->isVisible());
            QVERIFY(channels->activateChannelItem(channels->currentItem()));
            QTRY_VERIFY(channels->getCurrentPage()->isVisible());
            QCOMPARE(channels->getCurrentPage()->getChannel().id, QStringLiteral("channel"));
            return;
        }

        if (currentTab) {
            auto* back = window.findChild<QAbstractButton*>(QStringLiteral("navigationBackButton"));
            auto* forward = window.findChild<QAbstractButton*>(QStringLiteral("navigationForwardButton"));
            QVERIFY(back && forward);
            auto visibleThread = [&](int id) {
                auto* thread = ui.findThread(foreign->id, rootId(id));
                return thread && thread->isVisible() && thread->property("threadTabbed").toBool();
            };
            navigation.openThread(foreign->id, rootId(721));
            QTRY_VERIFY(visibleThread(721));
            QVERIFY(dock->isHidden());
            QVERIFY(tabs->isHidden());
            QCOMPARE(tabs->count(), 1);
            QCOMPARE(channels->getCurrentPage()->getChannel().id, QStringLiteral("channel"));
            QTRY_VERIFY(back->isEnabled());
            back->click();
            QTRY_VERIFY(channels->getCurrentPage()->isVisible());
            QCOMPARE(channels->getCurrentPage()->getChannel().id, QStringLiteral("channel"));
            QTRY_VERIFY(forward->isEnabled());
            forward->click();
            QTRY_VERIFY(visibleThread(721));
            navigation.openThread(foreign->id, rootId(723));
            QTRY_VERIFY(visibleThread(723));
            QVERIFY(!visibleThread(721));
            navigation.openChannel(foreign->id);
            QTRY_VERIFY(channels->getCurrentPage()->isVisible());
            QCOMPARE(channels->getCurrentPage()->getChannel().id, foreign->id);
            QCOMPARE(tabs->count(), 1);
            navigation.openThread(QStringLiteral("channel"), rootId(722));
            auto* thread = ui.findThread(QStringLiteral("channel"), rootId(722));
            QVERIFY(thread && thread->isVisible());
            QTest::keyClick(thread, Qt::Key_Escape);
            QTRY_VERIFY(channels->getCurrentPage()->isVisible());
            QTRY_COMPARE(channels->getCurrentPage()->getChannel().id,
                         contextual ? QStringLiteral("channel") : foreign->id);
            QCOMPARE(tabs->count(), 1);
            auto* currentPin = channels->getCurrentPage()->findChild<QAction*>(QStringLiteral("tabPinAction"));
            QVERIFY(currentPin);
            currentPin->trigger();
            navigation.openThread(foreign->id, rootId(721));
            QTRY_VERIFY(visibleThread(721));
            QCOMPARE(tabs->count(), 2);
            toggleCategories(ui.findThread(foreign->id, rootId(721)));
            navigation.openThreadInTab(foreign->id, rootId(721));
            QCOMPARE(tabs->count(), 2);
            return;
        }

        // Normal contextual navigation must replace the unpinned current
        // channel tab, not append a tab just because the parent is absent.
        navigation.openThread(QStringLiteral("channel_other"), rootId(721));
        QTRY_COMPARE(tabs->count(), 1);
        QCOMPARE(tabs->currentIndex(), 0);
        QTRY_COMPARE(channels->getCurrentPage()->getChannel().id,
                     QStringLiteral("channel_other"));
        QTRY_VERIFY(ui.findThread(QStringLiteral("channel_other"), rootId(721)));
        QVERIFY(!dock->isHidden());
        QCOMPARE(dock->currentWidget(), static_cast<QWidget*>(
            ui.findThread(QStringLiteral("channel_other"), rootId(721))));

        toggleCategories(ui.findThread(foreign->id, rootId(721)));

        auto* back = window.findChild<QAbstractButton*>(
            QStringLiteral("navigationBackButton"));
        auto* forward = window.findChild<QAbstractButton*>(
            QStringLiteral("navigationForwardButton"));
        QVERIFY(back);
        QVERIFY(forward);
        for (auto* button : {back, forward}) {
            QVERIFY(button->isVisible());
            QVERIFY(button->property(ThemeIconToolbarProperty).toBool());
            QVERIFY(QFile::exists(button->property(ThemeIconResourceProperty).toString()));
            QCOMPARE(button->size(), window.findChild<QToolButton*>("searchButton")->size());
        }
        // Drain the deferred sidebar currentItemChanged handler: the parent
        // channel is an implementation detail, not a second history step.
        QTest::qWait(60);
        QTRY_VERIFY(back->isEnabled());
        back->click();
        QTRY_COMPARE(channels->getCurrentPage()->getChannel().id,
                     QStringLiteral("channel"));
        QCOMPARE(tabs->count(), 1);
        QTRY_VERIFY(dock->isHidden());
        QTRY_VERIFY(forward->isEnabled());
        forward->click();
        QTRY_COMPARE(channels->getCurrentPage()->getChannel().id,
                     QStringLiteral("channel_other"));
        QTRY_VERIFY(ui.findThread(QStringLiteral("channel_other"), rootId(721)));
        QTRY_VERIFY(!dock->isHidden());

        // A thread-only tab remains thread-only when explicitly opened, but
        // it too is replaceable by later ordinary navigation if unpinned.
        navigation.openChannel(QStringLiteral("channel"));
        QTRY_COMPARE(tabs->count(), 1);
        QTRY_COMPARE(channels->getCurrentPage()->getChannel().id,
                     QStringLiteral("channel"));

        // Back to a channel-only location must visibly close its own dock,
        // rather than silently consume a step while leaving the thread open.
        navigation.openThread(QStringLiteral("channel"), rootId(722));
        QTRY_VERIFY(ui.findThread(QStringLiteral("channel"), rootId(722)));
        QTRY_VERIFY(!dock->isHidden());
        QTRY_VERIFY(back->isEnabled());
        back->click();
        QTRY_VERIFY(dock->isHidden());
        QTRY_COMPARE(channels->getCurrentPage()->getChannel().id,
                     QStringLiteral("channel"));

        // Thread-to-thread navigation is also a single history step. The
        // intermediate B parent channel must not consume the first Back.
        navigation.openThread(QStringLiteral("channel"), rootId(722));
        QTRY_VERIFY(ui.findThread(QStringLiteral("channel"), rootId(722)));
        navigation.openThread(QStringLiteral("channel_other"), rootId(723));
        QTRY_COMPARE(channels->getCurrentPage()->getChannel().id,
                     QStringLiteral("channel_other"));
        QTRY_VERIFY(ui.findThread(QStringLiteral("channel_other"), rootId(723)));
        QTest::qWait(60);
        back->click();
        QTRY_COMPARE(channels->getCurrentPage()->getChannel().id,
                     QStringLiteral("channel"));
        QTRY_VERIFY(ui.findThread(QStringLiteral("channel"), rootId(722)));
        QTRY_COMPARE(dock->currentWidget(), static_cast<QWidget*>(
            ui.findThread(QStringLiteral("channel"), rootId(722))));

        navigation.openThreadInTab(QStringLiteral("channel"), rootId(722));
        QTRY_COMPARE(tabs->count(), 2);
        QTRY_VERIFY(ui.findThread(QStringLiteral("channel"), rootId(722)));
        QVERIFY(ui.findThread(QStringLiteral("channel"), rootId(722))
                    ->property("threadTabbed").toBool());

        navigation.openThread(QStringLiteral("channel_other"), rootId(723));
        QTRY_COMPARE(tabs->count(), 2);
        QCOMPARE(tabs->currentIndex(), 1);
        QTRY_COMPARE(channels->getCurrentPage()->getChannel().id,
                     QStringLiteral("channel_other"));
        QTRY_VERIFY(ui.findThread(QStringLiteral("channel_other"), rootId(723)));
        QTRY_VERIFY(!dock->isHidden());
        QCOMPARE(dock->currentWidget(), static_cast<QWidget*>(
            ui.findThread(QStringLiteral("channel_other"), rootId(723))));
        QTRY_VERIFY(!ui.findThread(QStringLiteral("channel"), rootId(722)));

        // Only the explicit message affordance toggles the matching dock.
        // Ordinary semantic navigation remains idempotent.
        navigation.openThread(QStringLiteral("channel_other"), rootId(723));
        QVERIFY(!dock->isHidden());
        auto* parentPage = channels->getCurrentPage();
        emit parentPage->threadToggleRequested(rootId(723));
        QTRY_VERIFY(dock->isHidden());
        QTRY_VERIFY(!ui.findThread(QStringLiteral("channel_other"), rootId(723)));
        emit parentPage->threadToggleRequested(rootId(723));
        QTRY_VERIFY(!dock->isHidden());
        QTRY_VERIFY(ui.findThread(QStringLiteral("channel_other"), rootId(723)));
        emit parentPage->threadToggleRequested(rootId(721));
        QTRY_VERIFY(ui.findThread(QStringLiteral("channel_other"), rootId(721)));
        QVERIFY(!dock->isHidden());
    }

    void contextualThreadsRouteAwayFromPinnedAndIndependentTabs_data()
    {
        QTest::addColumn<bool>("autoResize");
        QTest::newRow("fixed-window") << false;
        QTest::newRow("resize-window") << true;
    }

    void contextualThreadsRouteAwayFromPinnedAndIndependentTabs()
    {
        QFETCH(bool, autoResize);
        auto* resizeOption = MLOptions::instance()->optionObject<bool>(
            THREAD_SIDEBAR_RESIZE_WINDOW, THREAD_SIDEBAR_RESIZE_WINDOW_DEFAULT);
        const auto originalResize = resizeOption->value();
        const auto restoreResize = qScopeGuard([&] { resizeOption->setValue(originalResize); });
        resizeOption->setValue(autoResize);
        Server server;
        server.startupChannels = true;
        server.secondChannel = true;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        MLOptions::instance()->setValue(sessionKey(serverBaseUrl(server)), QByteArray());

        const bool original = MLOptions::instance()->value<bool>(
            THREAD_SIDEBAR_FOLLOWS_CHANNEL, THREAD_SIDEBAR_FOLLOWS_CHANNEL_DEFAULT);
        struct RestorePolicy {
            bool value;
            ~RestorePolicy()
            {
                MLOptions::instance()->setValue(
                    THREAD_SIDEBAR_FOLLOWS_CHANNEL, value);
            }
        } restore {original};
        MLOptions::instance()->setValue(THREAD_SIDEBAR_FOLLOWS_CHANNEL, true);

        SingleAccountTestSession fixture(QStringLiteral("fixture-account"));
        auto& [accountManager, account, backendSession, backend] = fixture;
        backend.networkSession().setHost(serverBaseUrl(server));
        auto& storage = backend.getStorage();
        AccountTestSession::seedLoginUser(backend, QJsonObject {{"id", "user"}, {"username", "tester"}});
        QSystemTrayIcon tray;
        MainWindow window(nullptr, tray);
        QVERIFY(attachSnapshotFixture(window, account));
        window.resize(1100, 700);
        window.show();

        auto& controller = NavigationUiController::instance(window);
        auto& navigation = account.navigation();
        auto* channels = window.findChild<ChannelTree*>(
            QStringLiteral("channelList"));
        auto* tabs = window.findChild<QTabBar*>(
            QStringLiteral("navigationTabs"));
        auto* dock = window.findChild<QStackedWidget*>(
            QStringLiteral("threadStack"));
        QVERIFY(channels);
        QVERIFY(tabs);
        QVERIFY(dock);
        QTRY_VERIFY(storage.getChannelById(QStringLiteral("channel")));
        QTRY_VERIFY(storage.getChannelById(QStringLiteral("channel_other")));
        QTRY_VERIFY(account.conversations().teamState(QStringLiteral("team"))
            && account.conversations().teamState(QStringLiteral("team"))
                   ->category(QStringLiteral("dm")));

        auto* foreign = storage.getChannelById(QStringLiteral("channel_other"));
        for (int thread : {601, 602, 603}) {
            QJsonObject root = post(thread);
            root.insert(QStringLiteral("channel_id"), QStringLiteral("channel_other"));
            foreign->addPost(root);
        }

        navigation.openChannel(QStringLiteral("channel"));
        QTRY_VERIFY(channels->getCurrentPage());
        QTRY_COMPARE(channels->getCurrentPage()->getChannel().id,
                     QStringLiteral("channel"));
        QTRY_COMPARE(tabs->count(), 1);
        auto* pin = window.findChild<QAction*>(QStringLiteral("tabPinAction"));
        QVERIFY(pin);
        QCOMPARE(pin->text(), QStringLiteral("Pin tab"));
        pin->trigger();
        QCOMPARE(pin->text(), QStringLiteral("Unpin tab"));

        // Normal click on a foreign thread must create a paired parent tab,
        // not attach that thread to the pinned source channel.
        navigation.openThread(QStringLiteral("channel_other"), rootId(601));
        QTRY_COMPARE(tabs->count(), 2);
        QTRY_COMPARE(channels->getCurrentPage()->getChannel().id,
                     QStringLiteral("channel_other"));
        QTRY_VERIFY(controller.findThread(QStringLiteral("channel_other"), rootId(601)));
        QTRY_VERIFY(!dock->isHidden());
        QCOMPARE(dock->currentWidget(), static_cast<QWidget*>(
            controller.findThread(QStringLiteral("channel_other"), rootId(601))));
        QCOMPARE(tabs->currentIndex(), 1);

        auto* split = window.findChild<QSplitter*>(QStringLiteral("contentSplitter"));
        QVERIFY(split);
        const auto initial = split->sizes();
        const int total = initial.value(0) + initial.value(1);
        const int desired = total / 2 + 40;
        split->setSizes({total - desired, desired});
        const int dragged = split->sizes().value(1);
        if (!autoResize)
            QVERIFY(dragged != initial.value(1));

        // Returning to the pinned tab and opening another thread from the
        // same foreign channel must reuse its already existing parent tab.
        tabs->setCurrentIndex(0);
        QTRY_COMPARE(channels->getCurrentPage()->getChannel().id,
                     QStringLiteral("channel"));
        QCOMPARE(pin->text(), QStringLiteral("Unpin tab"));
        QVERIFY(dock->isHidden());
        QVERIFY(!controller.findThread(foreign->id, rootId(601)));

        // A passive return restores the same thread without keeping a hidden
        // timeline. Closing it explicitly must consume the remembered pane.
        tabs->setCurrentIndex(1);
        QTRY_VERIFY(!dock->isHidden());
        QTRY_VERIFY(controller.findThread(foreign->id, rootId(601)));
        QCOMPARE(dock->currentWidget(), static_cast<QWidget*>(
            controller.findThread(foreign->id, rootId(601))));
        QCOMPARE(tabs->count(), 2);
        QTRY_COMPARE(split->sizes().value(1), dragged);
        emit channels->getCurrentPage()->threadToggleRequested(rootId(601));
        QTRY_VERIFY(dock->isHidden());
        tabs->setCurrentIndex(0);
        tabs->setCurrentIndex(1);
        QVERIFY(dock->isHidden());
        tabs->setCurrentIndex(0);
        navigation.openThread(QStringLiteral("channel_other"), rootId(602));
        QTRY_COMPARE(tabs->count(), 2);
        QTRY_COMPARE(tabs->currentIndex(), 1);
        QTRY_VERIFY(controller.findThread(QStringLiteral("channel_other"), rootId(602)));
        QCOMPARE(dock->currentWidget(), static_cast<QWidget*>(
            controller.findThread(QStringLiteral("channel_other"), rootId(602))));

        // Middle-click / move-to-tab is an explicit independent presentation.
        // It must create only a thread tab, even with contextual mode enabled.
        tabs->setCurrentIndex(0);
        navigation.openThreadInTab(QStringLiteral("channel_other"), rootId(603));
        QTRY_COMPARE(tabs->count(), 3);
        QTRY_VERIFY(controller.findThread(QStringLiteral("channel_other"), rootId(603)));
        auto* independent = controller.findThread(
            QStringLiteral("channel_other"), rootId(603));
        QVERIFY(independent->property("threadTabbed").toBool());
        auto* surface = window.findChild<QStackedWidget*>(
            QStringLiteral("navigationSurfaceStack"));
        QVERIFY(surface);
        QCOMPARE(surface->currentWidget(), static_cast<QWidget*>(independent));

        // Another ordinary thread click from an independent thread tab
        // switches back to the existing parent channel, never cross-docks.
        navigation.openThread(QStringLiteral("channel"), rootId(604));
        QTRY_COMPARE(tabs->count(), 3);
        QTRY_COMPARE(tabs->currentIndex(), 0);
        QTRY_COMPARE(channels->getCurrentPage()->getChannel().id,
                     QStringLiteral("channel"));
        QTRY_VERIFY(controller.findThread(QStringLiteral("channel"), rootId(604)));
        QCOMPARE(dock->currentWidget(), static_cast<QWidget*>(
            controller.findThread(QStringLiteral("channel"), rootId(604))));

        // A thread-only tab for A must also retire a foreign dock from B,
        // without turning the explicit thread into a paired channel tab.
        navigation.openThread(QStringLiteral("channel_other"), rootId(601));
        QTRY_COMPARE(tabs->currentIndex(), 1);
        QTRY_VERIFY(!dock->isHidden());
        navigation.openThreadInTab(QStringLiteral("channel"), rootId(605));
        QTRY_COMPARE(tabs->count(), 4);
        QTRY_VERIFY(controller.findThread(QStringLiteral("channel"), rootId(605)));
        QVERIFY(controller.findThread(QStringLiteral("channel"), rootId(605))
                    ->property("threadTabbed").toBool());
        QTRY_VERIFY(dock->isHidden());
    }

    void historyBackAndForwardHonorContextualThreadPane_data()
    {
        QTest::addColumn<bool>("keyboard");
        QTest::newRow("buttons") << false;
        QTest::newRow("vim") << true;
    }

    void historyBackAndForwardHonorContextualThreadPane()
    {
        Server server;
        server.startupChannels = true;
        server.secondChannel = true;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        MLOptions::instance()->setValue(sessionKey(serverBaseUrl(server)), QByteArray());
        const bool originalPolicy = MLOptions::instance()->value<bool>(
            THREAD_SIDEBAR_FOLLOWS_CHANNEL, THREAD_SIDEBAR_FOLLOWS_CHANNEL_DEFAULT);
        struct RestoreOption {
            bool original;
            ~RestoreOption()
            {
                MLOptions::instance()->setValue(
                    THREAD_SIDEBAR_FOLLOWS_CHANNEL, original);
            }
        } restore {originalPolicy};
        MLOptions::instance()->setValue(THREAD_SIDEBAR_FOLLOWS_CHANNEL, true);

        SingleAccountTestSession fixture(QStringLiteral("fixture-account"));
        auto& [accountManager, account, backendSession, backend] = fixture;
        backend.networkSession().setHost(serverBaseUrl(server));
        auto& storage = backend.getStorage();
        AccountTestSession::seedLoginUser(backend, QJsonObject {{"id", "user"}, {"username", "tester"}});
        QSystemTrayIcon tray;
        MainWindow window(nullptr, tray);
        QVERIFY(attachSnapshotFixture(window, account));
        window.resize(1100, 700);
        window.show();

        auto& controller = NavigationUiController::instance(window);
        auto& navigation = account.navigation();
        auto* channels = window.findChild<ChannelTree*>(
            QStringLiteral("channelList"));
        auto* dock = window.findChild<QStackedWidget*>(
            QStringLiteral("threadStack"));
        auto* back = window.findChild<QAbstractButton*>(
            QStringLiteral("navigationBackButton"));
        auto* forward = window.findChild<QAbstractButton*>(
            QStringLiteral("navigationForwardButton"));
        QVERIFY(channels);
        QVERIFY(dock);
        QVERIFY(back);
        QVERIFY(forward);

        QTRY_VERIFY(storage.getChannelById(QStringLiteral("channel")));
        QTRY_VERIFY(storage.getChannelById(QStringLiteral("channel_other")));
        QTRY_VERIFY(account.conversations().teamState(QStringLiteral("team"))
            && account.conversations().teamState(QStringLiteral("team"))
                   ->category(QStringLiteral("dm")));

        navigation.openChannel(QStringLiteral("channel"));
        QTRY_VERIFY(channels->getCurrentPage());
        QTRY_COMPARE(channels->getCurrentPage()->getChannel().id,
                     QStringLiteral("channel"));
        navigation.openThread(QStringLiteral("channel"), rootId(501));
        QTRY_VERIFY(controller.findThread(QStringLiteral("channel"), rootId(501)));
        QTRY_VERIFY(!dock->isHidden());

        navigation.openChannel(QStringLiteral("channel_other"));
        QTRY_VERIFY(channels->getCurrentPage());
        QTRY_COMPARE(channels->getCurrentPage()->getChannel().id,
                     QStringLiteral("channel_other"));
        QTRY_VERIFY(dock->isHidden());
        QTRY_VERIFY(back->isEnabled());

        auto* vim = VimOptions::enabled();
        const auto savedVim = vim->value();
        const auto restoreVim = qScopeGuard([&] { vim->setValue(savedVim); });
        QFETCH(bool, keyboard);
        vim->setValue(keyboard);

        // Back restores the thread and its parent, not an unrelated right pane
        // beside the conversation we navigated away from.
        if (keyboard) QTest::keyClick(&window, Qt::Key_O, Qt::ControlModifier);
        else back->click();
        QTRY_COMPARE(channels->getCurrentPage()->getChannel().id,
                     QStringLiteral("channel"));
        QTRY_VERIFY(!dock->isHidden());
        QTRY_VERIFY(controller.findThread(QStringLiteral("channel"), rootId(501)));
        QCOMPARE(dock->currentWidget(),
                 static_cast<QWidget*>(controller.findThread(
                     QStringLiteral("channel"), rootId(501))));

        // Forward returns to the other conversation and closes the dock.
        QTRY_VERIFY(forward->isEnabled());
        if (keyboard) QTest::keyClick(&window, Qt::Key_I, Qt::ControlModifier);
        else forward->click();
        QTRY_COMPARE(channels->getCurrentPage()->getChannel().id,
                     QStringLiteral("channel_other"));
        QTRY_VERIFY(dock->isHidden());

        // With the contextual option disabled, Back may show the independent
        // thread without replacing the current conversation.
        MLOptions::instance()->setValue(THREAD_SIDEBAR_FOLLOWS_CHANNEL, false);
        QTRY_VERIFY(back->isEnabled());
        back->click();
        QTRY_COMPARE(channels->getCurrentPage()->getChannel().id,
                     QStringLiteral("channel_other"));
        QTRY_VERIFY(!dock->isHidden());
        QVERIFY(controller.findThread(QStringLiteral("channel"), rootId(501)));
    }

    void backHistoryRestoresMeasuredPostCenter()
    {
        Server server;
        // Fully measured compact replies must still exceed the viewport.
        server.replyCount = 48;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        SingleAccountTestSession fixture(QStringLiteral("fixture-account"));
        auto& [accountManager, account, backendSession, backend] = fixture;
        backend.networkSession().setHost(serverBaseUrl(server));
        auto& storage = backend.getStorage();
        AccountTestSession::seedLoginUser(backend, QJsonObject {{"id", "user"}, {"username", "tester"}});
        auto* team = storage.addTeam(QJsonObject {{"id", "team"}, {"name", "team"}});
        auto* channel = storage.addGroupChannel(
            QJsonObject {{"id", "channel"}, {"type", "G"},
                         {"display_name", "Test chat"}});
        QVERIFY(channel);
        QJsonObject root = post(41);
        root.insert("reply_count", server.replyCount);
        root.insert("last_reply_at", 1000000000000LL + 41000 + server.replyCount);
        channel->addPost(root);
        // This fixture tests geometry restoration, not sparse cursor seek.
        // Give both presentations the same complete, resident thread.
        for (int reply = 1; reply <= server.replyCount; ++reply) {
            channel->addPost(post(41, reply));
        }

        QSystemTrayIcon tray;
        MainWindow window(nullptr, tray);
        QVERIFY(attachSnapshotFixture(window, account));
        window.findChild<ChannelTree*>(QStringLiteral("channelList"))->addTeam(backend, *team);
        auto& ui = NavigationUiController::instance(window);
        window.resize(1000, 700);
        window.show();

        auto& navigation = account.navigation();
        navigation.openThreadInTab(channel->id, rootId(41));
        QTRY_VERIFY(ui.findThread(channel->id, rootId(41)));
        auto* log = ui.findThread(channel->id, rootId(41))
                        ->findChild<ChatLogWidget*>(QStringLiteral("listWidget"));
        QVERIFY(log);
        QTRY_COMPARE(log->itemCount(), server.replyCount + 1);
        QTRY_VERIFY(log->verticalScrollBar()->maximum() > 400);
        QTRY_VERIFY(log->findPost(replyId(41, server.replyCount)));
        QTest::qWait(120); // Drain initial deferred newest-position timers.
        log->scrollToEnd();
        QTRY_VERIFY(log->isAtEnd());
        auto* bar = log->verticalScrollBar();
        // Read from a stable middle viewport with room on both sides.
        // Explicit scrollbar ownership must win over activation's weak tail
        // positioning, just as a real user scroll does.
        QVERIFY2(bar->maximum() > 0, "Measured fixture must allow scrolling away from the live edge");
        bar->triggerAction(QAbstractSlider::SliderSingleStepSub);
        bar->setValue(bar->maximum() / 2);
        QTRY_VERIFY(bar->value() > 0 && bar->value() < bar->maximum());
        QTRY_VERIFY(!log->isAtEnd());

        ChatLogWidget::SemanticViewportBookmark before;
        QTRY_VERIFY(log->captureSemanticViewportBookmark(before));
        QVERIFY(before.point == LongListWidget::SemanticAnchorPoint::ItemCenter);

        navigation.openThreadInTab(channel->id, rootId(42));
        QTRY_VERIFY(ui.findThread(channel->id, rootId(42)));
        auto* back = window.findChild<QAbstractButton*>(
            QStringLiteral("navigationBackButton"));
        QVERIFY(back);
        QTRY_VERIFY(back->isEnabled());
        back->click();

        QTRY_VERIFY(ui.findThread(channel->id, rootId(41)));
        auto* restored = ui.findThread(channel->id, rootId(41))
                             ->findChild<ChatLogWidget*>(QStringLiteral("listWidget"));
        QVERIFY(restored);
        QTRY_VERIFY(semanticBookmarkRestored(restored, before));
        QVERIFY(!restored->isAtEnd());
    }

    void coldThreadsOpenInSuccessiveTabs()
    {
        Server server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        SingleAccountTestSession fixture(QStringLiteral("fixture-account"));
        auto& [accountManager, account, backendSession, backend] = fixture;
        backend.networkSession().setHost(serverBaseUrl(server));
        auto& storage = backend.getStorage();
        AccountTestSession::seedLoginUser(backend, QJsonObject {{"id", "user"}, {"username", "tester"}});
        auto* team = storage.addTeam(QJsonObject {{"id", "team"}, {"name", "team"}});
        auto* channel = storage.addGroupChannel(QJsonObject {{"id", "channel"}, {"type", "G"},
                                                            {"display_name", "Test chat"}});
        QVERIFY(channel);
        channel->addPost(post(1)); // Only the first Following entry has a resident root.
        QSystemTrayIcon tray;
        MainWindow window(nullptr, tray);
        QVERIFY(attachSnapshotFixture(window, account));
        window.findChild<ChannelTree*>(QStringLiteral("channelList"))->addTeam(backend, *team);
        auto& ui = NavigationUiController::instance(window);
        window.resize(1000, 700);
        window.show();
        auto* tabs = window.findChild<QTabBar*>(QStringLiteral("navigationTabs"));
        QVERIFY(tabs);
        const int initialTabs = tabs->count();
        auto& navigation = account.navigation();
        for (int thread = 1; thread <= 8; ++thread) {
            navigation.openThreadInTab(channel->id, rootId(thread));
            QTRY_VERIFY(ui.findThread(channel->id, rootId(thread)));
            auto* area = ui.findThread(channel->id, rootId(thread));
            auto* list = area->findChild<ChatLogWidget*>(QStringLiteral("listWidget"));
            QVERIFY(list);
            QTRY_COMPARE(list->itemCount(), 4);
            QTRY_VERIFY(list->findPost(replyId(thread, 3)));
            QVERIFY(area->isVisible());
            QVERIFY(area->property("threadTabbed").toBool());

            // Inactive tabs retain their semantic destination, not a hidden
            // ChatArea, its post source, or any pending view state.
            for (int previous = 1; previous < thread; ++previous) {
                QTRY_VERIFY(!ui.findThread(channel->id, rootId(previous)));
            }
        }
        QCOMPARE(tabs->count(), initialTabs + 8);
        QCOMPARE(server.postLookups.size(), 7);
        QVERIFY(!server.postLookups.contains(rootId(1)));

        // An inactive tab must reconstruct its view on activation without
        // creating another tab entry or losing its saved destination.
        navigation.openThreadInTab(channel->id, rootId(1));
        QTRY_VERIFY(ui.findThread(channel->id, rootId(1)));
        auto* reopened = ui.findThread(channel->id, rootId(1));
        QTRY_VERIFY(reopened->findChild<ChatLogWidget*>(QStringLiteral("listWidget"))
                        ->findPost(replyId(1, 3)));
        QVERIFY(reopened->isVisible());
        QCOMPARE(tabs->count(), initialTabs + 8);
        QTRY_VERIFY(!ui.findThread(channel->id, rootId(8)));

        // Rapid tab switches while root requests are in flight must not keep
        // invisible thread views alive or require their replies to arrive.
        server.delayMs = 50;
        for (int thread = 21; thread <= 28; ++thread) {
            navigation.openThreadInTab(channel->id, rootId(thread));
            QTRY_VERIFY(ui.findThread(channel->id, rootId(thread)));
            for (int previous = 21; previous < thread; ++previous) {
                QTRY_VERIFY(!ui.findThread(channel->id, rootId(previous)));
            }
        }
        QCOMPARE(tabs->count(), initialTabs + 16);
        auto* latest = ui.findThread(channel->id, rootId(28));
        QVERIFY(latest);
        auto* latestList = latest->findChild<ChatLogWidget*>(QStringLiteral("listWidget"));
        QVERIFY(latestList);
        QTRY_COMPARE(latestList->itemCount(), 4);
        QTRY_VERIFY(latestList->findPost(replyId(28, 3)));
        QVERIFY(latest->isVisible());
        QTRY_VERIFY(server.postLookups.contains(rootId(28)));

        // A previously inactive cold thread only needs to materialize when
        // selected again; old, delayed responses cannot resurrect its view.
        navigation.openThreadInTab(channel->id, rootId(21));
        QTRY_VERIFY(ui.findThread(channel->id, rootId(21)));
        auto* revisited = ui.findThread(channel->id, rootId(21));
        auto* revisitedList = revisited->findChild<ChatLogWidget*>(QStringLiteral("listWidget"));
        QVERIFY(revisitedList);
        QTRY_COMPARE(revisitedList->itemCount(), 4);
        QTRY_VERIFY(revisitedList->findPost(replyId(21, 3)));
        QVERIFY(revisited->isVisible());
        QCOMPARE(tabs->count(), initialTabs + 16);
        QTRY_VERIFY(!ui.findThread(channel->id, rootId(28)));
    }

    void missingRootFailureCanBeRetried()
    {
        Server server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        SingleAccountTestSession fixture(QStringLiteral("missingRootFailureCanBeRetried"));
        auto& [manager, account, session, backend] = fixture;
        backend.networkSession().setHost(serverBaseUrl(server));
        AccountTestSession::seedLoginUser(backend, QJsonObject {{"id", "user"}, {"username", "tester"}});
        auto* channel = backend.getStorage().addGroupChannel(
            QJsonObject {{"id", "channel"}, {"type", "G"}});
        ThreadPostSource source(account.posts(), *channel, rootId(90));
        QCOMPARE(source.itemCount(), 1);
        QCOMPARE(source.indexOfPost(rootId(90)), 0);
        QVERIFY(!source.isAvailable(0));
        QSignalSpy finished(&source, &AbstractPostSource::rangeRequestFinished);
        QSignalSpy failed(&source, &ThreadPostSource::rangeRequestFailed);
        server.failPost = true;
        source.requestRange(0, 0, AbstractPostSource::RequestReason::EnsureVisible, 0);
        QTRY_COMPARE(finished.size(), 1);
        QCOMPARE(failed.size(), 1);
        QCOMPARE(source.itemCount(), 1);
        QVERIFY(!source.isAvailable(0));
        server.failPost = false;
        source.requestRange(0, 0, AbstractPostSource::RequestReason::EnsureVisible, 0);
        QTRY_COMPARE(finished.size(), 2);
        QCOMPARE(failed.size(), 1);
        QCOMPARE(source.itemCount(), 4);
        QVERIFY(source.isAvailable(0));
        QCOMPARE(server.postLookups.size(), 2);
        QCOMPARE(server.threadLookups.size(), 0); // Root demand does not enumerate replies.
    }

    void rootDeliveredByAnotherRequestResolvesSummary()
    {
        SingleAccountTestSession fixture(QStringLiteral("rootDeliveredByAnotherRequestResolvesSummary"));
        auto& [manager, account, session, backend] = fixture;
        AccountTestSession::seedLoginUser(backend, QJsonObject {{"id", "user"}, {"username", "tester"}});
        auto* channel = backend.getStorage().addGroupChannel(
            QJsonObject {{"id", "channel"}, {"type", "G"}});
        const QString root = rootId(94);
        {
            ThreadPostSource source(account.posts(), *channel, root);
            QCOMPARE(source.itemCount(), 1);
            channel->addPost(post(94));
            QCOMPARE(source.itemCount(), 4);
            QVERIFY(source.isAvailable(0));
            QVERIFY(account.posts().isPostLeased(channel->id, root));
        }
        QVERIFY(!account.posts().isPostLeased(channel->id, root));
    }

    void expandedSidebarNeedsTheFirstUnreadBody()
    {
        SingleAccountTestSession fixture(QStringLiteral("preview-account"));
        auto& [accountManager, account, backendSession, backend] = fixture;
        AccountTestSession::seedLoginUser(backend, QJsonObject{{"id", "user"}, {"username", "tester"}});
        auto* channel = backend.getStorage().addGroupChannel(QJsonObject{{"id", "channel"}, {"type", "G"}});
        QVERIFY(channel);
        channel->header = QStringLiteral("Topic A");
        QCOMPARE(sidebarConversationPreview(&account, channel->id), QStringLiteral("Topic A"));
        channel->addPost(post(30));
        channel->addPost(post(31));
        channel->addPost(post(31, 1));
        QCOMPARE(sidebarConversationPreview(&account, channel->id), QStringLiteral("Thread 31, post 0"));
        channel->last_post_at = channel->last_root_post_at = 1800000000000ULL;
        QCOMPARE(sidebarConversationPreview(&account, channel->id),
                 QLocale().toString(QDateTime::fromMSecsSinceEpoch(1800000000000LL), QLocale::ShortFormat));
        channel->last_post_at = channel->last_root_post_at = 0;
        channel->total_msg_count = 2;
        channel->total_msg_count_root = 2;
        channel->has_total_msg_count_root = true;
        auto& model = account.conversations();
        model.applyServerPostUnread(channel->id, QJsonObject{{"msg_count", 0}, {"msg_count_root", 0}});
        QCOMPARE(sidebarUnreadPreview(&account, channel->id), QStringLiteral("Thread 30, post 0"));
        channel->total_msg_count = channel->total_msg_count_root = 3;
        QCOMPARE(sidebarUnreadPreview(&account, channel->id),
                 QCoreApplication::translate("Mattermost::ChannelTree", "Unread: %1").arg(3));
    }

#ifdef MATTERLEAST_HAS_DIRECTORY
    void transientProfileKeepsDomainLoginEditorOpen()
    {
        SingleAccountTestSession fixture(QStringLiteral("profile-directory"));
        auto& backend = fixture.backend;
        QVERIFY(AccountTestSession::seedLoginUser(backend, {{"id", "user"}, {"username", "user-a"}}));
        auto* peer = backend.getStorage().addUser({{"id", "peer"}, {"username", "user-b"}});
        QVERIFY(peer);
        ActiveDirectory directory(backend, fixture.account.id(), QStringLiteral("profile-identity"));
        QPointer<UserProfileDialog> profile = UserProfileDialog::showTransient(fixture.account, *peer);
        auto* link = profile->findChild<QAction*>("linkDomainLogin");
        QVERIFY(link && !link->isVisible());
        AccountTestSession::seedDirectoryName(directory, "user-b", "User B");
        AccountTestSession::seedDirectoryName(directory, "user-c", "User C");
        QVERIFY(link->isVisible());
        QCOMPARE(profile->contextMenuPolicy(), Qt::ActionsContextMenu);
        QVERIFY(profile->actions().contains(link));
        link->trigger();
        auto* editor = profile->findChild<QDialog*>();
        QVERIFY(editor && editor->isVisible());
        QEvent deactivate(QEvent::WindowDeactivate);
        QApplication::sendEvent(profile, &deactivate);
        QApplication::processEvents();
        QVERIFY(profile && profile->isVisible());
        auto* input = editor->findChild<QLineEdit*>();
        auto* buttons = editor->findChild<QDialogButtonBox*>();
        QVERIFY(input && buttons);
        input->setText("user-c@example.invalid");
        QVERIFY(!buttons->button(QDialogButtonBox::Ok)->isEnabled());
        input->setText("user-c");
        buttons->button(QDialogButtonBox::Ok)->click();
        QApplication::processEvents();
        QVERIFY(profile && profile->isVisible());
        QCOMPARE(directory.manualLogin("peer"), QStringLiteral("user-c"));
        auto* linked = profile->findChild<QLabel*>("ad_linkedLoginValue");
        QVERIFY(linked && linked->isVisible());
        QCOMPARE(linked->text(), QStringLiteral("user-c"));
        link->trigger();
        auto* reset = QApplication::activeModalWidget();
        QVERIFY(reset && reset->parentWidget() == profile);
        auto* login = reset->findChild<QLineEdit*>();
        QVERIFY(login);
        QCOMPARE(login->text(), QStringLiteral("user-c"));
        login->clear();
        reset->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok)->click();
        QVERIFY(directory.manualLogin("peer").isEmpty());
        QVERIFY(linked->isHidden());
        QApplication::sendEvent(profile, &deactivate);
        QTRY_VERIFY(!profile);
    }

    void automaticDirectoryRequiresMatchingIdentityAndHonorsDisconnect()
    {
        SingleAccountTestSession fixture(QStringLiteral("automatic-directory"));
        auto& backend = fixture.backend;
        QVERIFY(AccountTestSession::seedLoginUser(backend, {{"id", "user"}, {"username", "user-a"}}));
        // Disconnect persists an opt-out. A rerun must start with a fresh identity.
        ActiveDirectory directory(backend, fixture.account.id(), QUuid::createUuid().toString());
        AccountTestSession::simulateDirectoryProbe(directory, "user-b");
        QVERIFY(!directory.enabled());
        AccountTestSession::simulateDirectoryProbe(directory, "user-a");
        QVERIFY(directory.enabled());
        QCOMPARE(backend.getLoginUser().getDisplayName(), QStringLiteral("Имя Фамилия"));
        QVERIFY(!AccountTestSession::directoryRequestPending(directory, "user-a"));
        directory.setConnected(false);
        AccountTestSession::simulateDirectoryProbe(directory, "user-a");
        QVERIFY(!directory.enabled());
        QCOMPARE(backend.getLoginUser().getDisplayName(), QStringLiteral("user-a"));
    }

    void directHeadersFollowDirectoryChanges()
    {
        Server server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        SingleAccountTestSession fixture(QStringLiteral("direct-header"));
        auto& backend = fixture.backend;
        backend.networkSession().setHost(serverBaseUrl(server));
        QVERIFY(AccountTestSession::seedLoginUser(backend, {{"id", "user"}, {"username", "user-a"}}));
        auto& storage = backend.getStorage();
        QVERIFY(storage.addUser({{"id", "peer"}, {"username", "user-b"}}));
        auto* dm = storage.addDirectChannel({{"id", "dm"}, {"name", "peer__user"}, {"type", "D"}});
        QVERIFY(dm);
        const auto original = dm->display_name;
        auto* directory = new ActiveDirectory(backend, fixture.account.id(), QStringLiteral("test-identity"));
        ChatArea chat(&fixture.account, *dm, {}, false);
        ChatArea thread(&fixture.account, *dm, QStringLiteral("root"), &chat);
        chat.show();
        thread.show();
        auto* title = chat.findChild<QLabel*>("titleLabel");
        auto* link = thread.findChild<QLabel*>("titleLabel");
        QVERIFY(title && link);
        QCOMPARE(title->text(), original);
        const QString local = QStringLiteral("User B & <Team A>");
        AccountTestSession::seedDirectoryName(*directory, QStringLiteral("user-b"), local);
        QCOMPARE(title->text(), local);
        const auto* resolved = storage.getUserById("peer");
        QVERIFY(resolved);
        QCOMPARE(resolved->getDisplayName(), local);
        QCOMPARE(storage.getUserDisplayNameByUserId("peer"), local);
        QCOMPARE(storage.directoryName("uncached-id", "user-b"), local);
        QCOMPARE(dm->localDisplayName(), local);
        auto* group = storage.addGroupChannel({{"id", "group"}, {"type", "G"}, {"display_name", "Group"}});
        QVERIFY(group);
        group->addMember(storage, {{"user_id", "peer"}});
        group->addMember(storage, {{"user_id", "user"}});
        const auto originalGroup = group->display_name;
        QCOMPARE(group->localDisplayName(), local);
        QCOMPARE(group->display_name, originalGroup);
        BackendPost post(QJsonObject{{"id", "post"}, {"user_id", "peer"}, {"channel_id", "dm"}}, storage);
        QCOMPARE(post.getDisplayAuthorName(), local);
        QCOMPARE(post.serverAuthorName(), original);
        QCOMPARE(resolved->serverDisplayName(), original);
        QVERIFY(!AccountTestSession::directoryRequestPending(*directory, "user-b"));
        QCOMPARE(title->textFormat(), Qt::PlainText);
        QVERIFY(link->text().contains(local.toHtmlEscaped()));
        link->linkHovered(QStringLiteral("channel"));
        QVERIFY(link->text().contains(local.toHtmlEscaped()));
        QCOMPARE(dm->display_name, original);
        const auto snapshot = directory->nameSnapshot();
        const auto bytes = QJsonDocument(snapshot).toJson();
        QVERIFY(!bytes.contains("private-field"));
        directory->setConnected(false);
        QCOMPARE(storage.getUserDisplayNameByUserId("peer"), original);
        QCOMPARE(post.getDisplayAuthorName(), original);
        QCOMPARE(group->localDisplayName(), originalGroup);
        QCOMPARE(title->text(), original);
        QVERIFY(!link->text().contains(local.toHtmlEscaped()));

        // Simulate a fresh session with a provisional DM peer.
        auto* peer = storage.getUserById("peer");
        QVERIFY(peer);
        peer->cachedSidebarProfile = true;
        AccountTestSession::seedDirectoryName(*directory, "user-c", "User C");
        auto other = snapshot;
        other.insert("domain", "other.invalid");
        directory->restoreNames(other);
        QVERIFY(fixture.account.directoryName(*peer, true).isEmpty());
        other = snapshot;
        other.insert("provider", "other");
        directory->restoreNames(other);
        QVERIFY(fixture.account.directoryName(*peer, true).isEmpty());
        const auto saved = QJsonDocument::fromJson(bytes).object();
        const auto aged = [&](int hours) {
            auto data = saved;
            auto row = data.value("names").toObject().value("user-b").toObject();
            row.insert("expires", double(QDateTime::currentMSecsSinceEpoch() + (4LL - hours) * 3600000));
            data.insert("names", QJsonObject{{"user-b", row}});
            return data;
        };
        directory->restoreNames(aged(31 * 24));
        QVERIFY(fixture.account.directoryName(*peer, true).isEmpty());
        directory->restoreNames(aged(16));
        peer->cachedSidebarProfile = false;
        QCOMPARE(fixture.account.directoryName(*peer, true), local);
        QVERIFY(!AccountTestSession::directoryRequestPending(*directory, "user-b"));

        // A weekend-old name is visible even before the peer is confirmed.
        const auto weekend = aged(72);
        directory->restoreNames(weekend);
        peer->cachedSidebarProfile = true;
        QCOMPARE(fixture.account.directoryName(*peer, true), local);
        QVERIFY(!AccountTestSession::directoryRequestPending(*directory, "user-b"));
        directory->setPreferences(DirectoryPolicy::Russian, DirectoryPolicy::Initials, false, false);
        peer->cachedSidebarProfile = false;
        QCOMPARE(storage.getUserDisplayNameByUserId("peer"), QStringLiteral("Фамилия И. О."));
        QCOMPARE(fixture.account.directoryName(*peer, true), QStringLiteral("Фамилия И. О."));
        QVERIFY(AccountTestSession::directoryRequestPending(*directory, "user-b"));
        QCOMPARE(directory->nameSnapshot().value("names").toObject().value("user-b"),
                 weekend.value("names").toObject().value("user-b"));
        directory->setConnected(false);
    }
#endif

    void threadHeaderTargetsParentTimeline()
    {
        Server server;
        server.channelRootCount = 12;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        SingleAccountTestSession fixture(QStringLiteral("thread-header"));
        auto& account = fixture.account;
        auto& backend = fixture.backend;
        backend.networkSession().setHost(serverBaseUrl(server));
        QVERIFY(AccountTestSession::seedLoginUser(backend, {{"id", "user"}, {"username", "tester"}}));
        auto* channel = backend.getStorage().addGroupChannel(
            QJsonObject{{"id", "channel"}, {"type", "G"}});
        QVERIFY(channel);
        const QString id = channelPostId(6);
        auto root = channelPost(6);
        root.insert("reply_count", 3);
        QVERIFY(channel->addPost(root));
        ChatArea thread(&account, *channel, id, nullptr);
        auto* title = thread.findChild<QLabel*>(QStringLiteral("titleLabel"));
        QVERIFY(title);
        const auto saved = Aliases::Store::instance().snapshot();
        const auto restoreAliases = qScopeGuard([&] { Aliases::Store::instance().replace(saved); });
        const auto actions = thread.findChildren<QAction*>("conversationAlias");
        QCOMPARE(actions.size(), 1);
        auto* action = actions.first();
        QCOMPARE(action->text(), QStringLiteral("Add alias…"));
        {
            SettingsWindow settings;
            auto* enabled = settings.findChild<QCheckBox*>(Aliases::enabled);
            auto* header = settings.findChild<QCheckBox*>(Aliases::thread);
            QVERIFY(enabled && header);
            header->click();
            QVERIFY(action->isVisible());
            enabled->click();
            QVERIFY(!action->isVisible());
            action->trigger();
            QVERIFY(!thread.findChild<QInputDialog*>());
            QMenu channelMenu;
            ConversationActionsMenu::populate(channelMenu, account, channel->id, {}, &thread);
            auto* channelAlias = channelMenu.findChild<QAction*>("conversationAlias");
            QVERIFY(channelAlias && !channelAlias->isVisible());
            enabled->click();
            QVERIFY(action->isVisible() && channelAlias->isVisible());
            enabled->click();
            static_cast<QDialog&>(settings).reject();
            QVERIFY(action->isVisible() && channelAlias->isVisible());
        }
        action->trigger();
        auto* editor = thread.findChild<QInputDialog*>();
        QVERIFY(editor);
        auto* input = editor->findChild<QLineEdit*>();
        QVERIFY(input && input->isClearButtonEnabled());
        QCOMPARE(editor->windowTitle(), QStringLiteral("Add thread alias"));
        QVERIFY(editor->labelText().contains(QStringLiteral("Only you")));
        input->setText(QStringLiteral("Thread A"));
        editor->accept();
        action->trigger();
        auto* edit = thread.findChild<QInputDialog*>();
        if (edit == editor) edit = thread.findChildren<QInputDialog*>().last();
        QVERIFY(edit && edit != editor);
        QCOMPARE(edit->windowTitle(), QStringLiteral("Edit thread alias"));
        QVERIFY(edit->labelText().contains(QStringLiteral("Clear the field")));
        edit->reject();
        auto* alias = thread.findChild<QLabel*>("threadAlias");
        auto* in = thread.findChild<QLabel*>("threadIn");
        QVERIFY(alias && !alias->isHidden() && in);
        QCOMPARE(alias->text(), QStringLiteral("Thread A"));
        QVERIFY(in->text().startsWith(QLatin1Char(' ')) && in->text().endsWith(QLatin1Char(' ')));
        QVERIFY(in->fontMetrics().height() <= title->fontMetrics().height());
        auto* button = thread.findChild<QWidget*>("chatActionsButton");
        auto* panel = alias->parentWidget();
        QVERIFY(button && panel);
        panel->resize(360, panel->height());
        panel->layout()->activate();
        const auto height = panel->height();
        const auto aliasId = Aliases::key(account.id(), channel->id, id);
        Aliases::Store::instance().save(aliasId, QString(500, QLatin1Char('A')));
        panel->layout()->activate();
        QCOMPARE(panel->height(), height);
        QVERIFY(alias->geometry().right() < button->geometry().left());
        QVERIFY(panel->rect().contains(button->geometry()));
        Aliases::Store::instance().save(aliasId, QStringLiteral("Thread A"));
        auto* body = channel->postIdToPost.value(id);
        QVERIFY(body);
        const auto previousMessage = body->message;
        body->message = QString(500, QLatin1Char('Z')) + QStringLiteral("\nhidden");
        emit channel->onPostEdited(*body);
        QCOMPARE(alias->toolTip(), QStringLiteral("<qt>") + QString(119, QLatin1Char('Z'))
                 + QStringLiteral("…</qt>"));
        emit channel->onPostDeleted(id);
        body->isDeleted = true;
        QTRY_COMPARE(alias->toolTip(), QStringLiteral("Thread"));
        QVERIFY(!thread.windowTitle().contains(QStringLiteral("ZZZ")));
        body->isDeleted = false;
        body->message = previousMessage;
        emit channel->onPostEdited(*body);
        auto& navigation = account.navigation();
        QSignalSpy requests(&navigation, &AppNavigationService::channelRequested);
        QSignalSpy tabs(&navigation, &AppNavigationService::tabRequested);

        auto* links = MLOptions::instance()->optionObject<bool>(
            OPEN_UNREAD_CONVERSATION_THREAD, OPEN_UNREAD_CONVERSATION_THREAD_DEFAULT);
        const auto previous = links->value();
        const auto restoreLinks = qScopeGuard([&] { links->setValue(previous); });
        links->setValue(true);
        // A regular permalink to the same root still opens its thread.
        navigation.openPost(id);
        QTRY_COMPARE(requests.size(), 1);
        QCOMPARE(requests.takeFirst().at(2).toString(), id);

        title->linkActivated(id);
        QTRY_COMPARE(requests.size(), 1);
        QCOMPARE(requests.first().at(0).toString(), channel->id);
        QCOMPARE(requests.first().at(1).toString(), id);
        QVERIFY(requests.first().at(2).toString().isEmpty());
        QVERIFY(requests.first().at(3).toStringList().contains(channelPostId(5)));
        QVERIFY(requests.first().at(3).toStringList().contains(channelPostId(7)));

        QTest::mouseClick(title, Qt::MiddleButton);
        QTRY_COMPARE(tabs.size(), 1);
        QCOMPARE(tabs.first().at(0).toString(), channel->id);
        QVERIFY(tabs.first().at(1).toString().isEmpty());
        QCOMPARE(tabs.first().at(2).toString(), id);

        requests.clear();
        tabs.clear();
        SettingsWindow settings;
        auto* toggle = settings.findChild<QCheckBox*>("openUnreadConversationThread");
        QVERIFY(toggle && toggle->isChecked());
        toggle->click();
        settings.applyNewSettings();
        QVERIFY(!links->value().toBool());
        server.unreadRootTarget = id;
        navigation.openPost(id);
        QTRY_COMPARE(requests.size(), 1);
        QCOMPARE(requests.first().at(1).toString(), id);
        QVERIFY(requests.first().at(2).toString().isEmpty());
        QVERIFY(requests.takeFirst().at(3).toStringList().contains(channelPostId(5)));
        QVERIFY(navigation.openPostInTab(channelPostId(8)));
        QTRY_COMPARE(tabs.size(), 1);
        QVERIFY(tabs.first().at(1).toString().isEmpty());
        QCOMPARE(tabs.first().at(2).toString(), channelPostId(8));

        auto reply = channelPost(13);
        reply.insert("root_id", id);
        auto* cachedReply = channel->addPost(reply);
        QVERIFY(cachedReply && cachedReply->root_id == id);
        navigation.openPost(channelPostId(13));
        QTRY_COMPARE(requests.size(), 1);
        QCOMPARE(requests.first().at(1).toString(), channelPostId(13));
        QCOMPARE(requests.takeFirst().at(2).toString(), id);
        account.setThreadMode(channel->id, ThreadDisplayMode::Inline);
        navigation.openPost(channelPostId(13));
        QTRY_COMPARE(requests.size(), 1);
        QCOMPARE(requests.first().at(1).toString(), channelPostId(13));
        QVERIFY(requests.takeFirst().at(2).toString().isEmpty());
        navigation.openThread(channel->id, id);
        QTRY_COMPARE(requests.size(), 1);
        QCOMPARE(requests.takeFirst().at(2).toString(), id);
        account.setThreadMode(channel->id, ThreadDisplayMode::Classic);
    }

    void unreadBoundaryResetsWhenThreadIsReentered()
    {
        SingleAccountTestSession fixture(QStringLiteral("fixture-account"));
        auto& [accountManager, account, backendSession, backend] = fixture;
        auto& storage = backend.getStorage();
        AccountTestSession::seedLoginUser(backend, QJsonObject{{"id", "user"}, {"username", "tester"}});
        auto* channel = storage.addGroupChannel(QJsonObject{{"id", "channel"}, {"type", "G"}});
        QVERIFY(channel);
        const int thread = 720;
        auto root = post(thread);
        root.insert("reply_count", 2);
        channel->addPost(root);
        auto* first = channel->addPost(post(thread, 1));
        auto* second = channel->addPost(post(thread, 2));
        QVERIFY(first && second);
        auto& following = account.following();
        following.markPostUnread(channel->id, rootId(thread), first->id, first->create_at);
        QCOMPARE(sidebarConversationPreview(&account, channel->id, rootId(thread)),
                 root.value("message").toString());
        QCOMPARE(sidebarUnreadPreview(&account, channel->id, rootId(thread)),
                 first->message.left(256).simplified());

        ChatArea area(&account, *channel, rootId(thread), nullptr);
        // Freeze automatic read progress using the existing bookmark gate;
        // the test controls acknowledgement independently of window activation.
        area.setProperty("sessionBookmark", QStringLiteral("test-bookmark"));
        area.resize(850, 650);
        area.show();
        auto* list = area.findChild<ChatLogWidget*>(QStringLiteral("listWidget"));
        QVERIFY(list);
        const auto hasBoundary = [list](const QString& id) {
            auto* row = list->findPost(id);
            auto* divider = row ? row->findChild<QWidget*>(QStringLiteral("postUnreadBoundary")) : nullptr;
            return divider && !divider->isHidden();
        };
        QTRY_VERIFY(hasBoundary(first->id));
        QVERIFY(!hasBoundary(second->id));
        QCOMPARE(list->itemCount(), 3);
        following.observeVisiblePost(account.conversations(), *channel, rootId(thread),
                                     *second, true, true);
        // The teamless fixture cannot issue a CRT acknowledgement. The
        // account's local read-through cursor is already authoritative while
        // the unread reply count still reflects the pre-acknowledgement state.
        const auto* readEntry = following.findEntry(channel->id, rootId(thread));
        QVERIFY(readEntry);
        QCOMPARE(readEntry->resumeState, FollowingModel::ResumeState::AtEnd);
        QCOMPARE(readEntry->readThroughPostId, second->id);
        QVERIFY(readEntry->unreadReplies > 0);
        QCoreApplication::processEvents();
        QVERIFY(hasBoundary(first->id));
        QVERIFY(!hasBoundary(second->id));

        area.hide();
        QVERIFY(!hasBoundary(first->id));
        area.show();
        QTRY_VERIFY(list->findPost(first->id));
        QCoreApplication::processEvents();
        QVERIFY(!hasBoundary(first->id));
        QVERIFY(!hasBoundary(second->id));

        area.hide();
        following.markPostUnread(channel->id, rootId(thread), second->id, second->create_at);
        area.show();
        QTRY_VERIFY(hasBoundary(second->id));
        QVERIFY(!hasBoundary(first->id));
        QCOMPARE(list->itemCount(), 3);

        // A passive show only restores the line. Explicit Activity navigation
        // must also flash the marked reply, even if no scrolling is needed.
        const auto flashing = [list, id = second->id] {
            auto* tail = list->findPost(id);
            auto* animation = tail ? tail->findChild<QVariantAnimation*>(
                QString(), Qt::FindDirectChildrenOnly) : nullptr;
            return animation && animation->state() == QAbstractAnimation::Running;
        };
        QVERIFY(!flashing());
        const auto* marked = following.findEntry(channel->id, rootId(thread));
        QVERIFY(marked);
        QSignalSpy requested(&account.navigation(), &AppNavigationService::channelRequested);
        openFollowingThread(account, *marked);
        QCOMPARE(requested.size(), 1);
        const auto target = requested.first().at(1).toString();
        QCOMPARE(target, second->id);
        QCOMPARE(requested.first().at(2).toString(), rootId(thread));
        QVERIFY(area.lockNavigationToPost(target, 0));
        area.highlightPostWhenReady(target);
        QTRY_VERIFY(flashing());
        QVERIFY(hasBoundary(target));
        auto* animation = list->findPost(target)->findChild<QVariantAnimation*>(
            QString(), Qt::FindDirectChildrenOnly);
        QVERIFY(animation);
        const auto keys = animation->keyValues();
        QCOMPARE(int(keys.size()), 3);
        QCOMPARE(keys.first().second.toInt(), 0);
        QVERIFY(keys.at(1).second.toInt() > 0);
        QCOMPARE(keys.last().second.toInt(), 0);
        QVERIFY(animation->duration() <= 1000);
        QCOMPARE(following.manualUnreadPostId(channel->id, rootId(thread)), target);

        auto* source = qobject_cast<OutboxPostSource*>(list->source());
        QVERIFY(source);
        emit source->outgoingPostConfirmed();
        QCoreApplication::processEvents();
        QVERIFY(list->findPost(target));
        QVERIFY(!hasBoundary(target));
        QCOMPARE(following.manualUnreadPostId(channel->id, rootId(thread)), target);
        area.hide();
        area.show();
        QTRY_VERIFY(hasBoundary(target));
    }

    void repeatedUnreadArrowSkipsTallReplyUnlessScrolledUp()
    {
        SingleAccountTestSession fixture(QStringLiteral("unread-arrow"));
        auto& account = fixture.account;
        auto& storage = fixture.backend.getStorage();
        QVERIFY(AccountTestSession::seedLoginUser(fixture.backend, {{"id", "reader"}, {"username", "reader"}}));
        QVERIFY(storage.addUser({{"id", "user"}, {"username", "sender"}}));
        auto* channel = storage.addGroupChannel(QJsonObject{{"id", "channel"}, {"type", "G"}});
        QVERIFY(channel);
        const int thread = 721;
        QVERIFY(channel->addPost(post(thread)));
        auto tall = post(thread, 1);
        tall.insert("message", QStringLiteral("Line A\n\n").repeated(80));
        auto* first = channel->addPost(tall);
        QVERIFY(first);
        QVERIFY(channel->addPost(post(thread, 2)));
        QVERIFY(channel->addPost(post(thread, 3)));
        // Seed the unread boundary before the view exists, without activating
        // its manual-unread gate. Keep initial tail layout from reading it.
        auto& following = account.following();
        following.markPostUnread(channel->id, rootId(thread), first->id, first->create_at);
        ChatArea area(&account, *channel, rootId(thread), nullptr);
        area.preparePostNavigation();
        area.setProperty("sessionBookmark", QStringLiteral("test-bookmark"));
        area.resize(850, 650);
        area.show();
        auto* list = area.findChild<ChatLogWidget*>(QStringLiteral("listWidget"));
        QVERIFY(list);
        QTRY_COMPARE(list->itemCount(), 4);
        const auto reply = [list, id = first->id] { return list->findPost(id); };
        QTRY_VERIFY(reply() && reply()->height() > list->viewport()->height());
        list->scrollToIndex(0, LongListWidget::Alignment::Top);
        QTRY_VERIFY(reply() && reply()->y() > 0);

        const auto clickArrow = [list] {
            OverlayScrollToEndEvent request;
            QCoreApplication::sendEvent(list, &request);
            return request.isAccepted();
        };
        const auto atUnreadStart = [list, reply] {
            return list->hasViewportLock() && reply() && reply()->y() == 0;
        };
        QVERIFY(clickArrow());
        QTRY_VERIFY(atUnreadStart());
        QVERIFY(!list->itemVisibility(1).testFlag(LongListWidget::ItemVisibility::Bottom));
        QVERIFY(!list->isAtEnd());

        // Scrolling back above the reply cancels the shortcut for one click.
        list->verticalScrollBar()->triggerAction(QAbstractSlider::SliderSingleStepSub);
        QTRY_VERIFY(reply() && reply()->y() > 0);
        QVERIFY(clickArrow());
        QTRY_VERIFY(atUnreadStart());
        area.setProperty("sessionBookmark", QString());
        list->refreshReadState();
        QCoreApplication::processEvents();
        const auto* entry = following.findEntry(channel->id, rootId(thread));
        QVERIFY(entry);
        QCOMPARE(entry->firstUnreadPostId, first->id);
        QVERIFY(entry->readThroughPostId.isEmpty());

        QVERIFY(clickArrow());
        QTRY_VERIFY(list->isAtEnd());
        QTRY_VERIFY(list->itemVisibility(3).testFlag(LongListWidget::ItemVisibility::Bottom));
    }

    void repeatedUnreadArrowInChannelSurvivesProgrammaticScrollCorrection()
    {
        Server server;
        server.channelRootCount = 4;
        server.tallChannelPosts = true;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        SingleAccountTestSession fixture(QStringLiteral("unread-channel-arrow"));
        auto& account = fixture.account;
        auto& backend = fixture.backend;
        backend.networkSession().setHost(serverBaseUrl(server));
        auto& storage = backend.getStorage();
        QVERIFY(AccountTestSession::seedLoginUser(backend, {{"id", "reader"}, {"username", "reader"}}));
        QVERIFY(storage.addUser({{"id", "user"}, {"username", "sender"}}));
        auto* channel = storage.addGroupChannel({
            {"id", "channel"}, {"type", "G"},
            {"total_msg_count", 4}, {"total_msg_count_root", 4},
            {"last_post_at", channelPost(4).value("create_at")},
            {"last_root_post_at", channelPost(4).value("create_at")}});
        QVERIFY(channel);
        account.conversations().applyServerPostUnread(channel->id, {
            {"msg_count", 1}, {"msg_count_root", 1},
            {"last_viewed_at", channelPost(1).value("create_at")}});
        QCOMPARE(account.conversations().channelUnreadSpan(*channel, true), quint64(3));

        ChatArea area(&account, *channel, QString(), true);
        QVERIFY(!area.isThread);
        area.preparePostNavigation();
        // The test examines scrolling, not read acknowledgement.
        area.setProperty("sessionBookmark", QStringLiteral("test-bookmark"));
        area.resize(850, 650);
        area.show();
        auto* list = area.findChild<ChatLogWidget*>(QStringLiteral("listWidget"));
        QVERIFY(list);
        QTRY_COMPARE(list->itemCount(), 4);
        QTRY_COMPARE(list->property("mattermostOverlayBottomBadgeText").toString(),
                     QStringLiteral("3"));
        list->scrollToIndex(0, LongListWidget::Alignment::Top);
        const QString firstId = channelPostId(2);
        QTRY_VERIFY(list->findPost(firstId)
            && list->findPost(firstId)->height() > list->viewport()->height());
        const int row = list->source()->indexOfPost(firstId);
        QVERIFY(row >= 0);
        const auto clickArrow = [list] {
            OverlayScrollToEndEvent request;
            QCoreApplication::sendEvent(list, &request);
            return request.isAccepted();
        };
        const auto atUnreadStart = [list, firstId] {
            auto* widget = list->findPost(firstId);
            return list->hasViewportLock() && widget && widget->y() == 0;
        };
        QVERIFY(clickArrow());
        QTRY_VERIFY(atUnreadStart());
        QVERIFY(!list->itemVisibility(row).testFlag(LongListWidget::ItemVisibility::Bottom));

        // Programmatic anchor corrections can decrease the scrollbar value
        // even when the user never scrolled upwards. The unread row is still
        // the same tall post and must not trap the next arrow click.
        list->scrollToIndex(row, LongListWidget::Alignment::Bottom);
        const int correctedValue = list->verticalScrollBar()->value();
        list->scrollToIndex(row, LongListWidget::Alignment::Top);
        QVERIFY(list->verticalScrollBar()->value() < correctedValue);
        QTRY_VERIFY(atUnreadStart());
        QVERIFY(clickArrow());
        QTRY_VERIFY(list->isAtEnd());
        QTRY_VERIFY(list->itemVisibility(3).testFlag(LongListWidget::ItemVisibility::Bottom));
        QCOMPARE(account.conversations().channelUnreadSpan(*channel, true), quint64(3));
    }

    void pollSeparatorsKeepTheirNaturalHeight()
    {
        auto* theme = MLOptions::instance()->optionObject<QString>(
            CHAT_THEME, QString::fromLatin1(CHAT_THEME_DEFAULT));
        const auto previous = theme->value();
        const auto restore = qScopeGuard([&] { theme->setValue(previous); });
        theme->setValue(QStringLiteral("bubble"));
        SingleAccountTestSession fixture(QStringLiteral("poll-separators"));
        auto& backend = fixture.backend;
        QVERIFY(AccountTestSession::seedLoginUser(backend, {{"id", "user"}, {"username", "tester"}}));
        auto* channel = backend.getStorage().addGroupChannel({{"id", "channel"}, {"type", "G"}});
        QVERIFY(channel);
        auto* root = channel->addPost(post(101));
        QVERIFY(root);
        root->poll = std::make_unique<BackendPoll>(QStringLiteral("poll-id"), QJsonObject{});
        root->poll->title = QStringLiteral("Which option should be selected by default for new users?");
        root->poll->text = QStringLiteral("**Settings**: anonymous, progress, multiple choices\n**Votes**: 3");
        root->poll->options = {{QStringLiteral("First"), {}, QStringLiteral("vote1")},
                               {QStringLiteral("Second"), {}, QStringLiteral("vote2")}};
        ChatArea area(&fixture.account, *channel, QStringLiteral("team"), false);
        PostWidget widget(fixture.account, *root, nullptr, &area);
        widget.setDayBoundary(QDate(2026, 1, 2));
        // Exercise a row allocated more height than its current content needs.
        widget.resize(640, widget.sizeHint().height() + 240);
        widget.show();
        auto* day = widget.findChild<QWidget*>("postDayBoundary");
        auto* label = widget.findChild<QLabel*>("postDayBoundaryLabel");
        QVERIFY(day && label);
        QTRY_COMPARE(day->height(), day->sizeHint().height());
        QCOMPARE(label->height(), label->sizeHint().height());
        widget.setUnreadBoundary(true);
        auto* unread = widget.findChild<QWidget*>("postUnreadBoundary");
        QVERIFY(unread);
        QTRY_COMPARE(unread->height(), unread->sizeHint().height());
        QCOMPARE(day->height(), day->sizeHint().height());

        auto* card = widget.findChild<QWidget*>("PostPoll");
        auto* author = widget.findChild<QLabel*>("authorName");
        QVERIFY(card && author);
        const auto fits = [&] {
            // Use the same competing hints as LongListWidget.
            widget.resize(widget.width(), qMax(widget.sizeHint().height(),
                                               widget.heightForWidth(widget.width())));
            widget.layout()->activate();
            return card->height() == card->layout()->totalHeightForWidth(card->width())
                && author->y() <= author->fontMetrics().height()
                && card->y() - author->geometry().bottom() <= author->fontMetrics().height();
        };
        QTRY_VERIFY(fits());
        const int wide = card->height();
        widget.resize(300, widget.height());
        QTRY_VERIFY(fits() && card->height() > wide);
        widget.resize(640, widget.height());
        QTRY_VERIFY(fits() && card->height() == wide);
    }

    void threadTimelineHasDaySeparatorsAndRetainsRelativeTimestamps()
    {
        auto* formatOption = MLOptions::instance()->optionObject<bool>(
            THREAD_RELATIVE_TIMESTAMPS, THREAD_RELATIVE_TIMESTAMPS_DEFAULT);
        const bool originalFormat = formatOption->value().toBool();
        formatOption->setValue(true);

        SingleAccountTestSession fixture(QStringLiteral("fixture-account"));
        auto& [accountManager, account, backendSession, backend] = fixture;
        auto& storage = backend.getStorage();
        AccountTestSession::seedLoginUser(backend, QJsonObject{{"id", "user"}, {"username", "tester"}});
        auto* channel = storage.addGroupChannel(
            QJsonObject{{"id", "channel"}, {"type", "G"}});
        QVERIFY(channel);

        const int thread = 719;
        const QDate firstDate(2026, 11, 3);
        const QDate nextDate = firstDate.addDays(1);
        const qint64 rootTime =
            QDateTime(firstDate, QTime(23, 57)).toMSecsSinceEpoch();
        const qint64 firstReplyTime =
            QDateTime(firstDate, QTime(23, 59)).toMSecsSinceEpoch();
        const qint64 secondReplyTime =
            QDateTime(nextDate, QTime(0, 1)).toMSecsSinceEpoch();

        auto root = post(thread);
        root.insert("create_at", double(rootTime));
        root.insert("update_at", double(rootTime));
        root.insert("reply_count", 2);
        root.insert("last_reply_at", double(secondReplyTime));
        channel->addPost(root);

        auto first = post(thread, 1);
        first.insert("create_at", double(firstReplyTime));
        first.insert("update_at", double(firstReplyTime));
        channel->addPost(first);

        auto second = post(thread, 2);
        second.insert("create_at", double(secondReplyTime));
        second.insert("update_at", double(secondReplyTime));
        channel->addPost(second);

        ChatArea area(&account, *channel, rootId(thread), nullptr);
        area.resize(850, 650);
        area.show();
        auto* list = area.findChild<ChatLogWidget*>(
            QStringLiteral("listWidget"));
        QVERIFY(list);
        QTRY_COMPARE(list->itemCount(), 3);
        QTRY_VERIFY(list->findPost(rootId(thread)));
        QTRY_VERIFY(list->findPost(replyId(thread, 1)));
        QTRY_VERIFY(list->findPost(replyId(thread, 2)));

        const auto dateCaption = [](PostWidget* widget) {
            auto* label = widget->findChild<QLabel*>(
                QStringLiteral("postDayBoundaryLabel"));
            return label && !label->isHidden() ? label->text() : QString();
        };
        QCOMPARE(dateCaption(list->findPost(rootId(thread))),
                 QLocale::system().toString(firstDate, QLocale::ShortFormat));
        QVERIFY(dateCaption(list->findPost(replyId(thread, 1))).isEmpty());
        QCOMPARE(dateCaption(list->findPost(replyId(thread, 2))),
                 QLocale::system().toString(nextDate, QLocale::ShortFormat));

        // A date divider must not change the thread's relative timestamp mode.
        auto* replyTime = list->findPost(replyId(thread, 2))
            ->findChild<QLabel*>(QStringLiteral("time"));
        QVERIFY(replyTime);
        QCOMPARE(replyTime->text(),
                 PostTimestampPresentation::threadRelativeTime(secondReplyTime));
        QCOMPARE(list->source()->indexOfPost(replyId(thread, 2)), 2);

        auto* refreshTimer = list->findPost(replyId(thread, 2))
            ->findChild<QTimer*>(QStringLiteral("threadTimestampRefreshTimer"));
        QVERIFY(refreshTimer);
        QVERIFY(refreshTimer->isActive());

        // An existing thread (and every currently materialized post in it)
        // switches immediately, without rematerializing or changing indices.
        PostWidget* existingReply = list->findPost(replyId(thread, 2));
        formatOption->setValue(false);
        QCOMPARE(list->findPost(replyId(thread, 2)), existingReply);
        QCOMPARE(replyTime->text(),
                 PostTimestampPresentation::absoluteTime(secondReplyTime));
        QCOMPARE(replyTime->toolTip(),
                 PostTimestampPresentation::fullTimestamp(secondReplyTime));
        QVERIFY(!refreshTimer->isActive());
        QCOMPARE(list->source()->indexOfPost(replyId(thread, 2)), 2);

        // The full-date override and the relative refresh timer remain
        // independent of the user's thread-format preference.
        existingReply->setShowFullTimestamp(true);
        QCOMPARE(replyTime->text(),
                 PostTimestampPresentation::fullTimestamp(secondReplyTime));
        formatOption->setValue(true);
        QCOMPARE(replyTime->text(),
                 PostTimestampPresentation::fullTimestamp(secondReplyTime));
        QVERIFY(!refreshTimer->isActive());
        existingReply->setShowFullTimestamp(false);
        QCOMPARE(replyTime->text(),
                 PostTimestampPresentation::threadRelativeTime(secondReplyTime));
        QVERIFY(refreshTimer->isActive());
        formatOption->setValue(originalFormat);
    }

    void threadTimestampAppearanceSettingPersists()
    {
        auto* formatOption = MLOptions::instance()->optionObject<bool>(
            THREAD_RELATIVE_TIMESTAMPS, THREAD_RELATIVE_TIMESTAMPS_DEFAULT);
        const bool originalFormat = formatOption->value().toBool();
        formatOption->setValue(true);

        SettingsWindow settings;
        settings.resize(768, 618);
        settings.show();
        auto* sections = settings.findChild<QListWidget*>(QStringLiteral("settingsSections"));
        auto* pages = settings.findChild<QStackedWidget*>(QStringLiteral("settingsPages"));
        QVERIFY(sections && pages);
        QTRY_COMPARE(sections->height(), pages->height());
        QCOMPARE(sections->viewport()->backgroundRole(), QPalette::AlternateBase);
        // Open the actual Appearance page at the default dialog size.
        auto* appearance = settings.findChild<QComboBox*>(QStringLiteral("threadTimestampFormat"));
        QVERIFY(appearance);
        QScrollArea* appearanceScroll = nullptr;
        for (int index = 0; index < pages->count(); ++index) {
            auto* scroll = qobject_cast<QScrollArea*>(pages->widget(index));
            if (scroll && scroll->isAncestorOf(appearance)) {
                sections->setCurrentRow(index);
                appearanceScroll = scroll;
                break;
            }
        }
        QVERIFY(appearanceScroll);
        QTRY_COMPARE(appearanceScroll->horizontalScrollBar()->maximum(), 0);
        auto* groupHelp = appearanceScroll->findChild<QLabel*>("aliases/enabledGroupHelp");
        auto* aliasToggle = appearanceScroll->findChild<QCheckBox*>(Aliases::enabled);
        auto* clearAliases = appearanceScroll->findChild<QPushButton*>("aliases/enabled/action");
        QVERIFY(groupHelp && aliasToggle && clearAliases);
        QVERIFY(groupHelp->isVisible() && clearAliases->isVisible());
        auto* group = groupHelp->parentWidget();
        QVERIFY(group->rect().contains(groupHelp->geometry()));
        QVERIFY(groupHelp->geometry().bottom() < aliasToggle->mapTo(group, QPoint()).y());
        settings.resize(1000, 780);
        QTRY_COMPARE(sections->height(), pages->height());
        auto* selector = settings.findChild<QComboBox*>(
            QStringLiteral("threadTimestampFormat"));
        QVERIFY(selector);
        QCOMPARE(selector->count(), 2);
        QCOMPARE(selector->currentData().toBool(), true);
        selector->setCurrentIndex(selector->findData(false));
        // Editing the dropdown alone must not change the persisted option.
        QCOMPARE(formatOption->value().toBool(), true);
        settings.applyNewSettings();
        QCOMPARE(formatOption->value().toBool(), false);

        SettingsWindow reopened;
        auto* reopenedSelector = reopened.findChild<QComboBox*>(
            QStringLiteral("threadTimestampFormat"));
        QVERIFY(reopenedSelector);
        QCOMPARE(reopenedSelector->currentData().toBool(), false);

        reopenedSelector->setCurrentIndex(reopenedSelector->findData(true));
        reopened.applyNewSettings();
        QCOMPARE(formatOption->value().toBool(), true);
        formatOption->setValue(originalFormat);
    }

    void coldThreadSummaryPreservesNavigationIntent_data()
    {
        QTest::addColumn<bool>("explicitRoot");
        QTest::newRow("newest") << false;
        QTest::newRow("explicit-root") << true;
    }

    void coldThreadSummaryPreservesNavigationIntent()
    {
        QFETCH(bool, explicitRoot);
        Server server;
        server.delayMs = 20;
        server.replyCount = 731;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        SingleAccountTestSession fixture(QStringLiteral("fixture-account"));
        auto& [accountManager, account, backendSession, backend] = fixture;
        backend.networkSession().setHost(serverBaseUrl(server));
        AccountTestSession::seedLoginUser(backend, QJsonObject {{"id", "user"}, {"username", "tester"}});
        auto* channel = backend.getStorage().addGroupChannel(
            QJsonObject {{"id", "channel"}, {"type", "G"}});
        const int thread = explicitRoot ? 93 : 92;
        ChatArea area(&account, *channel, rootId(thread), nullptr);
        area.resize(1000, 700);
        area.show();
        auto* list = area.findChild<ChatLogWidget*>(QStringLiteral("listWidget"));
        if (explicitRoot) {
            area.preparePostNavigation();
            QVERIFY(area.lockNavigationToPost(rootId(thread), 0));
        } else {
            area.goToNewest(); // Same intent as opening a fresh docked thread.
        }
        QTRY_COMPARE(list->itemCount(), 732);
        if (explicitRoot) {
            QTRY_VERIFY(list->findPost(rootId(thread)));
            QCOMPARE(list->visibleRange().first, 0);
        } else {
            QTRY_VERIFY(list->findPost(replyId(thread, 731)));
            QVERIFY(list->isAtEnd());
        }
        QCOMPARE(server.postLookups.size(), 1);
        QVERIFY(server.returnedReplies < 100);
    }

    void reactionOnPenultimateThreadPostPreservesBottom()
    {
        Server server;
        server.delayMs = 20;
        const int replyCount = 40;
        server.replyCount = replyCount;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        SingleAccountTestSession fixture(QStringLiteral("reaction-bottom"));
        auto& [accountManager, account, backendSession, backend] = fixture;
        backend.networkSession().setHost(serverBaseUrl(server));
        AccountTestSession::seedLoginUser(backend, QJsonObject {{"id", "user"}, {"username", "tester"}});
        backend.getStorage().addUser(QJsonObject {{"id", "reactor"}, {"username", "reactor"}}, false);
        auto* channel = backend.getStorage().addGroupChannel(
            QJsonObject {{"id", "channel"}, {"type", "G"}});
        QVERIFY(channel);
        const int thread = 92;
        // Keep the thread fully cached: unrelated sparse-row measurement may
        // change the total height while the reaction is being delivered.
        auto root = post(thread);
        root.insert("reply_count", replyCount);
        root.insert("last_reply_at", post(thread, replyCount).value("create_at"));
        QVERIFY(channel->addPost(root));
        for (int i = 1; i <= replyCount; ++i) {
            QVERIFY(channel->addPost(post(thread, i)));
        }
        ChatArea area(&account, *channel, rootId(thread), nullptr);
        area.resize(1000, 700);
        area.show();
        auto* list = area.findChild<ChatLogWidget*>(QStringLiteral("listWidget"));
        QVERIFY(list);
        area.goToNewest();
        QTRY_COMPARE(list->itemCount(), replyCount + 1);
        const QString penultimateId = replyId(thread, replyCount - 1);
        const QString tailId = replyId(thread, replyCount);
        QTRY_VERIFY(list->findPost(penultimateId));
        QTRY_VERIFY(list->findPost(tailId));
        const auto tailBottom = [list, tailId] {
            const auto* tail = list->findPost(tailId);
            return tail ? tail->y() + tail->height() : -1;
        };
        QTRY_VERIFY(list->isAtEnd());
        QVERIFY(list->verticalScrollBar()->maximum() > 0);
        QTRY_COMPARE(tailBottom(), list->viewport()->height());
        const int oldHeight = list->findPost(penultimateId)->height();
        channel->addPostReaction(penultimateId, QStringLiteral("reactor"),
                                 QStringLiteral("thumbsup"));
        QTRY_VERIFY(list->findPost(penultimateId)
                    && list->findPost(penultimateId)->height() > oldHeight);
        QTRY_COMPARE(tailBottom(), list->viewport()->height());
        QVERIFY(list->isAtEnd());
    }

    void closingSourceDuringRootRetrievalIsSafe()
    {
        Server server;
        server.delayMs = 50;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        SingleAccountTestSession fixture(QStringLiteral("closingSourceDuringRootRetrievalIsSafe"));
        auto& [manager, account, session, backend] = fixture;
        backend.networkSession().setHost(serverBaseUrl(server));
        AccountTestSession::seedLoginUser(backend, QJsonObject {{"id", "user"}, {"username", "tester"}});
        auto* channel = backend.getStorage().addGroupChannel(
            QJsonObject {{"id", "channel"}, {"type", "G"}});
        auto source = std::make_unique<ThreadPostSource>(account.posts(), *channel, rootId(91));
        source->requestRange(0, 0, AbstractPostSource::RequestReason::EnsureVisible, 0);
        QTRY_COMPARE(server.postLookups.size(), 1);
        source.reset();
        QTRY_VERIFY(channel->postIdToPost.contains(rootId(91)));
        QCOMPARE(server.threadLookups.size(), 0);
    }
    // Run the two-window fixture after the independent single-window cases,
    // so its process-global presentation state cannot affect scroll tests.
    void accountNotificationsObserveOnlyRegisteredSessions()
    {
        ApplicationRuntime runtime;
        auto& plugins = runtime.plugins();
        auto& accountA = AccountTestSession::createAccount(runtime.accounts(), QStringLiteral("a"));
        auto& accountB = AccountTestSession::createAccount(runtime.accounts(), QStringLiteral("b"));
        auto firstSession = AccountTestSession::create(accountA);
        auto secondSession = AccountTestSession::create(accountB);
        Backend& first = *firstSession;
        Backend& second = *secondSession;
        for (auto* owner : {&first, &second}) {
            AccountTestSession::seedLoginUser(*owner, QJsonObject {{"id", "user"}, {"username", "tester"}});
            owner->getStorage().addUser(
                QJsonObject {{"id", "sender"}, {"username", "sender"}}, false);
            QVERIFY(owner->getStorage().addGroupChannel(
                QJsonObject {{"id", "channel"}, {"type", "G"}, {"display_name", "Test"}}));
        }
        QVector<Backend*> queried;
        QVector<NotificationTarget> delivered;
        QString focusedThread;
        AccountNotifications notifications(plugins,
            [&queried, &first, &focusedThread](Backend& owner, const QString& channelId, const QString& root) {
                if (channelId == "channel" && root.isEmpty())
                    queried.append(&owner);
                return &owner == &first
                    || (!root.isEmpty() && root == focusedThread);
            });
        connect(&notifications, &AccountNotifications::notificationRequested, &notifications,
                [&delivered](const QString&, const QString&, const NotificationTarget& target, bool attention) {
            QVERIFY(attention);
            delivered.append(target);
        });
        notifications.setPersonalMentionDetector(containsPersonalMention);
        notifications.watch(accountA);
        notifications.watch(accountA); // Repeated registration is idempotent.
        notifications.watch(accountB);
        QVector<SoundEvent> localSounds;
        connect(&notifications, &AccountNotifications::localSoundRequested, &notifications,
            [&localSounds](SoundEvent event) { localSounds.append(event); });
        // Only outbox confirmations on currently observed sessions can emit
        // a send sound; unconfirmed messages and own-post echoes cannot.
        emit accountA.outbox().postConfirmed(QStringLiteral("pending-a"), QStringLiteral("post-a"));
        QCOMPARE(localSounds.size(), 1);
        QCOMPARE(localSounds.last(), SoundEvent::Sent);
        emit accountB.outbox().postConfirmed(QStringLiteral("pending-b"), QString());
        QCOMPARE(localSounds.size(), 1);
        const auto send = [](Backend& owner) {
            const double now = static_cast<double>(QDateTime::currentMSecsSinceEpoch());
            BackendPost post(QJsonObject {{"id", "same-post"}, {"channel_id", "channel"},
                {"user_id", "sender"}, {"message", "Hello"}, {"create_at", now},
                {"update_at", now}}, owner.getStorage());
            emit owner.onNewPost(*owner.getStorage().getChannelById("channel"), post);
        };
        send(first);
        send(second);
        QCOMPARE(queried.size(), 2);
        QCOMPARE(queried.at(0), &first);
        QCOMPARE(queried.at(1), &second);
        QCOMPARE(delivered.size(), 1);
        QCOMPARE(delivered.front().accountSession.data(), static_cast<QObject*>(&second));
        notifications.unwatch(&first);
        emit accountA.outbox().postConfirmed(QStringLiteral("pending-a2"), QStringLiteral("post-a2"));
        QCOMPARE(localSounds.size(), 1);
        emit accountB.outbox().postConfirmed(QStringLiteral("pending-b2"), QStringLiteral("post-b2"));
        QCOMPARE(localSounds.size(), 2);
        send(first);
        send(second);
        QCOMPARE(queried.size(), 3);
        QCOMPARE(queried.last(), &second);
        QCOMPARE(delivered.size(), 2);
        QCOMPARE(delivered.last().accountSession.data(), static_cast<QObject*>(&second));
        QCOMPARE(delivered.last().soundEvent, SoundEvent::Message);
        const auto postEvent = [&second](const QString& text, bool mentioned,
                                        const QString& type = {}, qint64 ageMs = 0,
                                        const QString& root = {}) {
            const double at = double(QDateTime::currentMSecsSinceEpoch() - ageMs);
            BackendPost post(QJsonObject{{"id", "sound-fixture-post"}, {"channel_id", "channel"},
                {"user_id", "sender"}, {"message", text}, {"type", type}, {"root_id", root},
                {"create_at", at}, {"update_at", at},
                {"_mmqt_current_user_mentioned", mentioned}}, second.getStorage());
            emit second.onNewPost(*second.getStorage().getChannelById("channel"), post);
        };
        postEvent(QStringLiteral("@tester"), false);
        QCOMPARE(delivered.last().soundEvent, SoundEvent::Message);
        postEvent(QStringLiteral("@tester"), true);
        QCOMPARE(delivered.last().soundEvent, SoundEvent::PersonalMention);
        postEvent(QStringLiteral("@group"), true);
        QCOMPARE(delivered.last().soundEvent, SoundEvent::Mention);
        postEvent(QStringLiteral("@tester"), true, QStringLiteral("custom_ktalk_meeting"));
        QCOMPARE(delivered.last().soundEvent, SoundEvent::KTalk);
        second.getStorage().loginUser->status = QStringLiteral("dnd");
        emit accountB.outbox().postConfirmed(QStringLiteral("pending-b3"), QStringLiteral("post-b3"));
        QCOMPARE(localSounds.size(), 2);
        postEvent(QStringLiteral("Quiet"), false);
        QVERIFY(!delivered.last().soundAllowed);
        const auto before = delivered.size();
        postEvent(QStringLiteral("@tester"), true, {}, 10 * 60 * 1000);
        QCOMPARE(delivered.size(), before);

        // Desktop delivery must distinguish the active reading surface from
        // another thread tab, even when both belong to the same account/channel.
        auto* options = MLOptions::instance();
        const int oldFollowed = options->value<int>(NOTIFY_DELIVERY_FOLLOWED, 1);
        const int oldThreadTabs = options->value<int>(NOTIFY_DELIVERY_THREAD_TABS, 2);
        const auto restore = qScopeGuard([&] {
            options->setValue(NOTIFY_DELIVERY_FOLLOWED, oldFollowed);
            options->setValue(NOTIFY_DELIVERY_THREAD_TABS, oldThreadTabs);
        });
        options->setValue(NOTIFY_DELIVERY_FOLLOWED, 1);
        options->setValue(NOTIFY_DELIVERY_THREAD_TABS, 2);
        second.getStorage().loginUser->status = QStringLiteral("online");
        const QString thread = QStringLiteral("thread-fixture");
        accountB.following().markPostUnread(QStringLiteral("channel"), thread,
                                            QStringLiteral("unread-fixture"), 1000);
        bool openThreadTab = true;
        notifications.enableDesktopMessageDelivery(
            [&](const Account& owner, const QString& channelId, const QString& rootId) {
                return openThreadTab && &owner == &accountB && channelId == "channel" && rootId == thread;
            });
        focusedThread = QStringLiteral("other-thread");
        postEvent(QStringLiteral("Reply"), false, {}, 0, thread);
        QCOMPARE(delivered.size(), before + 1);
        QCOMPARE(delivered.last().rootId, thread);
        QVERIFY(delivered.last().soundAllowed);

        focusedThread = thread;
        postEvent(QStringLiteral("Visible reply"), false, {}, 0, thread);
        QCOMPARE(delivered.size(), before + 1);

        focusedThread.clear();
        openThreadTab = false;
        postEvent(QStringLiteral("Followed only"), false, {}, 0, thread);
        QCOMPARE(delivered.size(), before + 2);
        QVERIFY(!delivered.last().soundAllowed);

        openThreadTab = true;
        auto& rules = accountB.conversations();
        const auto id = QStringLiteral("channel");
        const auto previous = rules.notificationRule(id, false);
        const auto resetRule = qScopeGuard([&] { rules.setNotificationRule(id, false, previous); });
        rules.setNotificationRule(id, false, {0, ConversationsManager::NotificationRule::Mode::Silent});
        postEvent(QStringLiteral("Silent reply"), false, {}, 0, thread);
        QCOMPARE(delivered.size(), before + 3);
        QVERIFY(!delivered.last().soundAllowed);
        rules.setNotificationRule(id, false, {QDateTime::currentMSecsSinceEpoch() + 600000});
        postEvent(QStringLiteral("Paused reply"), false, {}, 0, thread);
        QCOMPARE(delivered.size(), before + 3);
        QVERIFY(!accountA.conversations().effectiveNotifications(id).paused());
        rules.setNotificationRule(id, false, {1});
        postEvent(QStringLiteral("Resumed reply"), false, {}, 0, thread);
        QCOMPARE(delivered.size(), before + 4);
        QVERIFY(delivered.last().soundAllowed);

        using Mode = ConversationsManager::NotificationRule::Mode;
        const int oldDirect = options->value<int>(NOTIFY_DELIVERY_DIRECT, 2);
        const auto restoreDirect = qScopeGuard([&] { options->setValue(NOTIFY_DELIVERY_DIRECT, oldDirect); });
        options->setValue(NOTIFY_DELIVERY_DIRECT, 0);
        postEvent(QStringLiteral("Default"), false);
        QCOMPARE(delivered.size(), before + 4);
        rules.setNotificationRule(id, false, {0, Mode::AlwaysSound});
        postEvent(QStringLiteral("Forced"), false);
        QCOMPARE(delivered.size(), before + 5);
        QVERIFY(delivered.last().soundAllowed);
        postEvent(QStringLiteral("Unrelated"), false, {}, 0, QStringLiteral("other-thread"));
        QCOMPARE(delivered.size(), before + 5);
        rules.setNotificationRule(id, false, {0, Mode::AlwaysPopup});
        postEvent(QStringLiteral("Popup"), false);
        QCOMPARE(delivered.size(), before + 6);
        QVERIFY(!delivered.last().soundAllowed);
        options->setValue(NOTIFY_DELIVERY_DIRECT, 2);
        rules.setNotificationRule(id, false, {0, Mode::Off});
        postEvent(QStringLiteral("Blocked"), true);
        QCOMPARE(delivered.size(), before + 6);
    }

    void trayMonitorCountsAccountsOutsideCurrentQueue()
    {
        AccountManager manager;
        auto& accountA = AccountTestSession::createAccount(manager, QStringLiteral("a"));
        auto& accountB = AccountTestSession::createAccount(manager, QStringLiteral("b"));
        auto firstSession = AccountTestSession::create(accountA);
        auto secondSession = AccountTestSession::create(accountB);
        Backend& first = *firstSession;
        Backend& second = *secondSession;
        for (Backend* owner : {&first, &second}) {
            AccountTestSession::seedLoginUser(*owner, QJsonObject {{"id", "user"}, {"username", "tester"}});
            QVERIFY(owner->getStorage().addGroupChannel(
                QJsonObject {{"id", "channel"}, {"type", "G"}, {"display_name", "Test"}}));
        }
        QSystemTrayIcon tray;
        AccountTrayBadgeMonitor monitor(tray);
        monitor.watch(accountA);
        monitor.watch(accountB);
        accountA.following().markPostUnread("channel", "same-thread", "first-post", 1000);
        accountB.following().markPostUnread("channel", "same-thread", "second-post", 2000);
        QCOMPARE(monitor.aggregate().attentionCount, 2u);

        ChannelQuickList visible;
        visible.setUnreadFilters({false, false, false});
        visible.setAccounts({{"a", &accountA}});
        QCOMPARE(visible.topLevelItemCount(), 1);
        QCOMPARE(monitor.aggregate().attentionCount, 2u);
        accountB.following().markPostUnread("channel", "other-thread", "other-post", 3000);
        QCOMPARE(monitor.aggregate().attentionCount, 3u);
        QCOMPARE(visible.topLevelItemCount(), 1);
        monitor.unwatch(&second);
        QCOMPARE(monitor.aggregate().attentionCount, 1u);
        accountB.following().markPostUnread("channel", "hidden-thread", "hidden-post", 4000);
        QCOMPARE(monitor.aggregate().attentionCount, 1u);
    }

    void consumedRootMentionKeepsOnlyReadSelection()
    {
        Server server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        SingleAccountTestSession fixture(QStringLiteral("root-mention-retention"));
        auto& account = fixture.account;
        auto& backend = fixture.backend;
        backend.networkSession().setHost(serverBaseUrl(server));
        auto& storage = backend.getStorage();
        QVERIFY(AccountTestSession::seedLoginUser(backend, {{"id", "user"}, {"username", "tester"}}));
        QVERIFY(storage.addUser({{"id", "peer"}, {"username", "peer"}}));
        auto* team = storage.addTeam({{"id", "team"}, {"name", "team"}});
        QVERIFY(team);
        auto* channel = storage.addTeamChannel(*team, {
            {"id", "channel"}, {"team_id", team->id}, {"type", "O"},
            {"name", "general"}, {"display_name", "General"}});
        QVERIFY(channel);
        auto& following = account.following();
        following.setPersonalMentionDetector(containsPersonalMention);
        ChannelQuickList activity;
        activity.setAccounts({{account.id(), &account}});
        qRegisterMetaType<uint32_t>("uint32_t");
        QSignalSpy counts(&activity, &ChannelQuickList::attentionCountChanged);
        const auto addMention = [&](int number) {
            QJsonObject data = post(number);
            data.insert("user_id", "peer");
            data.insert("message", number == 101 ? "@tester test mention" : "@channel test mention");
            data.insert("_mmqt_current_user_mentioned", true);
            auto* body = channel->addPost(data);
            if (body)
                emit backend.onNewPost(*channel, *body);
            return body;
        };
        auto* first = addMention(101);
        auto* second = addMention(102);
        QVERIFY(first && second);
        const auto* entry = following.findEntry(channel->id, first->id);
        QVERIFY(entry && entry->synthetic && entry->requiresAttention());
        QVERIFY(following.hasPersonalMention(*entry));
        auto readMention = *entry;
        readMention.unreadMentions = 0;
        readMention.unread = false;
        readMention.unreadReplies = 0;
        QVERIFY(!following.hasPersonalMention(readMention));
        const auto* broadcast = following.findEntry(channel->id, second->id);
        QVERIFY(broadcast && !following.hasPersonalMention(*broadcast));
        QCOMPARE(counts.last().at(0).toUInt(), 2u);
        const auto rowFor = [&](const QString& id) -> SidebarTreeNode* {
            for (int i = 0; i < activity.topLevelItemCount(); ++i) {
                auto* row = activity.topLevelItem(i);
                if (row->data(SidebarItem::ThreadIdRole).toString() == id)
                    return row;
            }
            return nullptr;
        };
        auto* selected = rowFor(first->id);
        QVERIFY(selected && rowFor(second->id));
        activity.setCurrentItem(selected);
        QVERIFY(activity.activateItem(selected));
        QVERIFY(selected->data(SidebarItem::MentionedRole).toBool());
        // The viewport's post-scoped acknowledgement removes just this
        // synthetic entry; the selected row must remain, but not in bold.
        following.acknowledgeVisibleSyntheticMention(channel->id, first->id);
        QVERIFY(!following.findEntry(channel->id, first->id));
        QVERIFY(following.findEntry(channel->id, second->id)->requiresAttention());
        QCOMPARE(counts.last().at(0).toUInt(), 1u);
        QTRY_VERIFY(rowFor(first->id) && !rowFor(first->id)->data(SidebarItem::MentionedRole).toBool());
        QCOMPARE(rowFor(first->id), selected);
        QVERIFY(!selected->data(SidebarItem::UnreadRole).toBool());
        QCOMPARE(activity.currentItem(), selected);
        QVERIFY(rowFor(second->id)->data(SidebarItem::MentionedRole).toBool());
        activity.releaseSelectionRetention();
        QTRY_VERIFY(!rowFor(first->id));
        QVERIFY(rowFor(second->id));
    }

    void activityOrderingPreservesMutedFilter()
    {
        Server server;
        server.crtMentionFixture = true;
        server.channelRootCount = 23;
        server.unreadRootTarget = channelPostId(6);
        QVERIFY(server.listen(QHostAddress::LocalHost));
        server.urgentMention = true;
        SingleAccountTestSession fixture(QStringLiteral("activity-muted"));
        seedUnreadChannel(server, fixture, false);
        if (QTest::currentTestFailed()) return;
        auto& account = fixture.account;
        auto& sidebar = account.conversations();
        auto state = *sidebar.teamState("team");
        state.categories["channels"].muted = true;
        sidebar.applyLocalTeamState("team", state);
        QVERIFY(sidebar.isChannelMuted("channel"));
        account.following().markPostUnread("channel", "thread", "post", 1000);
        SidebarTreeModel model;
        int changes = 0;
        SidebarQueueSources projection(nullptr, model, [&] { ++changes; }, [](const QString&, const BackendUser&) {});
        projection.setAccounts({{account.id(), &account}});
        auto* option = MLOptions::instance()->optionObject<bool>(
            ActivitySettings[2].enabled, true);
        const auto previous = option->value();
        const auto restore = qScopeGuard([&] { option->setValue(previous); });
        QVERIFY(sidebar.hasUrgentMention("channel"));
        auto* urgent = MLOptions::instance()->optionObject<bool>(ActivitySettings[11].enabled, false);
        const auto savedUrgent = urgent->value();
        const auto restoreUrgent = qScopeGuard([&] { urgent->setValue(savedUrgent); });
        auto* channels = MLOptions::instance()->optionObject<bool>(ActivitySettings[6].enabled, true);
        auto* manual = MLOptions::instance()->optionObject<bool>(ActivitySettings[4].enabled, true);
        const auto saved = channels->value();
        const auto savedManual = manual->value();
        const auto restoreSettings = qScopeGuard([&] {
            channels->setValue(saved);
            manual->setValue(savedManual);
        });
        for (bool priority : {true, false}) {
            manual->setValue(false);
            option->setValue(priority);
            channels->setValue(priority);
            const auto mixed = projection.projectUnread({false, false, true}, {}, nullptr);
            QCOMPARE(mixed.count, 2u);
            QCOMPARE(mixed.rows.size(), 2);
            QVERIFY(mixed.rows.first().entry.isThread());
            QCOMPARE(mixed.rows.first().section, int(!priority));
            QCOMPARE(mixed.rows.last().section, int(!priority));
            const auto filtered = projection.projectUnread({false, true, false}, {}, nullptr);
            QCOMPARE(filtered.count, 1u);
            QCOMPARE(filtered.rows.size(), 1);
            QVERIFY(filtered.rows.first().entry.isThread());
            projection.reconcile(mixed);
            QCOMPARE(model.rowCount(), 2);
            {
                auto* rank = MLOptions::instance()->optionObject<int>(ActivitySettings[6].priority, 2);
                const auto savedRank = rank->value();
                const auto resetRank = qScopeGuard([&] { rank->setValue(savedRank); });
                const int before = changes;
                rank->setValue(99);
                QVERIFY(changes > before);
                const auto reordered = projection.projectUnread({false, false, true}, {}, nullptr);
                QVERIFY(!reordered.rows.first().entry.isThread());
                QCOMPARE(reordered.count, mixed.count);
                projection.reconcile(reordered);
                QCOMPARE(model.rowCount(), 2);
            }
            channels->setValue(false);
            manual->setValue(true);
            const auto marked = projection.projectUnread({false, false, true}, {}, nullptr);
            QVERIFY(marked.rows.first().entry.isThread());
            projection.reconcile(marked);
            QCOMPARE(model.rowCount(), 3);
            QVERIFY(model.index(1, 0).data(SidebarItem::QueueDividerRole).toBool());
            QCOMPARE(model.flags(model.index(1, 0)), Qt::ItemFlags(Qt::NoItemFlags));
            manual->setValue(false);
            option->setValue(false);
            urgent->setValue(true);
            const auto urgentRows = projection.projectUnread({false, false, true}, {}, nullptr);
            QCOMPARE(urgentRows.count, mixed.count);
            QCOMPARE(urgentRows.rows.first().section, 0);
            QVERIFY(!urgentRows.rows.first().entry.isThread());
            QCOMPARE(urgentRows.rows.last().section, 1);
            urgent->setValue(false);
        }
    }

    void activityConversationOrderIgnoresViews()
    {
        AccountManager manager;
        auto& account = AccountTestSession::createAccount(manager, QStringLiteral("activity-order"));
        auto session = AccountTestSession::create(account);
        AccountTestSession::seedLoginUser(*session, QJsonObject {{"id", "user"}, {"username", "tester"}});
        auto& storage = session->getStorage();
        QVERIFY(storage.addGroupChannel(QJsonObject {
            {"id", "older"}, {"type", "G"}, {"display_name", "Older"}, {"last_post_at", 1000}
        }));
        QVERIFY(storage.addGroupChannel(QJsonObject {
            {"id", "newer"}, {"type", "G"}, {"display_name", "Newer"}, {"last_post_at", 2000}
        }));
        auto* older = storage.getChannelById("older");
        QVERIFY(older);
        account.conversations().applyServerChannelViewed(*older, 3000);
        SidebarTreeModel queueModel;
        int projectionChanges = 0;
        SidebarQueueSources projection(nullptr, queueModel, [&] { ++projectionChanges; },
                                       [](const QString&, const BackendUser&) {});
        projection.setAccounts({{account.id(), &account}});
        auto rows = projection.projectUnread({true, true, false}, {}, nullptr).rows;
        QCOMPARE(rows.size(), 2);
        QCOMPARE(rows.at(0).entry.channelId, QStringLiteral("newer"));
        QCOMPARE(rows.at(1).entry.channelId, QStringLiteral("older"));

        // The Channels search is separate from the Activity projection and
        // must not trigger Activity model reconciliation.
        const int changesBeforeSearch = projectionChanges;
        QVERIFY(account.conversations().setConversationSearchTerm(QStringLiteral("newer")));
        QCOMPARE(projectionChanges, changesBeforeSearch);
        QCOMPARE(account.conversations().visibleDirectConversationIds().size(), 1);
        rows = projection.projectUnread({true, true, false}, {}, nullptr).rows;
        QCOMPARE(rows.size(), 2);
        QCOMPARE(rows.at(0).entry.channelId, QStringLiteral("newer"));

        ChannelQuickList list;
        list.setAccounts({{account.id(), &account}});
        QCOMPARE(list.topLevelItemCount(), 2);
        QSignalSpy inserted(list.sidebarModel(), &QAbstractItemModel::rowsInserted);
        QSignalSpy removed(list.sidebarModel(), &QAbstractItemModel::rowsRemoved);
        QSignalSpy moved(list.sidebarModel(), &QAbstractItemModel::rowsMoved);
        list.setFlatTextFilter(QStringLiteral("Newer"));
        QCOMPARE(inserted.size(), 0);
        QCOMPARE(removed.size(), 0);
        QCOMPARE(moved.size(), 0);
        QVERIFY(!list.isNodeHidden(list.topLevelItem(0)));
        QVERIFY(list.isNodeHidden(list.topLevelItem(1)));

        older->last_post_at = 4000;
        rows = projection.projectUnread({true, true, false}, {}, nullptr).rows;
        QCOMPARE(rows.size(), 2);
        QCOMPARE(rows.at(0).entry.channelId, QStringLiteral("older"));
        list.refresh();
        QCOMPARE(list.topLevelItem(0)->data(SidebarItem::ChannelIdRole).toString(),
                 QStringLiteral("older"));
        QVERIFY(list.isNodeHidden(list.topLevelItem(0)));
        QVERIFY(!list.isNodeHidden(list.topLevelItem(1)));
        QCOMPARE(inserted.size(), 0);
        QCOMPARE(removed.size(), 0);
        QCOMPARE(moved.size(), 1);
    }

    void queueProjectionsPreserveAccountQualifiedRows()
    {
        AccountManager manager;
        auto& accountA = AccountTestSession::createAccount(manager, QStringLiteral("a"));
        auto& accountB = AccountTestSession::createAccount(manager, QStringLiteral("b"));
        auto firstSession = AccountTestSession::create(accountA);
        auto secondSession = AccountTestSession::create(accountB);
        Backend& first = *firstSession;
        Backend& second = *secondSession;
        for (Backend* owner : {&first, &second}) {
            AccountTestSession::seedLoginUser(*owner, QJsonObject {{"id", "user"}, {"username", "tester"}});
            QVERIFY(owner->getStorage().addGroupChannel(
                QJsonObject {{"id", "channel"}, {"type", "G"}, {"display_name", "Test"}}));
        }
        auto& firstModel = accountA.following();
        auto& secondModel = accountB.following();
        firstModel.markPostUnread("channel", "same-thread", "first-post", 1000);
        secondModel.markPostUnread("channel", "same-thread", "second-post", 2000);
        SidebarTreeModel queueModel;
        SidebarQueueSources projection(nullptr, queueModel, [] {}, [](const QString&, const BackendUser&) {});
        projection.setAccounts({{"a", &accountA}, {"b", &accountB}});
        auto unreadProjection = projection.projectUnread({true, false, false}, {}, nullptr);
        QCOMPARE(unreadProjection.count, 2u);
        QCOMPARE(unreadProjection.rows.size(), 4);
        unreadProjection.rows[0].entry.message = QStringLiteral("Topic");
        unreadProjection.rows[1].entry.unreadMentions = 1;
        projection.reconcile(unreadProjection);
        QCOMPARE(queueModel.rowCount(), 5); // two unread threads, divider, two read conversations
        const auto thread = queueModel.index(0, 0);
        QCOMPARE(thread.data().toString(), QStringLiteral("Test \u2014 Topic"));
        QCOMPARE(thread.data(SidebarItem::ThreadTitleRole).toString(), QStringLiteral("Test"));
        const auto mention = queueModel.index(1, 0);
        QCOMPARE(mention.data().toString(), QStringLiteral("@ Test"));
        QCOMPARE(mention.data(SidebarItem::ThreadTitleRole).toString(), QStringLiteral("@ Test"));
        QVERIFY(queueModel.index(2, 0).data(SidebarItem::QueueDividerRole).toBool());
        QCOMPARE(queueModel.flags(queueModel.index(2, 0)), Qt::ItemFlags(Qt::NoItemFlags));
        for (int i = 3; i < 5; ++i) {
            const auto row = queueModel.index(i, 0);
            QCOMPARE(row.data(SidebarItem::ChannelIdRole).toString(), QStringLiteral("channel"));
            QVERIFY(row.data(SidebarItem::ThreadIdRole).toString().isEmpty());
            QVERIFY(!row.data(SidebarItem::UnreadRole).toBool());
        }
        QCOMPARE(queueModel.index(0, 0).data(SidebarItem::AccountIdRole).toString(), QStringLiteral("b"));
        QCOMPARE(queueModel.index(0, 0).data(SidebarItem::ThreadIdRole).toString(), QStringLiteral("same-thread"));
        // Missing sections produce just one line between visible neighbours.
        unreadProjection.rows[1].section = 2;
        unreadProjection.rows[2].section = unreadProjection.rows[3].section = 4;
        projection.reconcile(unreadProjection);
        QCOMPARE(queueModel.rowCount(), 6);
        QVERIFY(queueModel.index(1, 0).data(SidebarItem::QueueDividerRole).toBool());
        QVERIFY(queueModel.index(3, 0).data(SidebarItem::QueueDividerRole).toBool());
        for (auto& row : unreadProjection.rows) row.section = 0;
        projection.reconcile(unreadProjection);
        QCOMPARE(queueModel.rowCount(), 4);
        const auto attention = projection.attentionRows();
        QCOMPARE(attention.size(), 2);
        QCOMPARE(attention[0].accountId, QStringLiteral("b"));
        QCOMPARE(attention[1].accountId, QStringLiteral("a"));
        QCOMPARE(attention[0].entry.threadId, QStringLiteral("same-thread"));
        QCOMPARE(attention[1].entry.threadId, QStringLiteral("same-thread"));
        ChannelQuickList list;
        list.setUnreadFilters({true, false, false});
        qRegisterMetaType<uint32_t>("uint32_t");
        QSignalSpy counts(&list, &ChannelQuickList::attentionCountChanged);
        list.setAccounts({{"a", &accountA}, {"b", &accountB}});
        QCOMPARE(list.topLevelItemCount(), 5);
        QVERIFY(!counts.isEmpty());
        QCOMPARE(counts.last().at(0).toUInt(), 2u);
        const auto findRow = [](const SidebarTreeView& queue, const QString& account) {
            for (int i = 0; i < queue.topLevelItemCount(); ++i) {
                auto* row = queue.topLevelItem(i);
                if (row->data(SidebarItem::AccountIdRole).toString() == account)
                    return row;
            }
            return static_cast<SidebarTreeNode*>(nullptr);
        };
        auto* a = findRow(list, "a");
        auto* b = findRow(list, "b");
        QVERIFY(a && b && a != b);
        const QPersistentModelIndex unreadA(list.indexFromItem(a));
        list.setCurrentItem(a);
        auto* ordering = MLOptions::instance()->optionObject<bool>(
            ActivitySettings[2].enabled, true);
        auto* manual = MLOptions::instance()->optionObject<bool>(ActivitySettings[4].enabled, true);
        const auto previous = ordering->value();
        const auto previousManual = manual->value();
        const auto restore = qScopeGuard([&] {
            ordering->setValue(previous);
            manual->setValue(previousManual);
        });
        first.getStorage().getChannelById("channel")->last_post_at = 9000;
        manual->setValue(true);
        ordering->setValue(false);
        QCOMPARE(list.topLevelItemCount(), 5); // Manual unread still matches.
        manual->setValue(false);
        QTRY_COMPARE(list.topLevelItemCount(), 4);
        QCOMPARE(list.topLevelItem(0), b);
        QCOMPARE(list.currentItem(), a);
        QCOMPARE(list.itemFromIndex(unreadA), a);
        const auto ungrouped = projection.projectUnread({true, false, false}, {}, nullptr);
        QCOMPARE(ungrouped.count, unreadProjection.count);
        QCOMPARE(ungrouped.attentionCount, unreadProjection.attentionCount);
        QCOMPARE(ungrouped.rows.size(), unreadProjection.rows.size());
        ordering->setValue(true);
        QTRY_COMPARE(list.topLevelItemCount(), 5);
        QCOMPARE(list.topLevelItem(0), b);
        QCOMPARE(list.currentItem(), a);
        firstModel.markPostUnread("channel", "same-thread", "new-post", 3000);
        QCOMPARE(findRow(list, "a"), a);
        QCOMPARE(findRow(list, "b"), b);
        QCOMPARE(list.currentItem(), a);
        QCOMPARE(list.itemFromIndex(unreadA), a);

        // Suspending one account must preserve its queue rows, selection and
        // account-qualified model subscriptions even after session destruction.
        firstSession.reset();
        QVERIFY(!accountA.backend());
        QCOMPARE(findRow(list, "a"), a);
        QCOMPARE(list.currentItem(), a);
        firstModel.markPostUnread("channel", "same-thread", "offline-post", 3500);
        QCOMPARE(findRow(list, "a"), a);
        firstSession = AccountTestSession::create(accountA);
        QCOMPARE(findRow(list, "a"), a);
        list.setAccounts({{"a", &accountA}});
        QCOMPARE(counts.last().at(0).toUInt(), 1u);
        QCOMPARE(list.topLevelItemCount(), 3);
        QCOMPARE(findRow(list, "a"), a);
        const int notifications = counts.size();
        secondModel.markPostUnread("channel", "same-thread", "other-post", 4000);
        QCOMPARE(list.topLevelItemCount(), 3);
        QCOMPARE(counts.size(), notifications);
    }

    void permanentWindowOpensVisibleChatsFromSidebar_data()
    {
        QTest::addColumn<bool>("collapsedState");
        QTest::newRow("clean-start") << false;
        QTest::newRow("collapsed-saved-split") << true;
    }

    void permanentWindowOpensVisibleChatsFromSidebar()
    {
        QFETCH(bool, collapsedState);
        const QString key = QStringLiteral("sidebar_splitter_state");
        auto* options = MLOptions::instance();
        struct RestoreState {
            MLOptions* options;
            QString key;
            QByteArray state;
            ~RestoreState() { options->setValue(key, state); }
        } restore {options, key, options->value<QByteArray>(key)};
        QByteArray saved;
        if (collapsedState) {
            QSplitter previous(Qt::Horizontal);
            previous.addWidget(new QWidget);
            previous.addWidget(new QWidget);
            previous.resize(1100, 700);
            previous.setSizes({1100, 0});
            saved = previous.saveState();
        }
        options->setValue(key, saved);

        Server server;
        server.startupChannels = true;
        server.secondChannel = true;
        server.publicDirectoryFixture = true;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        SingleAccountTestSession fixture("a");
        auto& [accountManager, account, backendSession, backend] = fixture;
        backend.networkSession().setHost(serverBaseUrl(server));
        QSystemTrayIcon tray;
        ViewNavigationSession view("single");
        view.setAllowedAccounts({"a"});
        MainWindow window(nullptr, tray);
        window.resize(1100, 700);
        window.setVisibleAccounts({"a"}, {}, "recent");
        window.bindViewNavigation(&view);
        window.show();
        auto* tree = window.findChild<ChannelTree*>("channelList");
        auto* host = window.findChild<QWidget*>("navigationContentHost");
        auto* surface = window.findChild<QStackedWidget*>("navigationSurfaceStack");
        QVERIFY(tree && host && surface);
        QTRY_VERIFY(host->isVisible() && host->width() > 200);
        QTRY_VERIFY(surface->isVisible() && surface->width() > 200);

        AccountTestSession::seedLoginUser(backend, QJsonObject {{"id", "user"}, {"username", "tester"}});
        backend.startAccountData();
        QVERIFY(AccountTestSession::present(window, account));
        window.selectPresentationBackend(&backend);
        QTRY_VERIFY(backend.accountCatalogReady());
        QTRY_VERIFY(account.conversations().teamState("team"));
        auto findRow = [tree](const QString& channelId) -> SidebarTreeNode* {
            for (auto* row : tree->allItems()) {
                if (row->data(SidebarItem::KindRole).toInt() == SidebarItem::Channel
                    && row->data(SidebarItem::IdRole).toString() == channelId)
                    return row;
            }
            return nullptr;
        };
        for (const QString& id : {QStringLiteral("channel"), QStringLiteral("channel_other")}) {
            QTRY_VERIFY(findRow(id));
            tree->expandAll();
            auto* row = findRow(id);
            tree->scrollToItem(row);
            QTRY_VERIFY(tree->viewport()->rect().intersects(tree->visualItemRect(row)));
            QTest::mouseClick(tree->viewport(), Qt::LeftButton, Qt::NoModifier,
                              tree->visualItemRect(row).center());
            QTRY_VERIFY(tree->getCurrentPage()
                && tree->getCurrentPage()->getChannel().id == id);
            QTRY_VERIFY(tree->getCurrentPage()->isVisible()
                && tree->getCurrentPage()->width() > 200
                && tree->getCurrentPage()->height() > 200);
            QCOMPARE(tree->getCurrentPage()->session(), &backend);
        }

        // The actual dialog must deliver the join result to the visible
        // central surface, not merely populate Storage or the sidebar.
        auto* tabs = window.findChild<QTabBar*>("navigationTabs");
        auto* mainStack = window.findChild<QStackedWidget*>("chatAreaStackedWidget");
        QVERIFY(tabs && mainStack);
        QTRY_COMPARE(tabs->count(), 1);
        auto* team = backend.getStorage().getTeamById("team");
        QVERIFY(team);
        QPointer<TeamChannelsListDialog> directory(
            TeamChannelsListDialog::showForTeam(account, *team, &window));
        QVERIFY(directory);
        auto* list = directory->findChild<LongListWidget*>();
        QVERIFY(list);
        QTRY_VERIFY(list->itemWidget(0));
        QVERIFY(!backend.getStorage().getChannelById("public-0"));
        QTest::mouseDClick(list->itemWidget(0), Qt::LeftButton);
        QTRY_COMPARE(server.publicJoinRequests, 1);
        QTRY_VERIFY(tree->getCurrentPage()
                    && tree->getCurrentPage()->getChannel().id == "public-0");
        QTRY_VERIFY(tree->getCurrentPage()->isVisible());
        QCOMPARE(surface->currentWidget(), static_cast<QWidget*>(mainStack));
        QCOMPARE(mainStack->currentWidget(), static_cast<QWidget*>(tree->getCurrentPage()));
        QTRY_COMPARE(tabs->count(), 1);
        QTRY_VERIFY(!directory || !directory->isVisible());

        auto* publicPage = tree->getCurrentPage();
        auto* pin = publicPage->findChild<QAction*>("tabPinAction");
        QVERIFY(pin);
        pin->trigger();
        QCOMPARE(pin->text(), QStringLiteral("Unpin tab"));

        // An old DM has a valid canonical identity without a sidebar row.
        // With the only channel tab pinned it must get a new tab.
        auto& storage = backend.getStorage();
        QVERIFY(storage.addUser({{"id", "peer"}, {"username", "peer"}}));
        auto* dm = storage.addDirectChannel({
            {"id", "old-dm"}, {"name", "peer__user"}, {"type", "D"}});
        QVERIFY(dm);
        QVERIFY(!findRow(dm->id));
        QPointer<UserSearchDialog> picker(UserSearchDialog::showConversationPicker(account, &window));
        QVERIFY(picker);
        auto* pickerList = picker->findChild<QListWidget*>("listWidget");
        auto* open = picker->findChild<QPushButton*>("openConversationButton");
        QVERIFY(pickerList && open);
        int dmRow = -1;
        for (int row = 0; row < pickerList->count(); ++row)
            if (auto* item = pickerList->item(row); item
                && item->data(Qt::UserRole + 1).toString() == dm->id) {
                dmRow = row;
                break;
            }
        QVERIFY(dmRow >= 0);
        pickerList->setCurrentRow(dmRow);
        QVERIFY(open->isVisible() && open->isEnabled());
        QTest::mouseClick(open, Qt::LeftButton);
        QTRY_VERIFY(tree->getCurrentPage()
                    && &tree->getCurrentPage()->getChannel() == dm);
        QTRY_VERIFY(tree->getCurrentPage()->isVisible());
        QTRY_COMPARE(tabs->count(), 2);
        QVERIFY(!findRow(dm->id));
        QCOMPARE(tabs->currentIndex(), 1);
        QCOMPARE(pin->text(), QStringLiteral("Unpin tab"));
        QTRY_VERIFY(!picker || !picker->isVisible());

        // A further semantic open reuses the unpinned tab, preserving the
        // pinned destination. Neither needs a sidebar selection change.
        account.navigation().openChannel("channel_other");
        QTRY_VERIFY(tree->getCurrentPage()
                    && tree->getCurrentPage()->getChannel().id == "channel_other");
        QCOMPARE(tabs->count(), 2);
        QCOMPARE(tabs->currentIndex(), 1);
        tabs->setCurrentIndex(0);
        QTRY_COMPARE(tree->getCurrentPage(), publicPage);
        QTRY_VERIFY(publicPage->isVisible());
    }

    void documentTabsKeepNativeContours()
    {
        const char* key = "_matterleast_effectiveColorScheme";
        const auto restore = qScopeGuard([key, saved = qApp->property(key)] { qApp->setProperty(key, saved); });
        // A parentless bar doesn't paint the same base. Leave room after
        // the last tab to check the join between the tabs and the empty strip.
        QWidget host;
        QTabBar reference(&host);
        DocumentTabBar themed(DocumentTabBar::Area::Navigation, &host);
        for (QTabBar* bar : {&reference, static_cast<QTabBar*>(&themed)}) {
            bar->setDocumentMode(true);
            bar->setExpanding(false);
            bar->setMovable(true);
            // Compare the full shape without glyphs. Windows 11 treats an
            // explicit text brush differently from an inherited one, even
            // at the same RGB. checkTabSubtext covers the labels separately.
            for (int i = 0; i < 3; ++i)
                bar->addTab(QString(8, QLatin1Char(' ')));
        }
        for (const auto& scheme : {QStringLiteral("default"), QStringLiteral("twilight"),
                                   QStringLiteral("light")}) {
            qApp->setProperty(key, scheme);
            auto palette = host.palette();
            if (scheme != QLatin1String("default")) {
                palette = AppearancePalette::builtinForScheme(scheme).widgetPalette();
                // Give all tabs the same input brushes as the reference.
                // Native gradients, borders and overlaps must survive intact.
                palette.setColor(QPalette::Base, palette.color(QPalette::Window));
                palette.setColor(QPalette::ToolTipBase, palette.color(QPalette::Window));
                palette.setColor(QPalette::ToolTipText, palette.color(QPalette::WindowText));
                palette.setColor(QPalette::PlaceholderText, palette.color(QPalette::WindowText));
            }
            host.setPalette(palette);
            reference.setPalette(palette);
            themed.setPalette(palette);
            for (auto direction : {Qt::LeftToRight, Qt::RightToLeft}) {
                host.setLayoutDirection(direction);
                const QSize size(themed.sizeHint().width() + 100, themed.sizeHint().height());
                reference.resize(size);
                themed.resize(size);
                for (int index = 0; index < themed.count(); ++index) {
                    reference.setCurrentIndex(index);
                    themed.setCurrentIndex(index);
                    QCOMPARE(themed.tabRect(index), reference.tabRect(index));
                    const auto expected = reference.grab().toImage();
                    const auto actual = themed.grab().toImage();
                    QCOMPARE(actual.size(), expected.size());
                    if (actual != expected)
                        qInfo() << scheme << direction << index << themed.style()->objectName();
                    QCOMPARE(actual, expected);
                }
            }
        }
    }

    void navigationTabsReserveStyleBase()
    {
        // Simulate a style such as Breeze that extends the bar below its tabs.
        struct RaisedBaseStyle final : QProxyStyle {
            QRect subElementRect(SubElement element, const QStyleOption* option,
                                 const QWidget* widget) const override
            {
                auto rect = QProxyStyle::subElementRect(element, option, widget);
                if (element == SE_TabWidgetTabBar) {
                    const auto* frame = qstyleoption_cast<const QStyleOptionTabWidgetFrame*>(option);
                    if (frame)
                        rect.setHeight(frame->tabBarSize.height() + 2);
                }
                return rect;
            }
        } style;
        QWidget host;
        DocumentTabBar navigation(DocumentTabBar::Area::Navigation, &host);
        DocumentTabBar sidebar(DocumentTabBar::Area::Sidebar, &host);
        for (auto* bar : {&navigation, &sidebar}) {
            bar->setStyle(&style);
            bar->setDocumentMode(true);
            bar->addTab(QStringLiteral("A"));
        }
        QCOMPARE(navigation.sizeHint().height(), navigation.QTabBar::sizeHint().height() + 2);
        QCOMPARE(sidebar.sizeHint(), sidebar.QTabBar::sizeHint());
    }

    void sidebarBackgroundFollowsScheme()
    {
        const char* key = "_matterleast_effectiveColorScheme";
        const auto savedScheme = qApp->property(key);
        auto* schemes = MLOptions::instance()->optionObject<QString>(APPEARANCE_CUSTOM_SCHEMES);
        const auto restore = qScopeGuard([&, original = schemes->value()] {
            schemes->setValue(original);
            qApp->setProperty(key, savedScheme);
        });
        schemes->setValue(QString());
        QSystemTrayIcon tray;
        MainWindow window(nullptr, tray);
        auto* tree = window.findChild<ChannelTree*>("channelList");
        auto* activity = window.findChild<ChannelQuickList*>("unreadSidebarList");
        auto* bar = window.findChild<QWidget*>("sidebarDestinationBar");
        QVERIFY(tree && activity && bar);
        auto* tabs = window.findChild<QTabWidget*>("sidebarTabs");
        auto* activityPage = window.findChild<QWidget*>("unreadSidebarPage");
        QVERIFY(tabs && activityPage);
        window.resize(900, 600);
        window.show();
        for (const QString& scheme : {QStringLiteral("light"), QStringLiteral("lavender"),
                                      QStringLiteral("sandstone"), QStringLiteral("lagoon"),
                                      QStringLiteral("nordic"), QStringLiteral("twilight"), QStringLiteral("amber-dusk"),
                                      QStringLiteral("dark"), QStringLiteral("default")}) {
            qApp->setProperty(key, scheme);
            const auto colors = AppearancePalette::forScheme(scheme);
            auto palette = colors.widgetPalette();
            if (scheme == QStringLiteral("default")) {
                // Simulate a style that left both viewports transparent during polish.
                tree->viewport()->setAutoFillBackground(false);
                activity->viewport()->setAutoFillBackground(false);
                palette.setColor(QPalette::Window, QColor(233, 234, 235));
                palette.setColor(QPalette::Base, QColor(255, 255, 255));
            }
            // Scope the simulated palette to this window. ApplicationAppearance
            // owns the process palette and can restore it on the next event.
            window.setPalette(palette);
            const auto expected = scheme == QStringLiteral("light") || scheme == QStringLiteral("default")
                    || scheme == QStringLiteral("dark") ? palette.color(QPalette::Base) : colors.sidebarBackground;
            for (QTreeView* list : {static_cast<QTreeView*>(tree), static_cast<QTreeView*>(activity)}) {
                QCOMPARE(list->frameWidth(), 0);
                auto* viewport = list->viewport();
                QCOMPARE(viewport->backgroundRole(), QPalette::Base);
                QTRY_VERIFY(viewport->autoFillBackground());
                QTRY_COMPARE(viewport->palette().color(QPalette::Base), expected);
                QCOMPARE(viewport->palette().color(QPalette::Window),
                         viewport->parentWidget()->palette().color(QPalette::Window));
                if (viewport == tree->viewport())
                    window.showChannelsSidebar();
                else
                    tabs->setCurrentWidget(activityPage);
                QTRY_VERIFY(viewport->isVisible());
                tabs->setLayoutDirection(viewport == tree->viewport() ? Qt::LeftToRight : Qt::RightToLeft);
                auto* toolbar = window.findChild<QWidget*>(viewport == tree->viewport()
                    ? QStringLiteral("teamToolbar") : QStringLiteral("activityFilterToolbar"));
                QVERIFY(toolbar && toolbar->isVisible());
                const auto header = scheme == QStringLiteral("default")
                    ? palette.color(QPalette::Window) : colors.sidebarHeader;
                QTRY_COMPARE(toolbar->palette().color(toolbar->backgroundRole()), header);
                QTRY_COMPARE(tabs->tabBar()->palette().color(documentHeaderRole()), header);
                checkTabPalette(tabs->tabBar(), toolbar, header, palette.color(QPalette::Base));
                const auto strip = toolbar->grab().toImage();
                QCOMPARE(strip.pixelColor(0, strip.height() / 2), header);
                auto* filter = window.findChild<QLineEdit*>("sidebarChannelFilter");
                QVERIFY(filter && filter->isVisible());
                QVERIFY(!filter->hasFrame() && filter->isClearButtonEnabled());
                const auto rowColors = filter->parentWidget()->palette();
                QCOMPARE(filter->palette().color(QPalette::Text), rowColors.color(QPalette::Text));
                QVERIFY(filter->palette().color(QPalette::PlaceholderText).alphaF()
                        < rowColors.color(QPalette::PlaceholderText).alphaF());
                QCOMPARE(filter->x(), 8);
                QCOMPARE(filter->parentWidget()->width() - filter->geometry().right() - 1, 8);
                QCOMPARE(list->mapTo(&window, QPoint()).y()
                         - filter->mapTo(&window, QPoint(0, filter->height())).y(), 5);
                const auto margins = filter->textMargins();
                QCOMPARE(margins.left() > margins.right(), !filter->isRightToLeft());
                const auto image = window.grab().toImage();
                for (int x : {0, list->width() / 2, list->width() - 1}) {
                    const auto line = list->mapTo(&window, QPoint(x, -1));
                    QCOMPARE(image.pixelColor(line * image.devicePixelRatio()), header);
                    const auto point = list->mapTo(&window, QPoint(x, list->height() / 2));
                    QCOMPARE(image.pixelColor(point * image.devicePixelRatio()), expected);
                }
            }
            int buttonWidth = 0;
            for (auto* shortcut : bar->findChildren<QPushButton*>())
                buttonWidth += shortcut->width();
            QCOMPARE(buttonWidth, bar->width());
            QCOMPARE(bar->palette().color(QPalette::Window),
                     bar->parentWidget()->palette().color(QPalette::Window));
        }

    }

    void sidebarOnlyChangesFollowServerMode()
    {
        auto* options = MLOptions::instance();
        auto* mode = options->optionObject<QString>(APPEARANCE_DESKTOP_MODE);
        auto* light = options->optionObject<QString>(APPEARANCE_SYSTEM_LIGHT_SCHEME);
        auto* dark = options->optionObject<QString>(APPEARANCE_SYSTEM_DARK_SCHEME);
        auto* schemes = options->optionObject<QString>(APPEARANCE_CUSTOM_SCHEMES);
        const auto restore = qScopeGuard([&, m = mode->value(), l = light->value(), d = dark->value(),
                s = schemes->value(), scheme = qApp->property("_matterleast_effectiveColorScheme"),
                server = qApp->property("_matterleast_serverColorMode"),
                unread = qApp->property(UnreadChannelProperty), original = QApplication::palette()] {
            mode->setValue(m);
            light->setValue(l);
            dark->setValue(d);
            schemes->setValue(s);
            qApp->setProperty("_matterleast_serverColorMode", server);
            qApp->setProperty("_matterleast_effectiveColorScheme", scheme);
            qApp->setProperty(UnreadChannelProperty, unread);
            QApplication::setPalette(original);
        });

        auto custom = AppearancePalette::builtinForScheme(QStringLiteral("nordic"));
        custom.advancedSelection = true;
        custom.sidebarBackground = QColor("#f2f4ff");
        custom.sidebarText = QColor("#231122");
        custom.sidebarHeader = QColor("#fffaff");
        custom.sidebarHeaderText = QColor("#103050");
        auto alternate = custom;
        alternate.sidebarHeader = QColor("#526374");
        alternate.sidebarHeaderText = QColor("#fbfbff");
        AppearanceCatalog catalog;
        QVERIFY(catalog.setEntry("custom-dark", custom.toEntry("Theme A", true)));
        QVERIFY(catalog.setEntry("custom-light", alternate.toEntry("Theme B", false)));
        schemes->setValue(catalog.toJson());
        dark->setValue(QStringLiteral("custom-dark"));
        light->setValue(QStringLiteral("custom-light"));
        mode->setValue(QStringLiteral("server"));
        qApp->setProperty("_matterleast_serverColorMode", QStringLiteral("dark"));
        QScopedPointer<QObject> owner(initializeApplicationAppearance(*qApp));
        QSystemTrayIcon tray;
        AccountManager manager;
        QVERIFY(manager.load({}));
        MainWindow window(nullptr, tray);
        window.installServersSidebar(manager);
        auto* servers = window.findChild<QWidget*>("serversToolbar");
        QVERIFY(servers);
        auto* tree = window.findChild<ChannelTree*>("channelList");
        auto* activity = window.findChild<ChannelQuickList*>("unreadSidebarList");
        auto* tabs = window.findChild<QTabWidget*>("sidebarTabs");
        auto* filters = window.findChild<QWidget*>("activityFilterToolbar");
        auto* team = window.findChild<QWidget*>("teamToolbar");
        QVERIFY(tree && activity && tabs && filters && team);
        window.resize(900, 600);
        window.show();
        tabs->setCurrentWidget(window.findChild<QWidget*>("unreadSidebarPage"));
        const auto check = [&](const AppearancePalette& colors) {
            for (auto* view : {tree->viewport(), activity->viewport()}) {
                QTRY_COMPARE(view->palette().color(QPalette::Base), colors.sidebarBackground);
                QCOMPARE(view->palette().color(QPalette::Text), colors.sidebarText);
            }
            for (auto* toolbar : {team, filters, servers}) {
                QTRY_COMPARE(toolbar->palette().color(QPalette::Window), colors.sidebarHeader);
                QCOMPARE(toolbar->palette().color(QPalette::ButtonText), colors.sidebarHeaderText);
            }
            QCOMPARE(tabs->tabBar()->palette().color(QPalette::ToolTipText), colors.sidebarHeaderText);
            checkTabPalette(tabs->tabBar(), filters, colors.sidebarHeader, colors.surface);
        };
        check(custom);
        auto* rounding = MLOptions::instance()->optionObject<bool>(APPEARANCE_ROUNDED_CORNERS, false);
        const auto previousRounding = rounding->value();
        const auto restoreRounding = qScopeGuard([&] { rounding->setValue(previousRounding); });
        rounding->setValue(true);
        QTRY_COMPARE(window.centralWidget()->layout()->contentsMargins().left(), 5);
        QTRY_COMPARE(tabs->tabBar()->x(), 5);
        auto* radius = MLOptions::instance()->optionObject<int>(APPEARANCE_CORNER_RADIUS, 5);
        const auto savedRadius = radius->value();
        const auto restoreRadius = qScopeGuard([&] { radius->setValue(savedRadius); });
        SeparatorStyle style;
        auto* previousStyle = tabs->tabBar()->style();
        const auto restoreStyle = qScopeGuard([&] { tabs->tabBar()->setStyle(previousStyle); });
        tabs->tabBar()->setStyle(&style);
        radius->setValue(10);
        QTRY_COMPARE(tabs->tabBar()->x(), 10);
        checkHeaderArc(tabs, filters, false);
        window.showServersSidebar();
        QTRY_COMPARE(servers->grab().toImage().pixelColor(1, 1), window.palette().color(QPalette::Window));
        checkHeaderArc(tabs, servers, false);
        tabs->setCurrentWidget(window.findChild<QWidget*>("unreadSidebarPage"));
        tabs->tabBar()->setStyle(previousStyle);
        QTRY_COMPARE(filters->grab().toImage().pixelColor(1, 1), window.palette().color(QPalette::Window));
        radius->setValue(5);
        QTRY_COMPARE(tabs->tabBar()->x(), 5);
        QTRY_COMPARE(filters->grab().toImage().pixelColor(0, 0), window.palette().color(QPalette::Window));
        rounding->setValue(false);
        QTRY_COMPARE(window.centralWidget()->layout()->contentsMargins().left(), 0);
        QTRY_COMPARE(tabs->tabBar()->x(), 0);
        QTRY_COMPARE(filters->grab().toImage().pixelColor(0, 0), custom.sidebarHeader);
        const auto shared = QApplication::palette();
        // Neither the mappings nor the application palette change.
        qApp->setProperty("_matterleast_serverColorMode", QStringLiteral("light"));
        QTRY_COMPARE(effectiveApplicationColorScheme(), QStringLiteral("custom-light"));
        check(alternate);
        checkTabSubtext(tabs->tabBar(), false);
        alternate.sidebarText = QColor("#102030");
        QVERIFY(catalog.setEntry("custom-light", alternate.toEntry("Theme B", false)));
        schemes->setValue(catalog.toJson());
        QTRY_COMPARE(tree->viewport()->palette().color(QPalette::Text), alternate.sidebarText);
        auto* bar = window.findChild<QWidget*>("sidebarDestinationBar");
        QVERIFY(bar);
        auto* saved = bar->findChild<QPushButton*>("sidebarSaved");
        QVERIFY(saved);
        alternate.initializeSelection();
        alternate.selection.destinationBackground = QColor("#253446");
        alternate.selection.destinationButtons = {QColor("#abcdee"), QColor("#50408090"),
            QColor("#cdeefe"), QColor("#445566"), QColor("#ebfcff")};
        alternate.advancedSelection = true;
        alternate.selection.hover = QColor("#effaff");
        alternate.selection.menu = QColor("#deeaff");
        QVERIFY(catalog.setEntry("custom-light", alternate.toEntry("Theme B", false)));
        schemes->setValue(catalog.toJson());
        QTRY_COMPARE(selectionColors().hover, alternate.selection.hover);
        QTRY_COMPARE(selectionColors().menu, alternate.selection.menu);
        QTRY_COMPARE(bar->palette().color(QPalette::Window), alternate.selection.destinationBackground);
        QVERIFY(bar->autoFillBackground());
        QVERIFY(!(buttonColors(*saved) != alternate.selection.destinationButtons));
        QVERIFY(buttonColors(*saved) != alternate.selection.sidebarButtons);
        QCOMPARE(bar->grab().toImage().pixelColor(1, 1), alternate.selection.destinationBackground);
        QCOMPARE(QApplication::palette(), shared);

        SettingsWindow settings;
        settings.resize(900, 800);
        settings.show();
        auto* sections = settings.findChild<QListWidget*>("settingsSections");
        QVERIFY(sections);
        QMenu menu;
        followMenuAppearance(&menu);
        const auto checkNavigation = [&](const QString& id) {
            QTRY_COMPARE(effectiveApplicationColorScheme(), id);
            const auto theme = AppearancePalette::forScheme(id);
            const auto& roles = theme.selection;
            QTRY_COMPARE(sections->palette().color(QPalette::Text), theme.sidebarText);
            QCOMPARE(sections->palette().color(QPalette::HighlightedText), roles.sidebarSelectedText);
            QCOMPARE(menu.palette().color(QPalette::Window), roles.menuBackground);
            auto* viewport = sections->viewport();
            QVERIFY(viewport->height() > sections->visualItemRect(sections->item(sections->count() - 1)).bottom() + 1);
            const auto image = viewport->grab().toImage();
            QCOMPARE(image.pixelColor(2, image.height() - 2), theme.sidebarBackground);
            const auto render = [&](QStyle::State state) {
                QStyleOptionViewItem option;
                option.initFrom(sections);
                option.state = QStyle::State_Enabled | state;
                option.rect = QRect(0, 0, 200, 32);
                QImage row(option.rect.size(), QImage::Format_ARGB32_Premultiplied);
                row.fill(Qt::transparent);
                QPainter painter(&row);
                sections->itemDelegate()->paint(&painter, option, sections->model()->index(0, 0));
                painter.end();
                return row.pixelColor(0, 16);
            };
            const auto over = [&](const QColor& overlay) {
                QImage pixel(1, 1, QImage::Format_ARGB32_Premultiplied);
                pixel.fill(theme.sidebarBackground);
                QPainter painter(&pixel);
                painter.fillRect(pixel.rect(), overlay);
                painter.end();
                return pixel.pixelColor(0, 0);
            };
            QCOMPARE(render(QStyle::State_None), theme.sidebarBackground);
            QCOMPARE(render(QStyle::State_MouseOver), over(roles.sidebarHover));
            QCOMPARE(render(QStyle::State_Selected | QStyle::State_MouseOver), over(roles.sidebarSelected));
        };
        light->setValue(QStringLiteral("mattermostish"));
        checkNavigation(QStringLiteral("mattermostish"));
        dark->setValue(QStringLiteral("amber-dusk"));
        qApp->setProperty("_matterleast_serverColorMode", QStringLiteral("dark"));
        checkNavigation(QStringLiteral("amber-dusk"));
        qApp->setProperty("_matterleast_serverColorMode", QStringLiteral("light"));
        checkNavigation(QStringLiteral("mattermostish"));
        sections->setFocus();
        sections->setCurrentRow(0);
        QTest::keyClick(sections, Qt::Key_Down);
        QCOMPARE(sections->currentRow(), 1);
        light->setValue(QStringLiteral("light"));
        QTRY_COMPARE(effectiveApplicationColorScheme(), QStringLiteral("light"));
        QCOMPARE(sections->palette().color(QPalette::AlternateBase), settings.palette().color(QPalette::AlternateBase));

        mode->setValue(QStringLiteral("default"));
        light->setValue(QStringLiteral(""));
        dark->setValue(QStringLiteral(""));
        QTRY_COMPARE(effectiveApplicationColorScheme(), QStringLiteral("default"));
        QVERIFY(!selectionColors().menu.isValid());
        QCOMPARE(sections->palette().color(QPalette::AlternateBase), settings.palette().color(QPalette::AlternateBase));
        QTRY_VERIFY(!bar->autoFillBackground());
        QCOMPARE(bar->palette().color(QPalette::Window), bar->parentWidget()->palette().color(QPalette::Window));
    }

    void channelReadUpdatesOnlyItsOwnFilteredRowsAndAncestors()
    {
        SingleAccountTestSession fixture(QStringLiteral("sidebar-filter"));
        auto& account = fixture.account;
        auto& storage = fixture.backend.getStorage();
        QVERIFY(storage.addUser({{"id", "user"}, {"username", "user"}}, true));
        auto* team = storage.addTeam({{"id", "team"}, {"name", "team"}, {"display_name", "Team A"}});
        QVERIFY(team);
        auto* channel = storage.addTeamChannel(*team, {{"id", "channel"}, {"team_id", team->id},
            {"type", "O"}, {"name", "channel"}, {"display_name", "Channel A"}});
        QVERIFY(channel);
        SidebarCategory category;
        category.id = QStringLiteral("channels");
        category.teamId = team->id;
        category.type = QStringLiteral("channels");
        category.channelIds << channel->id;
        SidebarTeamState state;
        state.categories.insert(category.id, category);
        state.order << category.id;
        auto& sidebar = account.conversations();
        sidebar.applyLocalTeamState(team->id, state);

        QSystemTrayIcon tray;
        MainWindow window(nullptr, tray);
        window.setVisibleAccounts({account.id()}, {}, QStringLiteral("recent"));
        QVERIFY(AccountTestSession::present(window, account));
        window.showChannelsSidebar();
        auto* tree = window.findChild<ChannelTree*>("channelList");
        auto* unreadOnly = window.findChild<QToolButton*>("channelsUnreadFilterButton");
        QVERIFY(tree && unreadOnly);
        unreadOnly->setChecked(true);
        const auto rows = tree->sidebarModel()->channelRows().value({account.id(), channel->id});
        QCOMPARE(rows.size(), 1);
        auto* row = rows.front();
        auto* parent = row->parentNode();
        QVERIFY(parent && tree->isNodeHidden(row) && tree->isNodeHidden(parent));

        auto* bar = window.findChild<QWidget*>("sidebarDestinationBar");
        QVERIFY(bar);
        const auto shortcuts = bar->findChildren<QPushButton*>();
        QCOMPARE(shortcuts.size(), 4);
        const int growth = qMax(0, QFontMetrics(QApplication::font()).height() - 20);
        for (auto* shortcut : shortcuts) {
            QVERIFY(shortcut->property(ThemeIconFullSelectionProperty).toBool());
            const int extent = (shortcut->objectName() == QStringLiteral("sidebarSaved") ? 19 : 21) + growth;
            QCOMPARE(shortcut->iconSize(), QSize(extent, extent));
            if (shortcut->objectName() != QStringLiteral("sidebarDrafts"))
                QVERIFY(!shortcut->property(ThemeIconCountProperty).isValid());
        }
        const int footerHeight = bar->height();
        for (int kind : {SidebarItem::PersonalDestination, SidebarItem::DraftsDestination,
                         SidebarItem::SavedDestination, SidebarItem::RecentMentionsDestination}) {
            auto* destination = tree->destinationRow(account.id(), kind);
            QVERIFY(destination && tree->isNodeHidden(destination));
        }
        auto* drafts = bar->findChild<QPushButton*>("sidebarDrafts");
        QVERIFY(drafts && drafts->isEnabled());
        const auto count = [drafts] { return drafts->property(ThemeIconCountProperty).toInt(); };
        const int before = count();
        account.drafts().updateDraft(channel->id, {}, QStringLiteral("Sample draft"), {});
        QTRY_COMPARE(count(), before + 1);
        account.drafts().removeDraft(channel->id, {});
        QTRY_COMPARE(count(), before);
        QCOMPARE(bar->height(), footerHeight);

        // Read changes must not rerun category decoration or rebuild the tree.
        const QPersistentModelIndex stable(tree->indexFromItem(row));
        parent->setData(Qt::ToolTipRole, QStringLiteral("Category A"));
        const auto badge = [row] { return row->data(SidebarItem::UnreadMentionCountRole).toInt(); };
        sidebar.applyServerPostUnread(channel->id, {{"channel_id", channel->id}, {"msg_count", 0}});
        QVERIFY(!tree->isNodeHidden(row) && !tree->isNodeHidden(parent));
        QCOMPARE(badge(), 0);
        for (int mentions : {2, 1}) {
            sidebar.applyServerPostUnread(channel->id, {{"channel_id", channel->id},
                {"msg_count", 0}, {"mention_count", mentions}});
            QCOMPARE(badge(), mentions);
        }
        sidebar.markChannelViewedLocally(*channel);
        QCOMPARE(badge(), 0);
        QVERIFY(tree->isNodeHidden(row) && tree->isNodeHidden(parent));
        QCOMPARE(tree->itemFromIndex(stable), row);
        QCOMPARE(parent->data(Qt::ToolTipRole).toString(), QStringLiteral("Category A"));

        auto* mode = MLOptions::instance()->optionObject<int>(CHANNEL_TREE_MODE, 0);
        const QVariant previousMode = mode->value();
        const auto restoreMode = qScopeGuard([&] { mode->setValue(previousMode); });
        mode->setValue(0);
        auto* button = window.findChild<QPushButton*>("channelsThreadModeButton");
        QVERIFY(button && !button->isChecked());
        QCOMPARE(button->size(), unreadOnly->size());
        account.following().markPostUnread(channel->id, "root-a", "reply-a", QDateTime::currentMSecsSinceEpoch());
        button->click();
        QCOMPARE(mode->value().toInt(), 1);
        QVERIFY(button->isChecked());
        QTRY_COMPARE(row->childCount(), 1);
        QTRY_VERIFY(!tree->isNodeHidden(row) && !tree->isNodeHidden(parent));
        QVERIFY(!row->data(SidebarItem::UnreadRole).toBool());
        button->click();
        QCOMPARE(mode->value().toInt(), 2);
        QVERIFY(button->isChecked());
        QCOMPARE(button->property(ThemeIconResourceProperty).toString(), QString(":/icons/message-balloon-unread"));
        button->click();
        QCOMPARE(mode->value().toInt(), 0);
        QTRY_VERIFY(tree->isNodeHidden(row) && tree->isNodeHidden(parent));
        QTRY_COMPARE(row->childCount(), 0);
    }

    void acceptedGroupPostPromotesExistingAndHiddenConversations()
    {
        Server server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        SingleAccountTestSession fixture(QStringLiteral("group-activity"));
        auto& backend = fixture.backend;
        auto& account = fixture.account;
        backend.networkSession().setHost(serverBaseUrl(server));
        auto& storage = backend.getStorage();
        QVERIFY(AccountTestSession::seedLoginUser(backend, {{"id", "user"}, {"username", "tester"}}));
        auto* team = storage.addTeam({{"id", "team"}, {"name", "team"}, {"display_name", "Team"}});
        QVERIFY(team);
        const auto addGroup = [&](const QString& id, int time) {
            return storage.addGroupChannel({{"id", id}, {"type", "G"},
                {"display_name", id}, {"last_post_at", time}});
        };
        auto* old = addGroup(QStringLiteral("old"), 100);
        auto* recent = addGroup(QStringLiteral("recent"), 200);
        auto* hidden = addGroup(QStringLiteral("hidden"), 50);
        QVERIFY(old && recent && hidden);
        SidebarCategory category;
        category.id = QStringLiteral("dm");
        category.teamId = team->id;
        category.type = QStringLiteral("direct_messages");
        category.sorting = QStringLiteral("recent");
        category.channelIds = QStringList{old->id, recent->id};
        SidebarTeamState state;
        state.categories.insert(category.id, category);
        state.order << category.id;
        auto& sidebar = account.conversations();
        sidebar.applyLocalTeamState(team->id, state);
        QStackedWidget stack;
        ChannelTree tree;
        tree.setChatAreaStackedWidget(&stack);
        QVERIFY(tree.setVisibleAccountRoots({account.id()}));
        QVERIFY(tree.registerAccount(account));
        tree.addTeam(backend, *team);
        sidebar.applyLocalTeamState(team->id, state);
        const auto rowFor = [&](const QString& id) -> SidebarTreeNode* {
            const auto rows = tree.sidebarModel()->channelRows().value({account.id(), id});
            return rows.isEmpty() ? nullptr : rows.front();
        };
        auto* oldRow = rowFor(old->id);
        QVERIFY(oldRow && rowFor(recent->id));
        QCOMPARE(oldRow->parentNode()->indexOfChild(oldRow), 1);
        tree.openStoredChannelForAccount(hidden->id, account.id());
        QVERIFY(tree.getCurrentPage());
        QCOMPARE(&tree.getCurrentPage()->getChannel(), hidden);
        QVERIFY(!rowFor(hidden->id));
        QVERIFY(!tree.currentItem());
        QSignalSpy incoming(&backend, &Backend::onNewPost);
        QSignalSpy accepted(&backend, &Backend::localPostAccepted);
        server.createdPostResponse = {{"id", "sent-old"}, {"channel_id", old->id},
            {"user_id", "user"}, {"message", "sent"}, {"create_at", 500}};
        backend.postCreator().createPostDetailed(*old, QStringLiteral("sent"), {}, {}, {}, {}, {});
        QTRY_COMPARE(accepted.size(), 1);
        QCOMPARE(server.postCreateRequests, 1);
        QCOMPARE(incoming.size(), 0);
        QCOMPARE(old->last_post_at, uint64_t(500));
        QCOMPARE(oldRow->parentNode()->indexOfChild(oldRow), 0);
        QCOMPARE(&tree.getCurrentPage()->getChannel(), hidden);
        QVERIFY(!tree.currentItem());
        // A subsequent echo of the already acknowledged post must not create
        // a second incoming notification or undo the new ordering.
        emit backend.serverPostReady(old->id, server.createdPostResponse);
        QCOMPARE(incoming.size(), 0);
        QCOMPARE(oldRow->parentNode()->indexOfChild(oldRow), 0);

        server.createdPostResponse = {{"id", "sent-hidden"}, {"channel_id", hidden->id},
            {"user_id", "user"}, {"message", "sent"}, {"create_at", 600}};
        backend.postCreator().createPostDetailed(*hidden, QStringLiteral("sent"), {}, {}, {}, {}, {});
        QTRY_COMPARE(accepted.size(), 2);
        QCOMPARE(server.postCreateRequests, 2);
        QCOMPARE(incoming.size(), 0);
        auto* hiddenRow = rowFor(hidden->id);
        QVERIFY(hiddenRow);
        QCOMPARE(hiddenRow->parentNode()->indexOfChild(hiddenRow), 0);
        QCOMPARE(tree.currentItem(), hiddenRow);
        QCOMPARE(&tree.getCurrentPage()->getChannel(), hidden);
    }

    void restoringStoredGroupConversationDoesNotRequireCategoryAdmission()
    {
        Server server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        SingleAccountTestSession fixture(QStringLiteral("a"));
        auto& [accountManager, account, backendSession, backend] = fixture;
        backend.networkSession().setHost(serverBaseUrl(server));
        auto& storage = backend.getStorage();
        AccountTestSession::seedLoginUser(backend, {{"id", "user"}, {"username", "tester"}});
        QVERIFY(storage.addTeam({{"id", "team"}, {"display_name", "Team"}}));

        QSystemTrayIcon tray;
        ViewNavigationSession view(QStringLiteral("retained"));
        view.setAllowedAccounts({account.id()});
        ViewNavigationSession::Location location;
        location.accountId = account.id();
        location.channelId = QStringLiteral("channel");
        QVERIFY(Test::appendViewTab(view, location, QStringLiteral("Test chat")));
        MainWindow window(nullptr, tray);
        window.setVisibleAccounts({account.id()}, {}, QStringLiteral("recent"));
        window.bindViewNavigation(&view);
        QVERIFY(AccountTestSession::present(window, account));
        window.selectPresentationBackend(&backend);
        auto* tree = window.findChild<ChannelTree*>("channelList");
        QVERIFY(tree);
        QVERIFY(!tree->getCurrentPage());

        auto* group = storage.addOwnChannel({
            {"id", "channel"}, {"type", "G"}, {"display_name", "Test chat"}});
        QVERIFY(group);
        auto& sidebar = account.conversations();
        SidebarCategory direct;
        direct.id = QStringLiteral("dm");
        direct.teamId = QStringLiteral("team");
        direct.type = QStringLiteral("direct_messages");
        SidebarTeamState state;
        state.categories.insert(direct.id, direct);
        state.order << direct.id;
        // The retained destination is known to Storage but is not in the
        // category. Restoration must not mutate the category.
        sidebar.applyLocalTeamState(direct.teamId, state);
        QTRY_VERIFY(tree->getCurrentPage());
        QCOMPARE(&tree->getCurrentPage()->getChannel(), group);
        QCOMPARE(tree->getCurrentPage()->session(), &backend);
        QCOMPARE(view.tabs().count(), 1);
        QCOMPARE(view.activeTab(), 0);
        QVERIFY(sidebar.teamState("team")->category("dm")->channelIds.isEmpty());
    }

    void permanentWindowSurvivesAccountDetachAndViewSwitch()
    {
        Server serverA;
        Server serverB;
        serverA.startupChannels = true;
        serverB.startupChannels = true;
        QVERIFY(serverA.listen(QHostAddress::LocalHost));
        QVERIFY(serverB.listen(QHostAddress::LocalHost));
        AccountManager accountManager;
        Account& accountA = AccountTestSession::createAccount(accountManager, "a");
        Account& accountB = AccountTestSession::createAccount(accountManager, "b");
        auto firstSession = AccountTestSession::create(accountA);
        Backend& first = *firstSession;
        auto secondSession = AccountTestSession::create(accountB);
        Backend& second = *secondSession;
        first.networkSession().setHost(serverBaseUrl(serverA));
        second.networkSession().setHost(serverBaseUrl(serverB));
        for (auto* owner : {&first, &second}) {
            AccountTestSession::seedLoginUser(*owner, QJsonObject {{"id", "user"}, {"username", "tester"}});
            owner->startAccountData();
        }
        QSystemTrayIcon tray;
        ViewNavigationSession combined("combined");
        combined.setAllowedAccounts({"a", "b"});
        ViewNavigationSession onlyA("only-a");
        onlyA.setAllowedAccounts({"a"});
        ViewNavigationSession onlyB("only-b");
        onlyB.setAllowedAccounts({"b"});
        ViewNavigationSession::Location savedChannel;
        savedChannel.accountId = accountB.id();
        savedChannel.channelId = QStringLiteral("channel");
        QVERIFY(Test::appendViewTab(onlyB, savedChannel));
        MainWindow window(nullptr, tray);
        window.setVisibleAccounts({"a", "b"}, {}, "recent");
        window.bindViewNavigation(&combined);
        auto* tree = window.findChild<ChannelTree*>("channelList");
        auto* tabs = window.findChild<QTabBar*>("navigationTabs");
        auto* stack = window.findChild<QStackedWidget*>("chatAreaStackedWidget");
        QVERIFY(tree && tabs && stack);
        const auto splitters = window.findChildren<QSplitter*>();
        QVERIFY(AccountTestSession::present(window, accountA));

        // The incoming profile's View can be restored before its session is
        // admitted to Widgets, even with a fully cached server catalog.
        QTRY_VERIFY(accountB.conversations().teamState("team"));
        QTRY_VERIFY(accountB.storage()->getChannelById("channel"));
        window.setVisibleAccounts({"b"}, {}, "recent");
        window.bindViewNavigation(&onlyB);
        QCOMPARE(tabs->count(), 1);
        QCOMPARE(tabs->currentIndex(), 0);
        QVERIFY(!tree->getCurrentPage());
        QVERIFY(AccountTestSession::present(window, accountB));
        // No tab click or subsequent network signal may be required.
        QVERIFY(tree->getCurrentPage());
        QCOMPARE(tree->getCurrentPage()->account(), &accountB);
        QCOMPARE(tree->getCurrentPage()->getChannel().id, savedChannel.channelId);
        QCOMPARE(onlyB.activeTab(), 0);
        QCOMPARE(onlyB.tabs().count(), 1);
        QVERIFY(onlyB.currentLocation().sameDestination(savedChannel));

        window.setVisibleAccounts({"a", "b"}, {}, "recent");
        window.bindViewNavigation(&combined);
        window.selectPresentationBackend(&first);
        window.resize(1100, 700);
        window.show();
        QTRY_VERIFY(accountA.conversations().teamState("team"));
        QTRY_VERIFY(accountB.conversations().teamState("team"));
        accountA.navigation().openChannelInTab("channel");
        QTRY_VERIFY(tree->getCurrentPage()
            && tree->getCurrentPage()->session() == &first);
        QPointer<ChatArea> firstPage(tree->getCurrentPage());
        accountB.navigation().openChannelInTab("channel");
        QTRY_VERIFY(tree->getCurrentPage()
            && tree->getCurrentPage()->session() == &second);
        QPointer<ChatArea> secondPage(tree->getCurrentPage());
        QCOMPARE(window.backendOrNull(), &first);
        // Only the displayed account's channel can suppress a notification.
        auto& visibility = NavigationUiController::instance(window);
        window.activateWindow();
        QTRY_VERIFY(window.isActiveWindow());
        QVERIFY(visibility.isConversationVisible(second, QStringLiteral("channel"), {}));
        QVERIFY(!visibility.isConversationVisible(first, QStringLiteral("channel"), {}));
        QVERIFY(!visibility.isConversationVisible(second, QStringLiteral("other"), {}));

        QWidget otherWindow;
        otherWindow.show();
        otherWindow.activateWindow();
        QTRY_VERIFY(otherWindow.isActiveWindow());
        QVERIFY(!window.isActiveWindow());
        QVERIFY(secondPage && secondPage->isVisible());
        QVERIFY(!visibility.isConversationVisible(second, QStringLiteral("channel"), {}));
        otherWindow.hide();
        window.activateWindow();
        QTRY_VERIFY(window.isActiveWindow());

        window.setVisibleAccounts({"a"}, {}, "recent");
        window.bindViewNavigation(&onlyA);
        accountA.navigation().openChannel("channel");
        QTRY_COMPARE(tree->getCurrentPage(), firstPage.data());
        window.setVisibleAccounts({"a", "b"}, {}, "recent");
        window.bindViewNavigation(&combined);
        QTRY_COMPARE(tree->getCurrentPage(), secondPage.data());
        const auto teamRow = [tree] {
            for (auto* row : tree->allItems()) {
                if (row->data(ChannelTree::ItemKindRole).toInt() == ChannelTree::TeamItemKind
                    && row->data(ChannelTree::ItemAccountIdRole).toString() == QStringLiteral("b"))
                    return row;
            }
            return static_cast<SidebarTreeNode*>(nullptr);
        };
        auto* retainedTeam = teamRow();
        QVERIFY(retainedTeam);
        // The visible chat belongs to B while the header still belongs to A.
        auto* draftsButton = window.findChild<QPushButton*>("sidebarDrafts");
        QVERIFY(draftsButton && draftsButton->isEnabled());
        draftsButton->click();
        QVERIFY(draftsButton->isChecked());
        // A materialized collection belongs to Account, not its transport.
        QPointer<PostCollectionView> retainedDrafts(
            qobject_cast<PostCollectionView*>(stack->currentWidget()));
        QVERIFY(retainedDrafts);
        QVERIFY(window.isActiveWindow());
        QVERIFY(secondPage && !secondPage->isVisible());
        QVERIFY(!visibility.isConversationVisible(second, QStringLiteral("channel"), {}));
        QCOMPARE(retainedDrafts->viewMode(), PostCollectionView::Mode::Drafts);
        window.releaseSessionViews(accountB, second, true);
        QVERIFY(retainedDrafts);
        QCOMPARE(retainedDrafts->account(), &accountB);
        QCOMPARE(teamRow(), retainedTeam);
        QVERIFY(secondPage);
        QCOMPARE(secondPage->account(), &accountB);
        QVERIFY(firstPage);
        QVERIFY(!window.admitsNavigationBackend(second));
        QCOMPARE(combined.tabs().count(), 2);
        accountA.navigation().openChannel("channel");
        QTRY_COMPARE(tree->getCurrentPage(), firstPage.data());
        QCOMPARE(window.findChild<ChannelTree*>("channelList"), tree);
        QCOMPARE(window.findChild<QTabBar*>("navigationTabs"), tabs);
        QCOMPARE(window.findChild<QStackedWidget*>("chatAreaStackedWidget"), stack);
        QCOMPARE(window.findChildren<QSplitter*>(), splitters);
        QCOMPARE(serverA.accountChannelLookups.size(), 1);
        QCOMPARE(serverB.accountChannelLookups.size(), 1);

        // Reuse the same account-owned navigation binding after the session
        // has actually been destroyed, not merely disconnected from Widgets.
        auto* retainedNavigation = &accountB.navigation();
        const auto generation = retainedNavigation->beginNavigation();
        secondSession.reset();
        QVERIFY(!accountB.backend());
        QVERIFY(secondPage);
        QVERIFY(!secondPage->session());
        QVERIFY(retainedDrafts);
        QCOMPARE(retainedDrafts->account(), &accountB);
        window.openAccountDestination(accountB, SidebarItem::DraftsDestination, {});
        QCOMPARE(stack->currentWidget(), static_cast<QWidget*>(retainedDrafts.data()));
        window.openAccountDestination(accountB, SidebarItem::SavedDestination, {});
        auto* saved = qobject_cast<PostCollectionView*>(stack->currentWidget());
        QVERIFY(saved && saved->account() == &accountB);
        QCOMPARE(saved->viewMode(), PostCollectionView::Mode::Saved);
        QVERIFY(!draftsButton->isChecked());
        QVERIFY(window.findChild<QPushButton*>("sidebarSaved")->isChecked());
        window.openAccountDestination(accountB, SidebarItem::RecentMentionsDestination, {});
        auto* mentions = qobject_cast<PostCollectionView*>(stack->currentWidget());
        QVERIFY(mentions && mentions->account() == &accountB);
        QCOMPARE(mentions->viewMode(), PostCollectionView::Mode::RecentMentions);
        QCOMPARE(teamRow(), retainedTeam);

        // Cached category reconciliation and filtering must not depend on a
        // Backend. Both accounts deliberately use the same remote team ID.
        auto& offlineSidebar = accountB.conversations();
        const auto* originalState = offlineSidebar.teamState("team");
        QVERIFY(originalState);
        const SidebarTeamState original = *originalState;
        SidebarTeamState cached = original;
        SidebarCategory local;
        local.id = QStringLiteral("offline-category");
        local.teamId = QStringLiteral("team");
        local.type = QStringLiteral("custom");
        local.displayName = QStringLiteral("Offline cached category");
        cached.categories.insert(local.id, local);
        cached.order.append(local.id);
        offlineSidebar.applyLocalTeamState("team", cached);
        auto* offlineCategory = static_cast<SidebarTreeNode*>(nullptr);
        for (int i = 0; i < retainedTeam->childCount(); ++i) {
            auto* row = retainedTeam->childNode(i);
            if (row->data(SidebarItem::IdRole).toString() == local.id)
                offlineCategory = row;
        }
        QVERIFY(offlineCategory);
        QCOMPARE(offlineCategory->data(SidebarItem::AccountIdRole).toString(), QStringLiteral("b"));
        QVERIFY(!accountA.conversations().teamState("team")->category(local.id));
        tree->setConversationSearchTerm(QStringLiteral("offline query"));
        QVERIFY(offlineSidebar.conversationSearchActive());
        QVERIFY(accountA.conversations().conversationSearchActive());
        tree->setConversationSearchTerm({});
        QVERIFY(!offlineSidebar.conversationSearchActive());
        QVERIFY(!accountA.conversations().conversationSearchActive());
        offlineSidebar.applyLocalTeamState("team", original);
        QCOMPARE(teamRow(), retainedTeam);
        QVERIFY(!retainedNavigation->isNavigationCurrent(generation));
        QVERIFY(window.navigationAccounts().contains(&accountB));

        // The offline account can reuse a channel tab and create an explicit
        // thread tab without contacting the other account's server.
        retainedNavigation->openChannel("channel");
        QTRY_COMPARE(tree->getCurrentPage(), secondPage.data());
        auto& navigation = NavigationUiController::instance(window);
        const QString retainedRoot = rootId(906);
        retainedNavigation->openThreadInTab("channel", retainedRoot);
        QTRY_VERIFY(navigation.findThreadForAccount(accountB, "channel", retainedRoot));
        QPointer<ChatArea> retainedThread(
            navigation.findThreadForAccount(accountB, "channel", retainedRoot));
        QVERIFY(!retainedThread->session());
        QVERIFY(!navigation.findThreadForAccount(accountA, "channel", retainedRoot));
        // Switching tabs still retires an inactive thread presentation.
        retainedNavigation->openChannel("channel");
        QTRY_VERIFY(retainedThread.isNull());
        QTRY_COMPARE(tree->getCurrentPage(), secondPage.data());
        retainedNavigation->openThreadInTab("channel", retainedRoot);
        QTRY_VERIFY(navigation.findThreadForAccount(accountB, "channel", retainedRoot));
        retainedThread = navigation.findThreadForAccount(accountB, "channel", retainedRoot);
        QVERIFY(!retainedThread->session());

        secondSession = AccountTestSession::create(accountB);
        auto& replacement = *secondSession;
        replacement.networkSession().setHost(serverBaseUrl(serverB));
        QVERIFY(AccountTestSession::present(window, accountB));
        QCOMPARE(teamRow(), retainedTeam);
        QCOMPARE(&accountB.navigation(), retainedNavigation);
        QVERIFY(retainedDrafts);
        QCOMPARE(retainedDrafts->account(), &accountB);
        QVERIFY(retainedThread);
        QCOMPARE(navigation.findThreadForAccount(accountB, "channel", retainedRoot),
                 retainedThread.data());
        QCOMPARE(retainedThread->session(), &replacement);
        retainedNavigation->openChannelInTab("channel");
        QTRY_VERIFY(tree->getCurrentPage()
            && tree->getCurrentPage()->account() == &accountB
            && tree->getCurrentPage()->session() == &replacement);
        QCOMPARE(tree->getCurrentPage(), secondPage.data());
        QCOMPARE(secondPage->session(), &replacement);
        auto* pin = secondPage->findChild<QAction*>(QStringLiteral("tabPinAction"));
        QVERIFY(pin && secondPage->headerActionsMenu()->actions().contains(pin));
        QTRY_VERIFY(retainedThread.isNull());
        QVERIFY(firstPage);
        QCOMPARE(combined.tabs().count(), 3);

        // Retire a real session while the thread itself is the active surface.
        retainedNavigation->openThreadInTab("channel", retainedRoot);
        QTRY_VERIFY(navigation.findThreadForAccount(accountB, "channel", retainedRoot));
        retainedThread = navigation.findThreadForAccount(accountB, "channel", retainedRoot);
        window.releaseSessionViews(accountB, replacement, true);
        secondSession.reset();
        QVERIFY(retainedThread);
        QCOMPARE(navigation.findThreadForAccount(accountB, "channel", retainedRoot),
                 retainedThread.data());
        QVERIFY(!retainedThread->session());
    }

    void oneCentralSurfaceAdmitsTwoAccountsWithCollidingIds()
    {
        Server serverA;
        Server serverB;
        serverA.startupChannels = true;
        serverB.startupChannels = true;
        QVERIFY(serverA.listen(QHostAddress::LocalHost));
        QVERIFY(serverB.listen(QHostAddress::LocalHost));

        AccountManager accountManager;
        Account& accountA = AccountTestSession::createAccount(accountManager, QStringLiteral("a"));
        Account& accountB = AccountTestSession::createAccount(accountManager, QStringLiteral("b"));
        auto backendASession = AccountTestSession::create(accountA);
        Backend& backendA = *backendASession;
        auto backendBSession = AccountTestSession::create(accountB);
        Backend& backendB = *backendBSession;
        for (Backend* owner : {&backendA, &backendB}) {
            AccountTestSession::seedLoginUser(*owner, QJsonObject {{"id", "user"}, {"username", "tester"}});
        }
        backendA.networkSession().setHost(serverBaseUrl(serverA));
        backendB.networkSession().setHost(serverBaseUrl(serverB));
        MLOptions::instance()->setValue(sessionKey(serverBaseUrl(serverA)), QByteArray());

        QSystemTrayIcon tray;
        MainWindow window(nullptr, tray);
        window.setVisibleAccounts({"a", "b"}, {}, "recent");
        backendA.startAccountData();
        QVERIFY(AccountTestSession::present(window, accountA));
        window.selectPresentationBackend(&backendA);
        window.resize(1100, 700);
        window.show();
        auto* tree = window.findChild<ChannelTree*>("channelList");
        QVERIFY(tree);
        QTRY_VERIFY(backendA.getStorage().getChannelById("channel"));
        QTRY_VERIFY(accountA.conversations().teamState("team")
            && accountA.conversations().teamState("team")->category("dm"));

        // Simulate the account-owned startup snapshot without creating a
        // second MainWindow. The two storage objects intentionally share IDs.
        auto* teamB = backendB.getStorage().addTeam(
            QJsonObject {{"id", "team"}, {"name", "team"}, {"display_name", "Team B"}});
        QVERIFY(teamB);
        QVERIFY(backendB.getStorage().addGroupChannel(
            QJsonObject {{"id", "channel"}, {"type", "G"}, {"display_name", "Chat B"}}));
        QVERIFY(AccountTestSession::present(window, accountB));
        tree->addTeam(backendB, *teamB);
        accountB.conversations().retrieveCategories(*teamB);
        QTRY_VERIFY(accountB.conversations().teamState("team")
            && accountB.conversations().teamState("team")->category("dm"));
        tree->synchronizeAccountSidebar("b");

        auto& navA = accountA.navigation();
        auto& navB = accountB.navigation();
        auto& navigation = NavigationUiController::instance(window);
        ViewNavigationSession combined("combined");
        combined.setAllowedAccounts({"a", "b"});
        window.bindViewNavigation(&combined);
        navA.openChannelInTab("channel");
        QTRY_VERIFY(tree->getCurrentPage()
            && tree->getCurrentPage()->session() == &backendA);
        navB.openChannelInTab("channel");
        QTRY_VERIFY(tree->getCurrentPage()
            && tree->getCurrentPage()->session() == &backendB);
        auto* tabs = window.findChild<QTabBar*>("navigationTabs");
        QVERIFY(tabs);
        QCOMPARE(tabs->count(), 2);
        navA.openChannel("channel");
        QTRY_VERIFY(tree->getCurrentPage()
            && tree->getCurrentPage()->session() == &backendA);
        navB.openThreadInTab("channel", rootId(905));
        QTRY_VERIFY(navigation.findThreadForBackend(backendB, "channel", rootId(905)));
        QVERIFY(!navigation.findThreadForBackend(backendA, "channel", rootId(905)));
        QCOMPARE(window.backendOrNull(), &backendA);
        QTRY_COMPARE(combined.tabs().count(), 3);
        QVERIFY(combined.tabs().findDestination("channel", {}, "a") >= 0);
        QVERIFY(combined.tabs().findDestination("channel", {}, "b") >= 0);
        QCOMPARE(combined.currentLocation().accountId, QStringLiteral("b"));

        ViewNavigationSession onlyA("only-a");
        onlyA.setAllowedAccounts({"a"});
        window.bindViewNavigation(&onlyA);
        QCOMPARE(onlyA.tabs().count(), 0);
        navA.openChannel("channel");
        QTRY_COMPARE(onlyA.tabs().count(), 1);
        navB.openChannel("channel");
        QCoreApplication::processEvents();
        QCOMPARE(tree->getCurrentPage()->session(), &backendA);
        QCOMPARE(onlyA.tabs().count(), 1);
        window.bindViewNavigation(&combined);
        QTRY_COMPARE(tabs->count(), 3);
        QTRY_VERIFY(navigation.findThreadForBackend(backendB, "channel", rootId(905)));
        QCOMPARE(onlyA.tabs().count(), 1);
    }

    void detachedThreadsDoNotCrossAccountIdentity()
    {
        Server serverA;
        Server serverB;
        serverA.startupChannels = true;
        serverB.startupChannels = true;
        QVERIFY(serverA.listen(QHostAddress::LocalHost));
        QVERIFY(serverB.listen(QHostAddress::LocalHost));

        AccountManager accountManager;
        Account& accountA = AccountTestSession::createAccount(accountManager, QStringLiteral("a"));
        Account& accountB = AccountTestSession::createAccount(accountManager, QStringLiteral("b"));
        auto backendASession = AccountTestSession::create(accountA);
        Backend& backendA = *backendASession;
        auto backendBSession = AccountTestSession::create(accountB);
        Backend& backendB = *backendBSession;
        backendA.networkSession().setHost(serverBaseUrl(serverA));
        backendB.networkSession().setHost(serverBaseUrl(serverB));
        AccountTestSession::seedLoginUser(backendA, QJsonObject {{"id", "user"}, {"username", "tester-a"}});
        AccountTestSession::seedLoginUser(backendB, QJsonObject {{"id", "user"}, {"username", "tester-b"}});
        MLOptions::instance()->setValue(sessionKey(serverBaseUrl(serverA)), QByteArray());
        MLOptions::instance()->setValue(sessionKey(serverBaseUrl(serverB)), QByteArray());

        QSystemTrayIcon tray;
        ViewNavigationSession view("combined");
        view.setAllowedAccounts({"a", "b"});
        MainWindow window(nullptr, tray);
        window.resize(1100, 700);
        window.setVisibleAccounts({"a", "b"}, {}, "recent");
        window.bindViewNavigation(&view);
        backendA.startAccountData();
        backendB.startAccountData();
        QVERIFY(AccountTestSession::present(window, accountA));
        QVERIFY(AccountTestSession::present(window, accountB));
        window.selectPresentationBackend(&backendA);
        window.show();
        QTRY_VERIFY(backendA.getStorage().getChannelById(QStringLiteral("channel")));
        QTRY_VERIFY(backendB.getStorage().getChannelById(QStringLiteral("channel")));
        QTRY_VERIFY(accountA.conversations().teamState(QStringLiteral("team"))
            && accountA.conversations().teamState(QStringLiteral("team"))
                   ->category(QStringLiteral("dm")));
        QTRY_VERIFY(accountB.conversations().teamState(QStringLiteral("team"))
            && accountB.conversations().teamState(QStringLiteral("team"))
                   ->category(QStringLiteral("dm")));

        auto& navA = accountA.navigation();
        auto& navigation = NavigationUiController::instance(window);
        navA.openChannel(QStringLiteral("channel"));
        auto* channelsA = window.findChild<ChannelTree*>(
            QStringLiteral("channelList"));
        QVERIFY(channelsA);
        QTRY_VERIFY(channelsA->getCurrentPage()
            && channelsA->getCurrentPage()->getChannel().id
                   == QStringLiteral("channel"));

        navA.openThread(QStringLiteral("channel"), rootId(901));
        QTRY_VERIFY(navigation.findThreadForBackend(backendA, QStringLiteral("channel"), rootId(901)));
        QVERIFY(!navigation.findThreadForBackend(backendB, QStringLiteral("channel"), rootId(901)));

        navA.openThreadInTab(QStringLiteral("channel"), rootId(902));
        QTRY_VERIFY(navigation.findThreadForBackend(backendA, QStringLiteral("channel"), rootId(902)));
        QVERIFY(navigation.findThreadForBackend(backendA, QStringLiteral("channel"), rootId(902))
                    ->property("threadTabbed").toBool());
        QVERIFY(!navigation.findThreadForBackend(backendB, QStringLiteral("channel"), rootId(902)));

        window.selectPresentationBackend(&backendB);
        auto& navB = accountB.navigation();
        navB.openThreadInTab(QStringLiteral("channel"), rootId(903));
        QTRY_VERIFY(navigation.findThreadForBackend(backendB, QStringLiteral("channel"), rootId(903)));
        QVERIFY(!navigation.findThreadForBackend(backendA, QStringLiteral("channel"), rootId(903)));

        // A detached window is found by walking all top-level widgets, not
        // just the originating account's stacks. Remote IDs deliberately
        // collide in these two independent server fixtures.
        auto* channelA = backendA.getStorage().getChannelById("channel");
        QVERIFY(channelA);
        QScopedPointer<ChatArea> detached(new ChatArea(
            &accountA, *channelA, rootId(904), nullptr));
        detached->setProperty("threadDetached", true);
        navigation.presentThread(detached.data());
        QTRY_VERIFY(detached->isVisible());
        QCOMPARE(navigation.findThreadForBackend(backendA, QStringLiteral("channel"), rootId(904)),
                 detached.data());
        QVERIFY(!navigation.findThreadForBackend(backendB, QStringLiteral("channel"), rootId(904)));

        // A cached detached thread may exist without any transport. Looking
        // for another account's thread must not dereference a missing Backend.
        Account& offline = AccountTestSession::createAccount(accountManager, QStringLiteral("offline"));
        QVERIFY(offline.storage()->addUser(
            QJsonObject{{"id", "user"}, {"username", "cached"}}, true));
        auto* cached = offline.storage()->addGroupChannel(
            QJsonObject{{"id", "channel"}, {"type", "G"}});
        QVERIFY(cached);
        QScopedPointer<ChatArea> offlineThread(new ChatArea(
            &offline, *cached, rootId(905), nullptr));
        offlineThread->setProperty("threadDetached", true);
        offlineThread->show();
        QVERIFY(!offlineThread->session());
        QVERIFY(!navigation.findThreadForBackend(backendB, QStringLiteral("channel"), rootId(905)));
        QVERIFY(!navigation.findThreadForBackend(backendA, QStringLiteral("channel"), rootId(905)));

        navB.openThreadInTab(QStringLiteral("channel"), rootId(904));
        QTRY_VERIFY(navigation.findThreadForBackend(backendB, QStringLiteral("channel"), rootId(904)));
        auto* tab = navigation.findThreadForBackend(backendB, QStringLiteral("channel"), rootId(904));
        QVERIFY(tab != detached.data());
        QCOMPARE(tab->session(), &backendB);
        QVERIFY(detached->property("threadDetached").toBool());
        QCOMPARE(navigation.findThreadForBackend(backendA, QStringLiteral("channel"), rootId(904)),
                 detached.data());

        // A gap reconciliation can revoke a channel while its thread tab
        // and another detached thread are still materialized.
        QPointer<ChatArea> revokedTab(tab);
        auto* channelB = accountB.storage()->getChannelById("channel");
        QVERIFY(channelB);
        QPointer<ChatArea> revokedWindow(new ChatArea(&accountB, *channelB, rootId(906), nullptr));
        revokedWindow->setProperty("threadDetached", true);
        navigation.presentThread(revokedWindow);
        QVERIFY(revokedWindow);
        accountB.storage()->reconcileOwnChannels(QJsonArray{});
        QVERIFY(!accountB.storage()->getChannelById("channel"));
        QVERIFY(revokedTab.isNull());
        QVERIFY(revokedWindow.isNull());
        QVERIFY(detached);
        QCOMPARE(accountA.storage()->getChannelById("channel"), channelA);
    }

};

int main(int argc, char** argv)
{
    QTemporaryDir state;
    qputenv("XDG_CACHE_HOME", state.path().toUtf8());
    qputenv("XDG_CONFIG_HOME", state.path().toUtf8());
    qputenv("XDG_DATA_HOME", state.path().toUtf8());
    QApplication app(argc, argv);
    QCoreApplication::setOrganizationName(QStringLiteral("MatterLeastTest"));
    QCoreApplication::setApplicationName(QStringLiteral("thread-tabs-integration-test"));
    QStandardPaths::setTestModeEnabled(true);
    QLoggingCategory::setFilterRules(QStringLiteral("*.debug=false\n"));
    ThreadTabsIntegrationTest test;
    return QTest::qExec(&test, argc, argv);
}
#include "ThreadTabsIntegrationTest.moc"
