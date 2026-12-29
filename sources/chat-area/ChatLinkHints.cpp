// SPDX-License-Identifier: MIT
#include "ChatArea.h"
#include "post-collection/PostCollectionView.h"
#include "post-collection/CollectionRow.h"
#include <QAbstractButton>
#include "backend/Account.h"
#include "navigation/AppNavigationService.h"
#include "ChatLogWidget.h"
#include "outgoing-post/OutgoingPostCreator.h"
#include "navigation/LinkHints.h"
#include "navigation/VimOptions.h"
#include "ui/ShortcutBindings.h"
#include "post/PostWidget.h"
#include "ui_ChatArea.h"

#include <QApplication>
#include <QKeyEvent>
#include <QPainter>
#include <QPointer>
#include <QScrollBar>
#include <QSet>
#include <QScopedValueRollback>
#include <QTimer>
#include <QTextBlock>
#include <QTextBrowser>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextLayout>
#include <QUrl>
#include <algorithm>
#include <utility>

namespace Mattermost {
namespace {

struct Target {
    QPointer<QWidget> anchor;
    QPointer<QTextBrowser> browser;
    QPointer<PostWidget> post;
    QString href;
    QPoint local;
    QPoint position;
    QString ownerId;
    enum Kind { Link, Header, Thread, Title, Balloon } kind = Link;
    int lineHeight = 0;
    int rightOffset = 0;
};

QVector<Target> visibleTargets(PostListWidget& log)
{
    QVector<Target> result;
    const auto range = log.visibleRange();
    if (!range.isValid()) return result;
    for (int i = range.first; i <= range.last; ++i) {
        auto* row = log.itemWidget(i);
        if (!row || !row->isVisible()) continue;
        auto* entry = dynamic_cast<CollectionRow*>(row);
        auto* post = entry ? entry->message : qobject_cast<PostWidget*>(row);
        if (entry && post) {
            const auto add = [&](QAbstractButton* button, Target::Kind kind) {
                if (!button || !button->isEnabled() || !button->isVisible()) return;
                const auto bounds = button->visibleRegion().boundingRect();
                if (bounds.isEmpty()) return;
                const auto point = bounds.center();
                result.push_back({button, nullptr, post, {}, point, button->mapTo(log.viewport(), point),
                                  post->post.id, kind, bounds.height(), bounds.right() + 1 - point.x()});
            };
            add(entry->title, Target::Title);
            add(entry->thread, Target::Balloon);
        }
        const auto browsers = row->findChildren<QTextBrowser*>(QStringLiteral("messageRichText"));
        if (post) {
            if (post->menuHintAnchor()) {
                QWidget* header = post->headerHintAnchor(browsers);
                const auto bounds = header->visibleRegion().boundingRect();
                QPoint point(bounds.left(), bounds.center().y());
                int lineHeight = header->height();
                auto* browser = qobject_cast<QTextBrowser*>(header->parentWidget());
                if (browser) {
                    const auto caret = browser->cursorRect(browser->cursorForPosition(bounds.topLeft()));
                    lineHeight = caret.height();
                    point = bounds.contains(caret.center()) ? caret.center() : bounds.topLeft();
                } else if (header == post->menuHintAnchor()) {
                    point.setY(bounds.top() + qMin(10, bounds.height() / 2));
                }
                if (header->visibleRegion().contains(point))
                    result.push_back({header, browser, post, {}, point,
                                      header->mapTo(log.viewport(), point), post->post.id, Target::Header, lineHeight});
            }
            if (auto* anchor = post->threadHintAnchor()) {
                const auto clip = anchor->visibleRegion();
                if (anchor != post->menuHintAnchor() && anchor->isVisible() && !clip.isEmpty()) {
                    // Anchor to an actual visible part, even on clipped rows.
                    const auto bounds = *std::max_element(clip.begin(), clip.end(),
                        [](const QRect& a, const QRect& b) {
                            return qint64(a.width()) * a.height() < qint64(b.width()) * b.height();
                        });
                    const auto point = anchor->objectName() == QStringLiteral("postBody")
                        ? QPoint(qMax(bounds.left(), bounds.right() - 20),
                                 qMin(bounds.bottom(), bounds.top() + 10))
                        : bounds.center();
                    result.push_back({anchor, nullptr, post, {}, point,
                                      anchor->mapTo(log.viewport(), point), post->post.id,
                                      Target::Thread, bounds.height(),
                                      bounds.right() + 1 - point.x()});
                }
            }
        }
        for (auto* browser : browsers) {
            auto* view = browser->viewport();
            const auto clip = view->visibleRegion();
            if (clip.isEmpty()) continue;
            QTextCursor cursor(browser->document());
            for (auto block = browser->document()->begin(); block.isValid(); block = block.next()) {
                for (auto it = block.begin(); !it.atEnd(); ++it) {
                    const auto fragment = it.fragment();
                    const auto format = fragment.charFormat();
                    const auto href = format.anchorHref();
                    if (href.isEmpty() || format.isImageFormat()) continue;
                    // One link may span multiple differently styled fragments.
                    int end = fragment.position() + fragment.length();
                    auto next = it;
                    while (!(++next).atEnd()) {
                        const auto part = next.fragment();
                        if (part.charFormat().anchorHref() != href || part.charFormat().isImageFormat())
                            break;
                        end += part.length();
                        it = next;
                    }
                    // A wrapped link can begin outside the viewport.
                    for (int p = fragment.position(); p < end; ++p) {
                        cursor.setPosition(p);
                        const auto caret = browser->cursorRect(cursor);
                        if (caret.top() > view->height()) break;
                        const QPoint point = caret.center();
                        if (!clip.contains(point) || browser->anchorAt(point) != href) continue;
                        auto* owner = post;
                        result.push_back({view, browser, owner, href, point, view->mapTo(log.viewport(), point),
                                          owner ? owner->post.id : QString()});
                        // Keep the validated hit point for activation. Measure the
                        // visible line separately, including changes in link styling.
                        auto& target = result.last();
                        target.lineHeight = caret.height();
                        const int start = p - block.position();
                        const auto line = block.layout()->lineForTextPosition(start);
                        if (line.isValid()) {
                            const int limit = line.textStart() + line.textLength();
                            const int last = end - block.position();
                            const int edge = qRound(line.cursorToX(qMin(last, limit) - 1, QTextLine::Trailing)
                                                    - line.cursorToX(start));
                            target.rightOffset = qBound(0, edge, view->width() - point.x());
                        }
                        break;
                    }
                }
            }
        }
    }
    std::stable_sort(result.begin(), result.end(), [](const Target& a, const Target& b) {
        return a.position.y() == b.position.y() ? a.position.x() < b.position.x()
                                               : a.position.y() < b.position.y();
    });
    return result;
}

class HintOverlay final : public QWidget {
public:
    HintOverlay(PostListWidget& chatLog, ChatArea::HintMode mode)
        : QWidget(chatLog.viewport()), log(&chatLog), hints(0),
          inverted(mode == ChatArea::HintMode::FollowTab)
    {
        for (auto* option : {VimOptions::enabled(), Shortcuts::option(Shortcuts::Switch),
                             VimOptions::modifierOption()})
            connect(option, &MLOptionObject::changed, this, &HintOverlay::dismiss);
        setObjectName(QStringLiteral("linkHintOverlay"));
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setGeometry(parentWidget()->rect());
        auto bold = font();
        bold.setBold(true);
        setFont(bold);
        refreshTimer.setSingleShot(true);
        refreshTimer.setInterval(80);
        connect(&refreshTimer, &QTimer::timeout, this, &HintOverlay::rebuild);
        connect(log->verticalScrollBar(), &QScrollBar::valueChanged, this, &HintOverlay::invalidate);
        connect(log, &PostListWidget::visibleRangeChanged, this, &HintOverlay::invalidate);
        connect(log, &PostListWidget::materializedRangeChanged, this, &HintOverlay::invalidate);
        rebuild();
        show();
        raise();
        qApp->installEventFilter(this);
    }

private:
    void clearTargets()
    {
        for (const auto& connection : documentConnections) disconnect(connection);
        documentConnections.clear();
        targets.clear();
        hints = LinkHints(0);
    }

    void invalidate()
    {
        if (dismissed) return;
        clearTargets();
        refreshTimer.start();
        update();
    }

    void rebuild()
    {
        if (dismissed || !log) return;
        clearTargets();
        targets = visibleTargets(*log);
        const char excluded = !qobject_cast<ChatArea*>(window())
            ? VimOptions::reservedHintLetter(Shortcuts::sequence(Shortcuts::Switch)) : 0;
        hints = LinkHints(int(targets.size()), excluded);
        QSet<QTextDocument*> watched;
        for (const auto& target : targets) {
            auto* document = target.browser ? target.browser->document() : nullptr;
            if (document && !watched.contains(document)) {
                watched.insert(document);
                documentConnections.push_back(connect(document,
                    &QTextDocument::contentsChanged, this, &HintOverlay::invalidate));
            }
        }
        // New rows can be materialized above the overlay while scrolling.
        if (isVisible()) raise();
        update();
    }

    void dismiss()
    {
        if (dismissed) return;
        dismissed = true;
        refreshTimer.stop();
        clearTargets();
        qApp->removeEventFilter(this);
        hide();
        deleteLater();
    }

    bool eventFilter(QObject* object, QEvent* event) override
    {
        if (forwardingKey || dismissed) return false;
        const auto type = event->type();
        if (type == QEvent::Wheel) {
            auto* widget = qobject_cast<QWidget*>(object);
            if (widget && log && (widget == log || log->isAncestorOf(widget))) {
                invalidate();
                return false; // Let the normal list scroll path handle the wheel.
            }
            dismiss();
            return false;
        }
        if (object == parentWidget() && type == QEvent::Resize) {
            // Scrolling and lazy row measurement can resize the viewport
            // (e.g. as the scrollbar/other chat chrome changes). The hint
            // snapshot is invalid, not the mode itself.
            setGeometry(parentWidget()->rect());
            invalidate();
            return false;
        }
        if (type == QEvent::MouseButtonPress
            || (type == QEvent::WindowDeactivate && object == window())
            || (object == parentWidget() && type == QEvent::Hide)) {
            dismiss();
            return false;
        }
        if (type == QEvent::Move || type == QEvent::Resize || type == QEvent::Hide) {
            auto* changed = qobject_cast<QWidget*>(object);
            if (changed && parentWidget()->isAncestorOf(changed)) {
                for (const auto& target : targets) {
                    if (!target.anchor || changed == target.anchor || changed->isAncestorOf(target.anchor)) {
                        invalidate();
                        break;
                    }
                }
            }
            return false;
        }
        if (type != QEvent::ShortcutOverride && type != QEvent::KeyPress) return false;
        auto* widget = qobject_cast<QWidget*>(object);
        if (!widget || widget->window() != window() || !isVisible()) return false;
        auto* key = static_cast<QKeyEvent*>(event);
        if (!qobject_cast<ChatArea*>(window())
            && QKeySequence(key->key() | int(key->modifiers())) == Shortcuts::sequence(Shortcuts::Switch)) {
            dismiss();
            return false;
        }
        if (type == QEvent::ShortcutOverride) {
            key->accept();
            return true;
        }
        const QKeySequence stroke(VimOptions::eventStroke(*key));
        if (stroke == VimOptions::binding(VimOptions::Cancel)) {
            dismiss();
            return true;
        }
        if (stroke == VimOptions::binding(VimOptions::HintBackspace)) {
            hints.backspace();
            update();
            return true;
        }
        if (key->modifiers() == Qt::NoModifier && log
            && (key->key() == Qt::Key_Up || key->key() == Qt::Key_Down
                || key->key() == Qt::Key_PageUp || key->key() == Qt::Key_PageDown)) {
            invalidate();
            // Route through the same scroll controller as ordinary chatlog
            // keyboard scrolling, without transferring composer focus.
            QScopedValueRollback<bool> guard(forwardingKey, true);
            QKeyEvent forwarded(QEvent::KeyPress, key->key(), key->modifiers(),
                                key->text(), key->isAutoRepeat(), key->count());
            QApplication::sendEvent(log.data(), &forwarded);
            return true;
        }
        if (key->isAutoRepeat()) return true;
        if (refreshTimer.isActive()) return true;
        const int selected = hints.type(VimOptions::commandKey(key->key()));
        if (selected < 0) {
            update();
            return true;
        }
        const auto target = targets.at(selected);
        dismiss();
        // Do not dispatch to a recycled, hidden or shifted message.
        if (!target.anchor || !target.anchor->isVisible()
            || !parentWidget()->isAncestorOf(target.anchor)
            || !target.anchor->visibleRegion().contains(target.local)
            || target.anchor->mapTo(parentWidget(), target.local) != target.position)
            return true;
        auto* post = target.post.data();
        if (!target.ownerId.isEmpty() && (!post || post->post.id != target.ownerId)) return true;
        if (target.kind == Target::Link
            && (!target.browser || target.browser->anchorAt(target.local) != target.href)) return true;
        const bool follow = post && post->menuHintAnchor();
        const bool newTab = follow
            && inverted != key->modifiers().testFlag(VimOptions::modifier());
        if (target.kind == Target::Title || target.kind == Target::Balloon) {
            auto* entry = dynamic_cast<CollectionRow*>(target.anchor->parentWidget());
            if (!entry || !post || !target.anchor->isEnabled() || !post->account()) return true;
            if (target.kind == Target::Title) entry->jump(newTab);
            else if (newTab) post->account()->navigation().openThreadInTab(post->post.channel_id, post->post.root_id);
            else entry->thread->click();
        } else if (target.kind == Target::Header && follow) {
            post->openHintMenu(target.anchor->mapToGlobal(target.local));
        } else if (target.kind == Target::Thread && post && post->threadHintAnchor() == target.anchor) {
            if (newTab)
                post->openThreadInNewTab();
            else
                post->openThreadWindow();
        } else if (target.kind == Target::Link) {
            if (newTab && post->account()
                && !target.href.startsWith(QStringLiteral("mattermost-user:"))
                && !target.href.startsWith(QStringLiteral("mattermost-group:")))
                post->account()->navigation().openUrlInTab(QUrl(target.href));
            else target.browser->anchorClicked(QUrl(target.href));
        }
        return true;
    }

    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setBrush(QColor(255, 216, 64));
        painter.setPen(Qt::black);
        const auto metrics = fontMetrics();
        if (targets.isEmpty() && !refreshTimer.isActive()) {
            const auto text = ChatArea::tr("No visible links or threads");
            const int w = qMin(width(), metrics.horizontalAdvance(text) + 12);
            const QRect badge((width() - w) / 2, 4, w, metrics.height() + 4);
            painter.drawRoundedRect(badge, 3, 3);
            painter.drawText(badge, Qt::AlignCenter, text);
        }
        QRegion occupied;
        for (int i = 0; i < targets.size(); ++i) {
            if (!hints.matches(i)) continue;
            const auto text = QString::fromStdString(hints.label(i)).mid(hints.typed());
            // A grouped row can be shorter than the interface font. Keep its
            // hint on the same line even when the typed prefix changes.
            const bool beforeMessage = targets[i].kind == Target::Header;
            const int h = beforeMessage ? qMin(metrics.height() + 4, targets[i].lineHeight)
                                        : metrics.height() + 4;
            auto labelFont = font();
            if (h < metrics.height() + 4)
                labelFont.setPixelSize(qMax(1, (h - 2) * QFontInfo(labelFont).pixelSize() / metrics.height()));
            painter.setFont(labelFont);
            const int w = painter.fontMetrics().horizontalAdvance(text) + 10;
            const auto point = targets[i].position;
            int x = point.x() - 4 - (beforeMessage ? w : 0);
            int y = point.y() - h / 2;
            if (targets[i].kind == Target::Title) {
                // Use the jump icon so the adjacent thread balloon stays visible.
                x = point.x() - targets[i].local.x();
            } else if (!beforeMessage) {
                x = point.x() + targets[i].rightOffset + 4;
                if (x + w > width()) {
                    // At the viewport edge keep the label clear of the target.
                    const int offset = targets[i].lineHeight / 2 + 3;
                    y = point.y() + offset;
                    if (y + h > height()) y = point.y() - offset - h;
                }
            }
            QRect badge(qBound(0, x, qMax(0, width() - w)),
                        qBound(0, y, qMax(0, height() - h)), w, h);
            const auto initial = badge;
            for (int step = 1; !beforeMessage && occupied.intersects(badge) && step <= 8; ++step) {
                const int distance = (step + 1) / 2 * (h + 1);
                const auto candidate = initial.translated(0, step % 2 ? -distance : distance);
                if (rect().contains(candidate)) badge = candidate;
            }
            occupied += badge;
            painter.drawRoundedRect(badge.adjusted(0, 0, -1, -1), 3, 3);
            painter.drawText(badge, Qt::AlignCenter, text);
        }
    }

    QPointer<PostListWidget> log;
    QVector<Target> targets;
    QVector<QMetaObject::Connection> documentConnections;
    LinkHints hints;
    QTimer refreshTimer;
    bool inverted;
    bool forwardingKey = false;
    bool dismissed = false;
};
} // namespace

void PostCollectionView::openVimHints(bool newTab)
{
    auto* view = vimList();
    if (view && view->isVisible())
        new HintOverlay(*view, newTab ? ChatArea::HintMode::FollowTab : ChatArea::HintMode::Follow);
}

ChatLogWidget* ChatArea::chatLog() const { return ui->listWidget; }
OutgoingPostCreator* ChatArea::composer() const { return ui->outgoingPostCreator; }

void ChatArea::openLinkHints(HintMode mode)
{
    auto& log = *ui->listWidget;
    if (!log.isVisible()) return;
    if (auto* overlay = log.findChild<QWidget*>(QStringLiteral("linkHintOverlay"))) {
        if (overlay->isVisible()) return;
    }
    new HintOverlay(log, mode);
}

} // namespace Mattermost
