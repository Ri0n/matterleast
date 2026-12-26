// SPDX-License-Identifier: MIT
#include "ChatArea.h"
#include "backend/Account.h"
#include "navigation/AppNavigationService.h"
#include <QLabel>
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
#include <QScopedValueRollback>
#include <QTimer>
#include <QTextBlock>
#include <QTextBrowser>
#include <QTextCursor>
#include <QTextDocument>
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
    enum Kind { Link, Header, Thread } kind = Link;
};

QVector<Target> visibleTargets(ChatLogWidget& log, bool menus, bool vim)
{
    QVector<Target> result;
    const auto range = log.visibleRange();
    if (!range.isValid()) return result;
    for (int i = range.first; i <= range.last; ++i) {
        auto* row = log.itemWidget(i);
        if (!row || !row->isVisible()) continue;
        if (auto* post = qobject_cast<PostWidget*>(row)) {
            if (vim && post->menuHintAnchor()) {
                QWidget* header = post->headerHintAnchor();
                const auto bounds = header->visibleRegion().boundingRect();
                const QPoint point(bounds.right(), header == post->menuHintAnchor()
                    ? bounds.top() + qMin(10, bounds.height()/2) : bounds.center().y());
                if (header->visibleRegion().contains(point))
                    result.push_back({header, nullptr, post, {}, point,
                                      header->mapTo(log.viewport(), point), post->post.id, Target::Header});
            }
            if (auto* anchor = menus ? post->menuHintAnchor() : post->threadHintAnchor()) {
                const auto clip = anchor->visibleRegion();
                if ((!vim || anchor != post->menuHintAnchor()) && anchor->isVisible() && !clip.isEmpty()) {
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
                                      anchor->mapTo(log.viewport(), point), post->post.id, menus ? Target::Header : Target::Thread});
                }
            }
        }
        if (menus) continue;
        for (auto* browser : row->findChildren<QTextBrowser*>(QStringLiteral("messageRichText"))) {
            auto* view = browser->viewport();
            const auto clip = view->visibleRegion();
            if (clip.isEmpty()) continue;
            QTextCursor cursor(browser->document());
            for (auto block = browser->document()->begin(); block.isValid(); block = block.next()) {
                QString previous;
                for (auto it = block.begin(); !it.atEnd(); ++it) {
                    const auto fragment = it.fragment();
                    const auto format = fragment.charFormat();
                    const auto href = format.anchorHref();
                    if (href.isEmpty() || format.isImageFormat()) {
                        previous.clear();
                        continue;
                    }
                    if (href == previous) continue;
                    // A wrapped link can begin outside the viewport. Only mark
                    // a position the browser itself resolves to this anchor.
                    const int end = fragment.position() + fragment.length();
                    for (int p = fragment.position(); p < end; ++p) {
                        cursor.setPosition(p);
                        const auto caret = browser->cursorRect(cursor);
                        if (caret.top() > view->height()) break;
                        const QPoint point = caret.center();
                        if (!clip.contains(point) || browser->anchorAt(point) != href) continue;
                        auto* owner = qobject_cast<PostWidget*>(row);
                        result.push_back({view, browser, owner, href, point, view->mapTo(log.viewport(), point),
                                          owner ? owner->post.id : QString()});
                        previous = href;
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
    HintOverlay(ChatLogWidget& chatLog, OutgoingPostCreator* editor, ChatArea::HintMode mode)
        : QWidget(chatLog.viewport()), log(&chatLog), composer(editor), hints(0),
          vim(mode != ChatArea::HintMode::Standard), inverted(mode == ChatArea::HintMode::FollowTab)
    {
        if (vim) {
            for (auto* option : {VimOptions::enabled(), Shortcuts::option(Shortcuts::Switch),
                                 VimOptions::modifierOption()})
                connect(option, &MLOptionObject::changed, this, &HintOverlay::dismiss);
        }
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
        connect(log, &ChatLogWidget::visibleRangeChanged, this, &HintOverlay::invalidate);
        connect(log, &ChatLogWidget::materializedRangeChanged, this, &HintOverlay::invalidate);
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
        targets = visibleTargets(*log, menus, vim);
        const char excluded = vim && !qobject_cast<ChatArea*>(window())
            ? VimOptions::reservedHintLetter(Shortcuts::sequence(Shortcuts::Switch)) : 0;
        hints = LinkHints(int(targets.size()), excluded);
        for (const auto& target : targets) {
            if (target.browser) {
                documentConnections.push_back(connect(target.browser->document(),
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
        if (type != QEvent::ShortcutOverride && type != QEvent::KeyPress
            && type != QEvent::KeyRelease) return false;
        auto* widget = qobject_cast<QWidget*>(object);
        if (!widget || widget->window() != window() || !isVisible()) return false;
        auto* key = static_cast<QKeyEvent*>(event);
        if (vim && type != QEvent::KeyRelease && !qobject_cast<ChatArea*>(window())
            && QKeySequence(key->key() | int(key->modifiers())) == Shortcuts::sequence(Shortcuts::Switch)) {
            dismiss();
            return false;
        }
        if (type == QEvent::ShortcutOverride) {
            key->accept();
            return true;
        }
        if (type == QEvent::KeyRelease) {
            if (composerFocusKey == key->key()) {
                if (!key->isAutoRepeat()) {
                    dismiss();
                    if (composer && composer->isVisible())
                        composer->focusForTyping();
                }
                return true;
            }
            return false;
        }
        // I is not a hint-code letter. Its physical Russian-layout
        // counterpart is Ш. Focus on release so a held key cannot type it
        // into the message after leaving hint mode.
        if (!vim && !(key->modifiers() & (Qt::ControlModifier | Qt::MetaModifier | Qt::AltModifier))
            && (key->key() == Qt::Key_I
                || key->text().compare(QStringLiteral("ш"), Qt::CaseInsensitive) == 0)) {
            if (!key->isAutoRepeat()) composerFocusKey = key->key();
            return true;
        }
        const QKeySequence stroke(VimOptions::eventStroke(*key));
        if (vim && stroke == VimOptions::binding(VimOptions::Cancel)) {
            dismiss();
            return true;
        }
        if (vim && stroke == VimOptions::binding(VimOptions::HintBackspace)) {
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
        if (!vim && !(key->modifiers() & (Qt::ControlModifier | Qt::MetaModifier | Qt::AltModifier))
            && (key->key() == Qt::Key_M
                || key->text().compare(QStringLiteral("ь"), Qt::CaseInsensitive) == 0)) {
            menus = !menus;
            refreshTimer.stop();
            rebuild();
            return true;
        }
        if (!vim && key->key() == Qt::Key_Escape) {
            dismiss();
        } else if (!vim && key->key() == Qt::Key_Backspace) {
            hints.backspace();
            update();
        } else if (!vim && (key->modifiers() & (Qt::ControlModifier | Qt::MetaModifier | Qt::AltModifier))) {
            dismiss();
        } else {
            if (refreshTimer.isActive()) return true;
            const auto input = key->text();
            const int letter = vim ? VimOptions::commandKey(key->key())
                : input.size() == 1 && input.at(0).isLetter() ? input.at(0).unicode() : key->key();
            const int selected = hints.type(letter);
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
            const bool follow = vim && post && post->menuHintAnchor();
            const bool newTab = follow
                && inverted != key->modifiers().testFlag(VimOptions::modifier());
            if ((vim && target.kind == Target::Thread && post && post->threadHintAnchor() == target.anchor)
                || (target.kind == Target::Header && post && (follow || post->menuHintAnchor() == target.anchor))) {
                post->openHintMenu(target.anchor->mapToGlobal(target.local));
            } else if (target.kind == Target::Thread && post && post->threadHintAnchor() == target.anchor) {
                post->openThreadWindow();
            } else if (target.kind == Target::Link) {
                if (newTab && post->account()
                    && !target.href.startsWith(QStringLiteral("mattermost-user:"))
                    && !target.href.startsWith(QStringLiteral("mattermost-group:")))
                    post->account()->navigation().openUrlInTab(QUrl(target.href));
                else target.browser->anchorClicked(QUrl(target.href));
            }
        }
        return true;
    }

    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setBrush(menus ? QColor(126, 223, 224) : QColor(255, 216, 64));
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
            const int w = metrics.horizontalAdvance(text) + 10;
            const int h = metrics.height() + 4;
            const auto point = targets[i].position;
            // Keep the activation point inside the label for hit validation.
            // Only the painted badge sits beyond its trailing edge.
            const bool afterLabel = targets[i].kind == Target::Header && qobject_cast<QLabel*>(targets[i].anchor.data());
            const int x = point.x() + (afterLabel ? 5 : -4);
            int y = point.y() - h / 2;
            if (afterLabel && x + w > width()) {
                const auto* label = targets[i].anchor.data();
                y = point.y() - targets[i].local.y() + label->height() + 2;
                if (y + h > height()) y = point.y() - targets[i].local.y() - h - 2;
            }
            QRect badge(qBound(0, x, qMax(0, width() - w)),
                        qBound(0, y, qMax(0, height() - h)), w, h);
            const auto initial = badge;
            for (int step = 1; occupied.intersects(badge) && step <= 8; ++step) {
                const int distance = (step + 1) / 2 * (h + 1);
                const auto candidate = initial.translated(0, step % 2 ? -distance : distance);
                if (rect().contains(candidate)) badge = candidate;
            }
            occupied += badge;
            painter.drawRoundedRect(badge.adjusted(0, 0, -1, -1), 3, 3);
            painter.drawText(badge, Qt::AlignCenter, text);
        }
    }

    QPointer<ChatLogWidget> log;
    QPointer<OutgoingPostCreator> composer;
    QVector<Target> targets;
    QVector<QMetaObject::Connection> documentConnections;
    LinkHints hints;
    QTimer refreshTimer;
    bool vim, inverted;
    bool menus = false;
    bool forwardingKey = false;
    bool dismissed = false;
    int composerFocusKey = -1;
};
} // namespace

ChatLogWidget* ChatArea::chatLog() const { return ui->listWidget; }
OutgoingPostCreator* ChatArea::composer() const { return ui->outgoingPostCreator; }

void ChatArea::openLinkHints(HintMode mode)
{
    auto& log = *ui->listWidget;
    if (!log.isVisible()) return;
    if (auto* overlay = log.findChild<QWidget*>(QStringLiteral("linkHintOverlay"))) {
        if (overlay->isVisible()) return;
    }
    new HintOverlay(log, composer(), mode);
}

} // namespace Mattermost
