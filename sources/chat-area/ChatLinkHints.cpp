// SPDX-License-Identifier: MIT
#include "ChatArea.h"
#include "ChatLogWidget.h"
#include "Settings.h"
#include "navigation/LinkHints.h"
#include "options/MLOptions.h"
#include "ui_ChatArea.h"

#include <QApplication>
#include <QKeyEvent>
#include <QPainter>
#include <QPointer>
#include <QScrollBar>
#include <QShortcut>
#include <QTextBlock>
#include <QTextBrowser>
#include <QTextCursor>
#include <QTextDocument>
#include <QToolTip>
#include <QUrl>
#include <algorithm>
#include <utility>

namespace Mattermost {
namespace {

struct Target {
    QPointer<QTextBrowser> browser;
    QString href;
    QPoint local;
    QPoint position;
};

QVector<Target> visibleLinks(ChatLogWidget& log)
{
    QVector<Target> result;
    const auto range = log.visibleRange();
    if (!range.isValid()) return result;
    for (int i = range.first; i <= range.last; ++i) {
        auto* row = log.itemWidget(i);
        if (!row || !row->isVisible()) continue;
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
                        result.push_back({browser, href, point, view->mapTo(log.viewport(), point)});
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
    HintOverlay(ChatLogWidget& log, QVector<Target> links)
        : QWidget(log.viewport()), targets(std::move(links)), hints(int(targets.size()))
    {
        setObjectName(QStringLiteral("linkHintOverlay"));
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setGeometry(parentWidget()->rect());
        auto bold = font();
        bold.setBold(true);
        setFont(bold);
        connect(log.verticalScrollBar(), &QScrollBar::valueChanged, this, &HintOverlay::dismiss);
        for (const auto& target : targets) {
            connect(target.browser->document(), &QTextDocument::contentsChanged,
                    this, &HintOverlay::dismiss, Qt::UniqueConnection);
        }
        show();
        raise();
        qApp->installEventFilter(this);
    }

private:
    void dismiss()
    {
        qApp->removeEventFilter(this);
        hide();
        deleteLater();
    }

    bool eventFilter(QObject* object, QEvent* event) override
    {
        const auto type = event->type();
        if (type == QEvent::MouseButtonPress || type == QEvent::Wheel
            || (type == QEvent::WindowDeactivate && object == window())
            || (object == parentWidget() && (type == QEvent::Resize || type == QEvent::Hide))) {
            dismiss();
            return false;
        }
        if (type == QEvent::Move || type == QEvent::Resize || type == QEvent::Hide) {
            auto* changed = qobject_cast<QWidget*>(object);
            if (changed && parentWidget()->isAncestorOf(changed)) {
                for (const auto& target : targets) {
                    if (!target.browser || changed == target.browser || changed->isAncestorOf(target.browser)) {
                        dismiss();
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
        if (type == QEvent::ShortcutOverride) {
            key->accept();
            return true;
        }
        if (key->isAutoRepeat()) return true;
        if (key->key() == Qt::Key_Escape) {
            dismiss();
        } else if (key->key() == Qt::Key_Backspace) {
            hints.backspace();
            update();
        } else if (key->modifiers() & (Qt::ControlModifier | Qt::MetaModifier | Qt::AltModifier)) {
            dismiss();
        } else {
            const auto input = key->text();
            const int selected = hints.type(input.size() == 1 ? input.at(0).unicode() : key->key());
            if (selected < 0) {
                update();
                return true;
            }
            const auto target = targets.at(selected);
            dismiss();
            // Do not dispatch to a recycled, hidden or shifted message.
            if (target.browser && target.browser->isVisible() && parentWidget()->isAncestorOf(target.browser)
                && target.browser->viewport()->mapTo(parentWidget(), target.local) == target.position
                && target.browser->anchorAt(target.local) == target.href)
                target.browser->anchorClicked(QUrl(target.href));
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

    QVector<Target> targets;
    LinkHints hints;
};
} // namespace

QShortcut* ChatArea::createLinkHintShortcut(QWidget* parent)
{
    auto* shortcut = new QShortcut(parent);
    shortcut->setAutoRepeat(false);
    auto* option = MLOptions::instance()->optionObject<QString>(
        LINK_HINT_SHORTCUT, QString::fromLatin1(LINK_HINT_SHORTCUT_DEFAULT));
    const auto apply = [shortcut](const QVariant& value) {
        shortcut->setKey(QKeySequence::fromString(value.toString(), QKeySequence::PortableText));
    };
    apply(option->value());
    connect(option, &MLOptionObject::changed, shortcut, apply);
    return shortcut;
}

void ChatArea::openLinkHints()
{
    auto& log = *ui->listWidget;
    if (!log.isVisible()) return;
    auto links = visibleLinks(log);
    if (links.isEmpty()) {
        QToolTip::showText(log.mapToGlobal(log.rect().center()), tr("No visible links"), &log);
        return;
    }
    new HintOverlay(log, std::move(links));
}

} // namespace Mattermost
