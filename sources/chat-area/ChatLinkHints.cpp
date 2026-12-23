// SPDX-License-Identifier: MIT
#include "ChatArea.h"
#include "ChatLogWidget.h"
#include "navigation/LinkHints.h"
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
    QString identity; // Link href or the immutable post ID.
    QPoint local;
    QPoint position;
};

QVector<Target> visibleTargets(ChatLogWidget& log, bool menus)
{
    QVector<Target> result;
    const auto range = log.visibleRange();
    if (!range.isValid()) return result;
    for (int i = range.first; i <= range.last; ++i) {
        auto* row = log.itemWidget(i);
        if (!row || !row->isVisible()) continue;
        if (auto* post = qobject_cast<PostWidget*>(row)) {
            if (auto* anchor = menus ? post->menuHintAnchor() : post->threadHintAnchor()) {
                const auto clip = anchor->visibleRegion();
                if (anchor->isVisible() && !clip.isEmpty()) {
                    // Anchor to an actual visible part, even on clipped rows.
                    const auto bounds = *std::max_element(clip.begin(), clip.end(),
                        [](const QRect& a, const QRect& b) {
                            return qint64(a.width()) * a.height() < qint64(b.width()) * b.height();
                        });
                    const auto point = anchor->objectName() == QStringLiteral("postBody")
                        ? QPoint(qMax(bounds.left(), bounds.right() - 20),
                                 qMin(bounds.bottom(), bounds.top() + 10))
                        : bounds.center();
                    result.push_back({anchor, nullptr, post, post->post.id, point,
                                      anchor->mapTo(log.viewport(), point)});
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
                        result.push_back({view, browser, nullptr, href, point, view->mapTo(log.viewport(), point)});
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
    HintOverlay(ChatLogWidget& chatLog, QWidget* editor)
        : QWidget(chatLog.viewport()), log(&chatLog), composer(editor), hints(0)
    {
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
        targets = visibleTargets(*log, menus);
        hints = LinkHints(int(targets.size()));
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
        if (type == QEvent::ShortcutOverride) {
            key->accept();
            return true;
        }
        if (type == QEvent::KeyRelease) {
            if (composerFocusKey == key->key()) {
                if (!key->isAutoRepeat()) {
                    dismiss();
                    if (composer && composer->isVisible())
                        composer->setFocus(Qt::ShortcutFocusReason);
                }
                return true;
            }
            return false;
        }
        // I is not a hint-code letter. Its physical Russian-layout
        // counterpart is Ш. Focus on release so a held key cannot type it
        // into the message after leaving hint mode.
        if (!(key->modifiers() & (Qt::ControlModifier | Qt::MetaModifier | Qt::AltModifier))
            && (key->key() == Qt::Key_I
                || key->text().compare(QStringLiteral("ш"), Qt::CaseInsensitive) == 0)) {
            if (!key->isAutoRepeat()) composerFocusKey = key->key();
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
        if (!(key->modifiers() & (Qt::ControlModifier | Qt::MetaModifier | Qt::AltModifier))
            && (key->key() == Qt::Key_M
                || key->text().compare(QStringLiteral("ь"), Qt::CaseInsensitive) == 0)) {
            menus = !menus;
            refreshTimer.stop();
            rebuild();
            return true;
        }
        if (key->key() == Qt::Key_Escape) {
            dismiss();
        } else if (key->key() == Qt::Key_Backspace) {
            hints.backspace();
            update();
        } else if (key->modifiers() & (Qt::ControlModifier | Qt::MetaModifier | Qt::AltModifier)) {
            dismiss();
        } else {
            if (refreshTimer.isActive()) return true;
            const auto input = key->text();
            const int selected = hints.type(input.size() == 1 ? input.at(0).unicode() : key->key());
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
            if (target.browser && target.browser->anchorAt(target.local) == target.identity) {
                target.browser->anchorClicked(QUrl(target.identity));
            } else if (target.post && target.post->post.id == target.identity) {
                if (menus && target.post->menuHintAnchor() == target.anchor)
                    target.post->openHintMenu(target.anchor->mapToGlobal(target.local));
                else if (!menus && target.post->threadHintAnchor() == target.anchor)
                    target.post->openThreadWindow();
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
            QRect badge(qBound(0, point.x() - 4, qMax(0, width() - w)),
                        qBound(0, point.y() - h / 2, qMax(0, height() - h)), w, h);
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
    QPointer<QWidget> composer;
    QVector<Target> targets;
    QVector<QMetaObject::Connection> documentConnections;
    LinkHints hints;
    QTimer refreshTimer;
    bool menus = false;
    bool forwardingKey = false;
    bool dismissed = false;
    int composerFocusKey = -1;
};
} // namespace

void ChatArea::openLinkHints()
{
    auto& log = *ui->listWidget;
    if (!log.isVisible()) return;
    if (auto* overlay = log.findChild<QWidget*>(QStringLiteral("linkHintOverlay"))) {
        if (overlay->isVisible()) return;
    }
    new HintOverlay(log, ui->outgoingPostCreator);
}

} // namespace Mattermost
