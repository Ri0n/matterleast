// SPDX-License-Identifier: MIT
// Standalone Linux integration workloads. Compiled against each measured revision.
#include <QtWidgets>
#include <QtNetwork>
#include <QtTest>
#include <algorithm>
#include <ctime>
#include "AccountTestSession.h"
#include "backend/PostCollectionPager.h"
#include "backend/types/BackendChannel.h"
#include "backend/types/BackendUser.h"
#include "channel-tree/ChannelTree.h"
#include "chat-area/ChatArea.h"
#include "chat-area/ChatLogWidget.h"
#include "graphics/AvatarImage.h"
#include "graphics/AvatarService.h"
#include "navigation/NavigationUiController.h"

using namespace Mattermost;
namespace
{
void check(bool ok, const char* message)
{
    if (!ok)
        qFatal("%s", message);
}

void flushUi()
{
    QCoreApplication::processEvents();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
}

template <class F> void until(F ready, const char* message)
{
    QElapsedTimer timer;
    timer.start();
    while (!ready() && timer.elapsed() < 30000)
        QTest::qWait(5);
    check(ready(), message);
}

double elapsed(const QElapsedTimer& timer) { return timer.nsecsElapsed() / 1e6; }

int memory(const QString& field = "VmRSS")
{
    QFile status("/proc/self/status");
    check(status.open(QIODevice::ReadOnly), "Cannot read process memory");
    const auto value = QRegularExpression(field + QStringLiteral(":\\s+(\\d+)"))
                           .match(QString::fromLatin1(status.readAll()))
                           .captured(1)
                           .toInt();
    check(value > 0, "Missing process metric");
    return value;
}

QString postId(int i) { return QString("post%1").arg(i, 22, 10, QLatin1Char('0')); }
QJsonObject post(int i)
{
    const auto time = 1000000000000LL + i * 1000;
    const QStringList messages = {"Line %1",
                                  "**Heading** %1\n\nBody :smile:", "- Item %1\n- Another item",
                                  "> Quote %1\n\nReply", "Inline `code` %1"};
    QJsonObject row{{"id", postId(i)},   {"channel_id", "channel"},
                    {"user_id", "user"}, {"message", messages.at(i % 5).arg(i)},
                    {"create_at", time}, {"update_at", time}};
    if (i == 0) {
        row.insert("reply_count", 1);
        row.insert("last_reply_at", time + 1000);
    }
    return row;
}

class Server final : public QTcpServer
{
  public:
    int requests = 0, searches = 0, images = 0, threads = 0, histories = 0;
    Server()
    {
        check(listen(QHostAddress::LocalHost), "Cannot start fixture");
        connect(this, &QTcpServer::newConnection, this, [this] {
            while (auto* s = nextPendingConnection()) {
                connect(s, &QTcpSocket::disconnected, s, &QObject::deleteLater);
                connect(s, &QTcpSocket::readyRead, s, [this, s] {
                    const QByteArray data = s->property("bytes").toByteArray() + s->readAll();
                    s->setProperty("bytes", data);
                    auto end = data.indexOf("\r\n\r\n");
                    if (end < 0 || s->property("done").toBool())
                        return;
                    const auto length = QRegularExpression("content-length: *([0-9]+)")
                                            .match(QString::fromLatin1(data.left(end).toLower()))
                                            .captured(1)
                                            .toInt();
                    if (data.size() < end + 4 + length)
                        return;
                    s->setProperty("done", true);
                    ++requests;
                    const auto path = QUrl(QString::fromUtf8(data.split(' ').value(1))).path();
                    QByteArray body = "[]", type = "application/json";
                    if (path.endsWith("/image")) {
                        // The window can request the login avatar during startup.
                        const auto user = path.section('/', -2, -2);
                        if (user.startsWith("peer"))
                            ++images;
                        QImage image(48, 48, QImage::Format_RGB32);
                        image.fill(QColor::fromRgb(0x336600 + user.mid(4).toInt()));
                        QBuffer buffer(&body);
                        buffer.open(QIODevice::WriteOnly);
                        check(image.save(&buffer, "PNG"), "PNG encoder unavailable");
                        type = "image/png";
                    } else if (path.endsWith("/posts/search") || path.endsWith("/thread") ||
                               path.endsWith("/posts")) {
                        QJsonObject posts;
                        QJsonArray order;
                        const bool search = path.endsWith("/posts/search");
                        const bool thread = path.endsWith("/thread");
                        if (search)
                            ++searches;
                        if (thread)
                            ++threads;
                        if (!thread && !search)
                            ++histories;
                        for (int j = 0; j < (search ? 10 : thread ? 2 : 0); ++j) {
                            const int i = search ? searches * 10 + j : j;
                            auto row = post(i);
                            if (thread && j)
                                row.insert("root_id", postId(0));
                            posts.insert(postId(i), row);
                            order.append(postId(i));
                        }
                        body = QJsonDocument(QJsonObject{{"posts", posts},
                                                         {"order", order},
                                                         {"prev_post_id", ""},
                                                         {"next_post_id", ""},
                                                         {"has_next", false}})
                                   .toJson(QJsonDocument::Compact);
                    }
                    s->write("HTTP/1.1 200 OK\r\nContent-Type: " + type +
                             "\r\nCache-Control: no-store\r\nConnection: close\r\nContent-Length: " +
                             QByteArray::number(body.size()) + "\r\n\r\n" + body);
                    s->disconnectFromHost();
                });
            }
        });
    }
};

class Events final : public QObject
{
  public:
    int paints = 0, timers = 0;
    bool eventFilter(QObject*, QEvent* event) override
    {
        paints += event->type() == QEvent::Paint;
        timers += event->type() == QEvent::Timer;
        return false;
    }
};

void timeline(BackendChannel& channel, NavigationUiController& nav, Account& account, MainWindow& window,
              bool scroll, bool history, QJsonObject& out)
{
    const int size = channel.total_msg_count_root;
    QElapsedTimer timer;
    timer.start();
    QStringList ids;
    {
        QJsonArray order;
        QJsonObject rows;
        for (int i = size; i > 0; --i) {
            order.append(postId(i));
            auto row = post(i);
            if (history && i % 6 == 0)
                row["message"] = QStringLiteral("A longer paragraph for wrapping. ").repeated(20);
            rows.insert(postId(i), row);
            ids.prepend(postId(i));
        }
        channel.mergePostContext(order, rows, false);
    }
    check(int(channel.posts.size()) == size, "Incomplete channel seed");
    out["seed_ms"] = elapsed(timer);
    timer.restart();
    nav.openInTab(account, "channel", {}, postId(size), ids, true, true);
    auto* tree = window.findChild<ChannelTree*>("channelList");
    check(tree, "No channel tree");
    auto log = [&]() -> ChatLogWidget* {
        auto* page = tree->getCurrentPage();
        return page ? page->chatLog() : nullptr;
    };
    until([&] { return log() && log()->itemCount() >= size && log()->materializedCount() > 0; },
          "Timeline did not populate");
    auto* list = log();
    list->viewport()->repaint();
    out["open_ms"] = elapsed(timer);
    out["rows"] = list->itemCount();
    int peak = list->materializedCount();
    if (scroll) {
        QVector<double> times;
        int created = 0;
        list->setSmoothScrollingEnabled(false);
        if (history) {
            const int budget = qEnvironmentVariableIntValue("CHAT_BUDGET");
            if (budget > 0)
                list->setMaterializationLimit(budget);
            else if (budget == -1)
                list->setViewportResidencyEnabled(true);
            out["budget"] = list->materializationLimit();
            QTest::qWait(1650); // Let initial resize settle before measuring residency.
        }
        const auto cpu = std::clock();
        auto step = [&](int i) {
            timer.restart();
            list->scrollToIndex(i, LongListWidget::Alignment::Top);
            flushUi();
            list->viewport()->repaint();
            const auto ms = elapsed(timer);
            peak = qMax(peak, list->materializedCount());
            for (int row : list->materializedIndices()) {
                auto* widget = list->itemWidget(row);
                if (widget && !widget->property("perfSeen").toBool()) {
                    widget->setProperty("perfSeen", true);
                    ++created;
                }
            }
            return ms;
        };
        QElapsedTimer phase;
        phase.start();
        for (int i = 0; i < size; i += 10)
            times.append(step(i));
        if (history) {
            out["walk_ms"] = elapsed(phase);
            out["walk_rss_KiB"] = memory();
        }
        std::sort(times.begin(), times.end());
        check(created > 100, "Scroll did not traverse the list");
        out["step_p50_ms"] = times.at(49);
        out["step_p95_ms"] = times.at(94);
        out["distinct_widgets"] = created;
        if (history) {
            const int before = created;
            QVector<double> reversals;
            int mostNew = 0;
            auto revisit = [&](int row) {
                const int previous = created;
                reversals.append(step(row));
                mostNew = qMax(mostNew, created - previous);
            };
            phase.restart();
            for (int n = 0; n < 3; ++n) {
                for (int i = size - 20; i >= size - 100; i -= 10)
                    revisit(i);
                for (int i = size - 90; i < size; i += 10)
                    revisit(i);
            }
            out["backtrack_ms"] = elapsed(phase);
            std::sort(reversals.begin(), reversals.end());
            out["backtrack_steps"] = int(reversals.size());
            out["backtrack_step_p95_ms"] = reversals.at((95 * reversals.size() - 1) / 100);
            out["backtrack_step_max_ms"] = reversals.last();
            out["backtrack_max_new_per_step"] = mostNew;
            out["backtrack_new_widgets"] = created - before;
            out["resident_rows"] = list->materializedCount();
            auto* source = list->source();
            check(source, "No source to reattach");
            const auto height = list->contentHeight();
            phase.restart();
            for (int n = 0; n < 8; ++n) {
                list->setSource(nullptr);
                list->setSource(source);
                if (!n)
                    out["height_change_px"] = double(qAbs(list->contentHeight() - height));
                step(n % 2 ? size - 10 : size / 2);
                check(list->materializedCount() > 0, "Empty reattached timeline");
            }
            out["reattach_ms"] = elapsed(phase);
            out["reattach_rss_KiB"] = memory();
            phase.restart();
            for (int i = 0; i < 20; ++i) {
                window.resize(i % 2 ? 1120 : 860, 800);
                flushUi();
                list->viewport()->repaint();
            }
            out["resize_ms"] = elapsed(phase);
            out["cpu_ms"] = 1000.0 * (std::clock() - cpu) / CLOCKS_PER_SEC;
            QTest::qWait(1650);
            flushUi();
            out["settled_rows"] = list->materializedCount();
        }
    }
    out["peak_materialized"] = peak;
    check(peak > 0 && peak <= list->materializationLimit() && peak < size / 2, "Virtualization lost");
}

void avatars(SingleAccountTestSession& session, Server& server, QJsonObject& out)
{
    auto* service = AvatarService::forAccount(session.account);
    check(service, "Missing avatar service");
    QVector<BackendUser*> users;
    // Each fixture PNG is unique. Observe decoded pixmap identity on delivery
    // and reuse, without keeping strong references to the pixmaps.
    QSet<qint64> keys;
    QObject observer;
    for (int i = 0; i < 500; ++i) {
        const QString id = QString("peer%1").arg(i);
        auto* user = session.backend.getStorage().addUser(
            {{"id", id}, {"username", id}, {"last_picture_update", 1}});
        check(user, "Missing user");
        users.append(user);
        QObject::connect(user, &BackendUser::onAvatarChanged, &observer, [user, &keys] {
            const auto pixmap = avatarPixmap(user->avatar);
            check(!pixmap.isNull(), "Missing initial decoded avatar");
            keys.insert(pixmap.cacheKey());
        });
        service->ensureAvatar(*user);
    }
    until(
        [&] {
            return std::all_of(users.cbegin(), users.cend(),
                               [](auto* u) { return !u->avatar.isNull(); });
        },
        "Avatar loading failed");
    const int first = server.images;
    for (int pass = 0; pass < 2; ++pass) {
        for (auto* user : users) {
            service->ensureAvatar(*user);
            const auto pixmap = avatarPixmap(user->avatar);
            check(!pixmap.isNull(), "Missing decoded avatar");
            keys.insert(pixmap.cacheKey());
        }
        flushUi();
    }
    QTest::qWait(100);
    out["encoded_KiB"] = service->residentEncodedBytes() / 1024.0;
    check(keys.size() >= 500, "Avatar fixtures were not distinct");
    out["decoded_pixmaps"] = int(keys.size());
    out["image_requests"] = server.images;
    if (first != 500 || server.images != first)
        qFatal("Expected 500 peer images, saw %d on load and %d after reuse", first, server.images);
    check(service->residentEncodedBytes() <= AvatarService::DefaultEncodedByteBudget, "Avatar budget exceeded");
}

void search(Account& account, Server& server, QJsonObject& out)
{
    PostCollectionPager pager(account);
    pager.sessionChanged(true);
    int count = 0;
    QEventLoop completion;
    QTimer timeout;
    timeout.setSingleShot(true);
    QObject::connect(&timeout, &QTimer::timeout, &completion, &QEventLoop::quit);
    QObject::connect(&pager, &PostCollectionPager::changed, &completion, [&] {
        if (!pager.loading())
            completion.quit();
    });
    QObject::connect(&pager, &PostCollectionPager::pageReady,
                     [&](const QVector<QJsonObject>& page) { count += int(page.size()); });
    QElapsedTimer timer;
    timer.start();
    for (int i = 1; i <= 100; ++i) {
        pager.reset();
        pager.loadNext(PostCollectionPager::Kind::Search, {}, QString("term%1").arg(i));
        // Quit on completion. Fixed polling sleeps can dominate loopback queries.
        if (pager.loading()) {
            timeout.start(30000);
            completion.exec();
            timeout.stop();
        }
        check(!pager.loading(), "Search timed out");
        check(count == 10 * i, "Search results missing");
    }
    out["queries_ms"] = elapsed(timer);
    pager.reset();
    flushUi();
    out["results"] = count;
    out["search_requests"] = server.searches;
    check(server.searches == 100, "Unexpected search traffic");
}

void tabs(SingleAccountTestSession& session, BackendChannel& channel, NavigationUiController& nav,
          MainWindow& window, Server& server, bool idle, QJsonObject& out)
{
    const int count = idle ? 30 : 10;
    auto& account = session.account;
    for (int i = 0; i < count; ++i) {
        const auto id = QString("group%1").arg(i);
        check(session.backend.getStorage().addGroupChannel({{"id", id}, {"type", "G"}, {"name", id}}),
              "Missing group");
        nav.openInTab(account, id, {}, {}, {}, false, false);
        QTest::qWait(25);
    }
    auto* bar = window.findChild<QTabBar*>("navigationTabs");
    check(bar && bar->count() >= count, "Missing channel tabs");
    QTest::qWait(500);
    flushUi();
    if (idle) {
        Events events;
        qApp->installEventFilter(&events);
        const int before = server.requests;
        const auto start = std::clock();
        QEventLoop loop;
        QTimer::singleShot(10000, Qt::PreciseTimer, &loop, &QEventLoop::quit);
        loop.exec();
        qApp->removeEventFilter(&events);
        out["idle_cpu_ms"] = 1000.0 * (std::clock() - start) / CLOCKS_PER_SEC;
        out["paints"] = events.paints;
        out["timers"] = events.timers;
        out["idle_requests"] = server.requests - before;
        return;
    }
    channel.addPost(post(0));
    const auto tabs = bar->count();
    const int initial = QApplication::allWidgets().size();
    const int rss = memory();
    for (int i = 0; i < 500; ++i) {
        check(nav.activateExistingTab(account, QString("group%1").arg(i % count), {}, true),
              "Failed to switch channel");
        flushUi();
        if (i % 10 == 9) {
            nav.openInTab(account, "channel", postId(0), {}, {}, false, false);
            QPointer<ChatArea> thread = nav.findThreadForAccount(account, "channel", postId(0));
            check(thread && bar->count() == tabs + 1, "Missing thread tab");
            until([&] { return channel.postIdToPost.contains(postId(1)); }, "Thread reply did not load");
            QTest::qWait(10);
            emit bar->tabCloseRequested(bar->currentIndex());
            until(
                [&] {
                    flushUi();
                    return !thread && bar->count() == tabs;
                },
                "Thread survived closure");
        }
    }
    QTest::qWait(100);
    flushUi();
    out["widget_growth"] = int(QApplication::allWidgets().size()) - initial;
    out["rss_growth_KiB"] = memory() - rss;
    out["switches"] = 500;
    out["closed_threads"] = 50;
}
} // namespace

int main(int argc, char** argv)
{
    QApplication app(argc, argv);
    check(argc == 2, "Expected scenario");
    const QString scenario = app.arguments().at(1);
    app.setOrganizationName("Synthetic");
    app.setApplicationName("DesktopScenarios");
    QLoggingCategory::setFilterRules("*.debug=false");
    QThreadPool::globalInstance()->setMaxThreadCount(2);
    Server server;
    SingleAccountTestSession session("fixture");
    auto& backend = session.backend;
    backend.networkSession().setHost(QString("http://127.0.0.1:%1/").arg(server.serverPort()));
    AccountTestSession::seedLoginUser(backend, {{"id", "user"}, {"username", "user"}});
    const bool history = scenario == "history";
    const bool scroll = history || scenario == "scroll";
    const int rows = scenario == "large" ? 10000 : scroll ? 1000 : 0;
    auto* channel = backend.getStorage().addGroupChannel(
        {{"id", "channel"}, {"type", "G"}, {"total_msg_count", rows}, {"total_msg_count_root", rows}});
    check(channel, "Missing channel");
    QSystemTrayIcon tray;
    MainWindow window(nullptr, tray);
    window.setVisibleAccounts({session.account.id()}, {}, "recent");
    check(AccountTestSession::present(window, session.account), "No presentation");
    window.selectPresentationBackend(&backend);
    window.resize(1120, 800);
    window.show();
    auto& nav = NavigationUiController::instance(window);
    nav.restoreSession();
    QTest::qWait(150);
    flushUi();
    QJsonObject out;
    const int initial = memory();
    QElapsedTimer timer;
    timer.start();
    if (scenario == "large" || scroll)
        timeline(*channel, nav, session.account, window, scroll, history, out);
    else if (scenario == "avatars")
        avatars(session, server, out);
    else if (scenario == "search")
        search(session.account, server, out);
    else if (scenario == "idle" || scenario == "stress")
        tabs(session, *channel, nav, window, server, scenario == "idle", out);
    else
        qFatal("Unknown scenario");
    QTest::qWait(100);
    flushUi();
    out["elapsed_ms"] = elapsed(timer);
    out["http"] = server.requests;
    out["history_requests"] = server.histories;
    out["thread_requests"] = server.threads;
    out["widgets"] = int(QApplication::allWidgets().size());
    out["rss_KiB"] = memory();
    out["delta_KiB"] = memory() - initial;
    out["peak_KiB"] = memory("VmHWM");
    printf("RESULT %s\n", QJsonDocument(out).toJson(QJsonDocument::Compact).constData());
}
