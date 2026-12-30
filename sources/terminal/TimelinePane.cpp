// SPDX-License-Identifier: MIT
#include "TimelinePane.h"
#include "backend/Account.h"
#include "backend/AccountManager.h"
#include "backend/Backend.h"
#include "backend/PostRepository.h"
#include "backend/Storage.h"
#include "backend/UserProfileService.h"
#include "backend/types/BackendChannel.h"
#include "backend/types/BackendPost.h"
#include "backend/types/BackendUser.h"
#include "chat-area/OutboxPostSource.h"
#include <QSet>
#include <QRegularExpression>
#include <algorithm>
#include <utility>

namespace Mattermost {
void TimelinePane::formatBody(Terminal& tty, Layout& result, const QString& message, int width) const
{
    using Style = Terminal::Style;
    static const QRegularExpression inlineText(QStringLiteral(
        R"ml(https?://[^\s<>]+|`[^`\n]+`|\*\*[^*\n]+\*\*|@[\p{L}\p{N}_.-]+)ml"));
    bool code = false;
    for (auto paragraph : message.split('\n')) {
        const bool fence = paragraph.startsWith("```");
        const bool quote = !code && paragraph.startsWith('>');
        const bool title = !code && paragraph.startsWith('#') && paragraph.left(7).contains(' ');
        if (quote) paragraph.replace(0, 1, QStringLiteral("│"));
        if (code) paragraph.replace('\t', QStringLiteral("    "));
        const auto style = code || fence ? Style::AuthorThree : quote ? Style::Muted :
            title ? Style::Warning : Style::Normal;
        if (fence) code = !code;
        const bool plain = !code && !fence;
        const auto parts = tty.wrap(paragraph, width, plain);
        auto matches = inlineText.globalMatch(paragraph);
        auto match = plain && matches.hasNext() ? matches.next() : QRegularExpressionMatch{};
        int offset = 0;
        for (const auto& part : parts) {
            const int line = result.lines.size();
            result.lines.append(part);
            result.styles.insert(line, style);
            int column = 0, used = 0;
            while (match.hasMatch() && match.capturedStart() < offset + part.size()) {
                const int begin = qMax(0, int(match.capturedStart()) - offset);
                const int end = qMin(int(part.size()), int(match.capturedEnd()) - offset);
                const auto token = part.mid(begin, end - begin);
                column += tty.cells(part.mid(used, begin - used));
                const int cells = tty.cells(token);
                const auto value = match.captured();
                const bool link = value.startsWith("http");
                const auto ink = link ? Style::AuthorOne : value.startsWith('@') ? Style::Warning :
                    value.startsWith('`') ? Style::AuthorThree : Style::Accent;
                result.tokens.insert(line, Token{line, column, cells, ink, token,
                    link ? Hit{Hit::Url, value} : Hit{}});
                used = end;
                column += cells;
                if (match.capturedEnd() > offset + part.size()) break;
                match = matches.hasNext() ? matches.next() : QRegularExpressionMatch{};
            }
            offset += part.size();
        }
    }
}

TimelinePane::Layout TimelinePane::formatPost(Terminal& tty, const QVariantMap& post,
                                              int width, const QString& revision) const
{
    using Style = Terminal::Style;
    Layout result;
    result.width = width;
    result.revision = revision;
    result.time = post.value("timestamp").toString();
    result.author = post.value("author").toString();
    if (post.value("edited").toBool()) result.author += QObject::tr(" (edited)");
    const bool outgoing = post.value("outgoing").toBool();
    if (!outgoing) {
        static constexpr Style colors[] = {Style::AuthorOne, Style::AuthorTwo, Style::AuthorThree, Style::AuthorFour};
        unsigned hash = 0;
        for (const auto ch : post.value("authorId").toString()) hash = hash * 31 + ch.unicode();
        result.color = colors[hash % 4];
    }
    auto& lines = result.lines;
    if (post.value("unreadBoundary").toBool()) {
        lines.append(QStringLiteral("── ") + tr("Unread") + " " + QString(width, QChar(0x2500)));
        result.header = 1;
    }
    const auto quote = post.value("quote").toMap();
    const auto message = post.value("message").toString();
    const bool simple = quote.isEmpty() && !message.contains('\n') && !message.startsWith('>')
        && !message.startsWith("```") && message.size() <= 2 * width;
    const int timeCells = tty.cells(result.time);
    const int authorCells = tty.cells(result.author);
    result.geometry = PostGeometry::measure(width, tty.bubbleTheme(), timeCells, authorCells,
        simple && !tty.bubbleTheme() ? tty.cells(message) : 0);
    if (!result.geometry.inlineStart) lines.append(QString());
    width = result.geometry.columns;
    result.body = lines.size();
    if (!quote.isEmpty()) {
        const auto quoted = tty.wrap(quote.value("text").toString(), width - 2);
        for (const auto& line : quoted) lines.append("│ " + line);
    }
    if (!message.isEmpty()) formatBody(tty, result, message, width);
    for (const auto* group : {"media", "attachments"}) {
        const auto files = post.value(group).toList();
        for (const auto& file : files) {
            const auto data = file.toMap();
            const auto number = data.value("fileNumber").toString();
            const auto title = "+ " + number + " " + data.value("name").toString();
            const int line = lines.size();
            result.tokens.insert(line, Token{line, 0, qMin(width, tty.cells(title)), Style::Accent, title, {Hit::File, number}});
            lines.append(title);
        }
    }
    if (lines.size() == result.body) lines.append(post.isEmpty() ? QStringLiteral("...") : QString());
    result.footer = lines.size();
    int position = 0;
    auto footer = [&](const QString& text, Hit hit) {
        const int cells = tty.cells(text);
        if (!position || position + cells > width) {
            lines.append(QString());
            position = 0;
        }
        const int line = lines.size() - 1;
        result.tokens.insert(line, Token{line, position, qMin(width, cells), Style::Section, text, hit});
        position += cells + 2;
    };
    const auto reactions = post.value("reactions").toList();
    for (const auto& value : reactions) {
        const auto item = value.toMap();
        const auto name = item.value("name").toString();
        footer(":" + name + ": " + item.value("count").toString(), {Hit::Reaction, name});
    }
    const int replies = post.value("replyCount").toInt();
    if (address.rootId.isEmpty() && post.value("threadAvailable").toBool() && replies > 0)
        footer("↳ " + QObject::tr("Replies %1").arg(replies), {Hit::Replies, {}});
    const auto progress = post.value("uploadProgress").toMap();
    for (auto it = progress.cbegin(); it != progress.cend(); ++it)
        if (it.value().toInt() >= 0) footer("↑ " + QString::number(it.value().toInt()) + "%", {});
    if (!post.value("delivery").toString().isEmpty()) footer(post.value("delivery").toString(), {});
    if (result.geometry.bubble) {
        // Footer lines store their contents in tokens. The unread divider
        // belongs to the pane and must not affect the size of this bubble.
        int used = 0;
        for (int i = result.body; i < result.footer && used < width; ++i)
            used = qMax(used, tty.cells(lines.at(i)));
        for (const auto& token : std::as_const(result.tokens))
            if (token.line >= result.footer) used = qMax(used, token.x + token.width);
        result.geometry.fitBubble(result.width, outgoing, timeCells, authorCells, used);
        lines.append(QString());
    }
    return result;
}

bool TimelinePane::bind(AccountManager& manager, Account& owner, BackendChannel& channel, const Location& target, QSize size)
{
    account = &owner;
    animation.setTimerType(Qt::PreciseTimer);
    animation.setInterval(16);
    connect(&animation, &QTimer::timeout, this, &TimelinePane::advanceMotion);
    address = target;
    viewport = size;
    model.setEstimatedItemHeight(3);
    model.setViewport(0, size.height(), size.width());
    auto* source = owner.createPostSource(channel, target.rootId, model);
    if (!source) return false;
    const auto* user = owner.storage()->loginUser;
    model.setSource(source, &owner.posts(), user ? user->id : QString(), owner.storage());
    reads.bind(owner, channel, model, target.rootId, [this, &owner, &manager, &channel] {
        return presented && owner.state() == AccountConnectionState::Connected && owner.backend()
            && !manager.isRetiring(owner.backend()) && owner.storage() && !channel.delete_at
            && owner.storage()->getChannelById(address.channelId) == &channel
            && !owner.storage()->channelMembershipUnconfirmed(address.channelId);
    });
    if (auto* backend = owner.backend()) {
        model.bindReadReceipts(&backend->readReceipts());
        using State = WebSocketConnector::ConnectionState;
        connect(backend, &Backend::onWebSocketConnectionStateChanged, this,
                [this, previous = backend->webSocketConnectionState()](State state) mutable {
            // A frame authorized before a stream interruption cannot acknowledge replayed posts.
            if (previous == State::Connected && state != State::Connected) cancelRead(true);
            previous = state;
            emit changed();
        });
        connect(&UserProfileService::instance(*backend), &UserProfileService::profileResolved,
                this, [this, backend](const QString& id) {
            if (account && account->backend() == backend && visibleAuthors.contains(id))
                model.contentChanged();
        }, Qt::QueuedConnection);
    }
    auto* live = source->authoritativeSource();
    connect(live, &AbstractPostSource::typingChanged, this, &TimelinePane::changed);
    live->setTypingRequested(true);
    retryLayout.setSingleShot(true);
    connect(&retryLayout, &QTimer::timeout, this, &TimelinePane::changed);
    connect(this, &TimelinePane::changed, this, [this] { if (staged) cancelRead(); });
    connect(&owner, &Account::stateChanged, this, [this] { cancelRead(true); reads.reset(); });
    connect(&owner, &Account::sessionChanged, this, [this] { cancelRead(true); reads.reset(); });
    if (target.viewportAnchor) {
        model.resolveBookmark(channel, *target.viewportAnchor, 10, [] { return true; }, [this] {
            restoreFailed = true;
            emit changed();
        });
    }
    else if (model.unreadCount()) initialUnread = true;
    else model.jumpToEnd();

    connect(&model, &TimelineModel::dataChanged, this, &TimelinePane::changed);
    connect(&model, &TimelineModel::rowsInserted, this, &TimelinePane::changed);
    connect(&model, &TimelineModel::rowsRemoved, this, &TimelinePane::changed);
    connect(&model, &TimelineModel::rowsMoved, this, &TimelinePane::changed);
    connect(&model, &TimelineModel::modelReset, this, &TimelinePane::changed);
    connect(&model, &TimelineModel::extentChanged, this, &TimelinePane::changed);
    connect(&model, &TimelineModel::viewportOffsetChanged, this, &TimelinePane::changed);
    connect(&model, &TimelineModel::residentMeasurementChanged, this, &TimelinePane::changed);
    connect(&channel, &BackendChannel::onPostEdited, &model, &TimelineModel::contentChanged);
    connect(&channel, &BackendChannel::onPostDeleted, &model, &TimelineModel::contentChanged);
    connect(&channel, &BackendChannel::onPostReactionUpdated, &model, &TimelineModel::contentChanged);
    connect(&channel, &BackendChannel::onThreadSummaryChanged, &model, &TimelineModel::contentChanged);
    connect(&channel, &BackendChannel::onLeave, this, &TimelinePane::invalidated);
    connect(&channel, &QObject::destroyed, this, &TimelinePane::invalidated);
    connect(&owner, &Account::retainedDataClearing, this, &TimelinePane::invalidated);
    if (auto* outbox = qobject_cast<OutboxPostSource*>(source))
        connect(outbox, &OutboxPostSource::pendingPromoted, this,
                [this](int, const QString& old, const QString& id) {
                    if (!cursor.isEmpty() && cursor == old) cursor = id;
                });
    return true;
}

void TimelinePane::setActive(bool active)
{
    presented = active;
    if (!active) cancelRead(true);
    if (model.source()) {
        model.source()->authoritativeSource()->setRecoveryDemand(active);
        model.source()->authoritativeSource()->setTypingRequested(active);
    }
}

QString TimelinePane::typing() const
{
    return model.source() ? model.source()->authoritativeSource()->typingUsers().join(", ") : QString();
}

quint64 TimelinePane::rewind(const QString& id, bool failed)
{
    cancelRead(true);
    reads.reset();
    model.resetReadObservation(failed ? QString() : id, false, failed);
    reads.refresh();
    return ++readGeneration;
}

void TimelinePane::rewindFailed(const QString& id, quint64 request)
{
    if (request == readGeneration) rewind(id, true);
}

void TimelinePane::cancelRead(bool pause)
{
    deadline = QDeadlineTimer();
    staged = 0;
    knownTail.clear();
    retryLayout.stop();
    if (pause) {
        stopMotion();
        reads.pause();
    }
}

void TimelinePane::requestRead()
{
    cancelRead();
    if (!reads.enabled()) return;
    ++readGeneration;
    deadline = QDeadlineTimer(2000);
    auto* source = model.source();
    const int last = source->authoritativeItemCount() - 1;
    if (last >= 0) knownTail = source->postIdAt(last);
}

void TimelinePane::stageRead(quint64 ticket)
{
    // A replaced frame consumes the intent. Never pass it on to newer rows.
    if (staged || deadline.hasExpired() || !reads.enabled()) return cancelRead();
    // Cold positions can materialize, but an already known tail must not
    // hand its permission to a live append while we wait for measurements.
    auto* source = model.source();
    const int last = source->authoritativeItemCount() - 1;
    if (!knownTail.isEmpty() && (last < 0 || source->postIdAt(last) != knownTail)) return cancelRead();
    if (animation.isActive()) return;
    if (visible.isEmpty() || initialUnread || !model.visibleLayoutReady()) {
        if (!retryLayout.isActive()) retryLayout.start(40);
        return;
    }
    retryLayout.stop();
    staged = ticket;
}

void TimelinePane::frameWritten(quint64 ticket, bool current)
{
    if (!staged || staged != ticket) return;
    const bool valid = current && !deadline.hasExpired() && reads.enabled() && model.visibleLayoutReady();
    cancelRead();
    if (valid) model.observeVisibleEdges(true);
}

TimelinePane::Location TimelinePane::bookmark() const
{
    auto result = address;
    result.viewportAnchor = model.pendingViewportBookmark();
    if (!result.viewportAnchor) result.viewportAnchor = model.viewportBookmark();
    result.postId.clear();
    if (result.viewportAnchor) result.postId = result.viewportAnchor->postId;
    return result;
}

QVector<QPair<QString, int>> TimelinePane::visibleRoots() const
{
    QVector<QPair<QString, int>> roots;
    if (!address.rootId.isEmpty() || !model.source()) return roots;
    for (const auto& row : visible) {
        const int i = model.source()->indexOfPost(row.key);
        if (i < 0 || !model.source()->isAuthoritativeRow(i)) continue;
        const auto* post = model.source()->postAt(i);
        if (post && !post->hidden && !post->isDeleted && post->root_id.isEmpty())
            roots.append(qMakePair(row.key, 2 + qMax(0, row.top)));
    }
    return roots;
}

bool TimelinePane::selectRoot(const QString& key)
{
    for (const auto& root : visibleRoots())
        if (root.first == key) {
            stopMotion();
            cursor = key;
            return true;
        }
    return false;
}

QString TimelinePane::selectedRoot() const
{
    if (!address.rootId.isEmpty() || cursor.isEmpty() || !model.source()) return {};
    const int i = model.source()->indexOfPost(cursor);
    if (i < 0 || !model.source()->isAuthoritativeRow(i)) return {};
    const auto* post = model.source()->postAt(i);
    return post && !post->hidden && !post->isDeleted && post->root_id.isEmpty()
        && post->channel_id == address.channelId ? post->id : QString();
}

void TimelinePane::paint(Terminal& tty, Terminal::Frame& frame, int x, int width, int height)
{
    origin = x;
    if (viewport != QSize(width, height)) {
        stopMotion();
        viewport = QSize(width, height);
        model.setViewport(model.viewportOffset(), height, width);
    }
    if (restoreFailed && model.restoringViewport()) {
        cursor.clear();
        visible.clear();
        frame.append({x, 2, width, tr("Position unavailable. End to resume"), Terminal::Style::Warning});
        return;
    }
    if (initialUnread && model.rowCount()) jumpToUnread();
    visible.clear();
    QSet<QString> authors;
    QSet<QString> keep;
    for (int i = 0; i < model.rowCount(); ++i) {
        const auto row = model.index(i);
        const auto key = row.data(TimelineModel::KeyRole).toString();
        const auto rev = row.data(TimelineModel::RevisionRole).toString();
        const int y = qRound(row.data(TimelineModel::TopRole).toReal() - model.viewportOffset());
        keep.insert(key);
        auto& layout = cache[key];
        if (layout.revision != rev || layout.width != width || layout.geometry.bubble != tty.bubbleTheme()) {
            layout = formatPost(tty, row.data(TimelineModel::PayloadRole).toMap(), width, rev);
            model.queueMeasurement(key, rev, layout.lines.size(), width);
        }
        const int bottom = y + int(layout.lines.size());
        if (bottom > 0 && y < height) {
            visible.append(Visible{key, y, bottom});
            const auto id = row.data(TimelineModel::PayloadRole).toMap().value("authorId").toString();
            if (!id.isEmpty()) authors.insert(id);
        }
    }
    if (account && account->backend()) {
        auto& profiles = UserProfileService::instance(*account->backend());
        for (const auto& id : std::as_const(authors))
            if (!visibleAuthors.contains(id)) profiles.ensureUser(id);
        visibleAuthors = authors;
    }
    for (auto it = cache.begin(); it != cache.end();)
        if (!keep.contains(it.key())) it = cache.erase(it); else ++it;
    // Painting can retire an off-screen selection, but never creates one.
    if (!cursor.isEmpty() && !animation.isActive()
        && std::none_of(visible.cbegin(), visible.cend(), [this](const Visible& v) { return v.key == cursor; }))
        cursor.clear();
    if (visible.isEmpty()) {
        frame.append({x, 2, width, tr("No messages in view"), Terminal::Style::Accent});
        return;
    }
    for (const auto& v : std::as_const(visible)) {
        using Style = Terminal::Style;
        const auto& layout = cache[v.key];
        const auto& lines = layout.lines;
        const int start = x + layout.geometry.left;
        for (int i = qMax(0, -v.top); i < lines.size() && v.top + i < height; ++i) {
            const int y = 2 + v.top + i;
            const bool selected = !cursor.isEmpty() && v.key == cursor;
            if (selected && i >= layout.header)
                frame.append({start - 1, y, 1, QStringLiteral("▌"), Style::Accent});
            if (i < layout.header) {
                frame.append({x, y, width, lines[i], Style::Warning});
                continue;
            }
            const int right = layout.geometry.span();
            if (selected) frame.append({start, y, right, QString(right, ' '), Style::Normal, false, true});
            auto put = [&](int column, int cells, const QString& text, Style ink) {
                frame.append({start + column, y, cells, text, ink, false, selected});
            };
            if (layout.geometry.bubble) {
                const auto border = selected ? Style::Accent : Style::Divider;
                if (i == layout.header || i == lines.size() - 1) {
                    const bool top = i == layout.header;
                    put(0, right, (top ? QStringLiteral("┌") : QStringLiteral("└"))
                        + QString(right - 2, QChar(0x2500)) + (top ? "┐" : "┘"), border);
                    if (!top) continue;
                } else {
                    put(0, 1, QStringLiteral("│"), border);
                    put(right - 1, 1, QStringLiteral("│"), border);
                }
            }
            if (i == layout.header) {
                if (layout.geometry.bubble) {
                    const int timeWidth = tty.cells(layout.time);
                    const int authorWidth = qMin(right - timeWidth - 7, tty.cells(layout.author));
                    put(1, authorWidth + 1, " " + layout.author, layout.color);
                    put(2 + authorWidth, timeWidth + 3, "  " + layout.time + " ", Style::Muted);
                } else {
                    put(0, layout.geometry.authorX - 2, layout.time, Style::Muted);
                    put(layout.geometry.authorX, right - layout.geometry.authorX, layout.author, layout.color);
                }
            }
            if (i < layout.body) continue;
            const auto style = i >= layout.footer ? Style::Section :
                lines[i].startsWith("│ ") || lines[i].startsWith("> ") ? Style::Muted : Style::Normal;
            const int offset = layout.geometry.offset(i == layout.header);
            const int room = layout.geometry.indent + layout.geometry.columns - offset;
            put(offset, room, lines[i], layout.styles.value(i, style));
            const auto range = layout.tokens.equal_range(i);
            for (auto it = range.first; it != range.second; ++it) {
                const auto& token = it.value();
                put(offset + token.x, qMin(token.width, room - token.x), token.text, token.style);
            }
        }
    }
}

std::optional<TimelinePane::Hit> TimelinePane::pick(int x, int y)
{
    y -= 2;
    if (y < 0 || y >= viewport.height()) return {};
    for (const auto& row : std::as_const(visible)) {
        if (y < row.top || y >= row.bottom || !post(row.key)) continue;
        const auto& layout = cache[row.key];
        const int local = x - origin - layout.geometry.left;
        if (y - row.top < layout.header || local < 0 || local >= layout.geometry.span()) return {};
        stopMotion();
        cursor = row.key;
        const int pos = local - layout.geometry.offset(y - row.top == layout.header);
        const auto range = layout.tokens.equal_range(y - row.top);
        for (auto it = range.first; it != range.second; ++it)
            if (pos >= it->x && pos < it->x + it->width) return it->hit;
        return Hit{};
    }
    return {};
}

void TimelinePane::stopMotion()
{
    animation.stop();
    momentum.stop();
    model.updateMotion(0, 0);
}

void TimelinePane::advanceMotion()
{
    const auto now = ScrollMomentum::nowMs();
    const auto frameMs = std::max<ScrollMomentum::Time>(1, now - lastFrame);
    lastFrame = now;
    const auto progress = double(now - motionStart) / ScrollMomentum::DurationMs;
    const auto step = momentum.advance(progress, now);
    if (step) {
        model.updateMotion(step * 1000.0 / frameMs, 0);
        model.setViewport(model.viewportOffset() + step, viewport.height(), viewport.width());
    }
    if (progress >= 1) {
        stopMotion();
        emit changed();
    }
}

void TimelinePane::jumpToUnread()
{
    stopMotion();
    initialUnread = false;
    cursor.clear();
    model.jumpToUnreadOrEnd();
}

void TimelinePane::scroll(Terminal::Key key)
{
    using Key = Terminal::Key;
    initialUnread = false;
    model.cancelViewportRestore();
    if (key == Key::Home || key == Key::End) stopMotion();
    if (key == Key::Home) {
        cursor.clear();
        model.setViewport(0, viewport.height(), viewport.width());
        if (model.canLoadEarlier()) model.loadEarlier();
        return;
    }
    if (key == Key::End) {
        cursor.clear();
        return model.jumpToEnd();
    }
    const bool wheel = key == Key::WheelUp || key == Key::WheelDown;
    const bool up = key == Key::Up || key == Key::Earlier || key == Key::WheelUp;
    const bool page = key == Key::Earlier || key == Key::Later;
    const int height = viewport.height();
    int delta = page ? height - 1 : wheel ? 3 : 1;
    if (up) delta = -delta;
    if (!page && !wheel) {
        if (cursor.isEmpty()) {
            stopMotion();
            // Enter keyboard navigation at the visible edge without scrolling.
            for (int i = 0; i < visible.size(); ++i) {
                const auto& row = visible.at(up ? visible.size() - 1 - i : i);
                const auto it = cache.constFind(row.key);
                if (it == cache.cend() || row.top + it->header >= height || row.key.isEmpty()) continue;
                cursor = row.key;
                break;
            }
            return;
        }
        // The painted rows are only a window. Navigate by stable source key,
        // including when the next header is several screens away.
        auto* source = model.source();
        const int current = source ? source->indexOfPost(cursor) : -1;
        const int next = current + (up ? -1 : 1);
        if (current >= 0 && next >= 0 && next < source->itemCount()) {
            const auto key = source->postIdAt(next);
            if (!key.isEmpty()) {
                if (const auto destination = model.offsetToReveal(key)) {
                    stopMotion();
                    cursor = key;
                    const auto distance = *destination - qRound64(model.viewportOffset());
                    if (qAbs(distance) > height * 3) {
                        // Skip the middle of a very long post, animate the last screen.
                        const int tail = distance < 0 ? -height : height;
                        model.setViewport(*destination - tail, height, viewport.width());
                        delta = tail;
                    } else delta = int(distance);
                }
            }
        }
    } else cursor.clear();
    if (up && model.viewportOffset() <= 0 && model.canLoadEarlier()) model.loadEarlier();
    if (!delta) return;
    const int low = -int(qMin<qreal>(height * 3, model.viewportOffset()));
    const int high = int(qBound<qreal>(0, model.extent() - height - model.viewportOffset(), height * 3));
    if (!momentum.impulse(delta, low, high)) return stopMotion();
    // Rebase pending travel at the last frame. Restarting the timer or
    // measuring from the newest notch can starve a continuous wheel stream.
    if (!animation.isActive()) {
        lastFrame = ScrollMomentum::nowMs();
        animation.start();
    }
    motionStart = lastFrame;
}

} // namespace Mattermost
