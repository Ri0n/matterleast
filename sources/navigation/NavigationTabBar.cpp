// SPDX-License-Identifier: MIT
#include "NavigationTabBar.h"
#include "NavigationUiController.h"
#include "ui/AliasLabel.h"
#include "ui/ApplicationAppearance.h"
#include "ui/IconUtils.h"
#include "ui/ThemeIconWidgets.h"
#include <QCoreApplication>
#include <QPaintEvent>
#include <QStyleOptionTab>
#include <QStyle>
#include <algorithm>

namespace Mattermost {
static const QString attentionPrefix = QStringLiteral("★ ");

QString NavigationTabBar::savedName(QString title, const QString& channelId, bool thread)
{
    // A session can be restored under a different locale. The prefix already identifies threads.
    if (thread) {
        for (const auto& suffix : {QStringLiteral(" · Thread"), QStringLiteral(" · Ветка")}) {
            if (title.endsWith(suffix)) {
                title.chop(suffix.size());
                break;
            }
        }
    }
    return title.isEmpty() ? channelId : title;
}

ThemeToolButton* NavigationTabBar::makeCloseButton(QWidget* parent, const QString& label)
{
    auto* button = new ThemeToolButton(parent);
    button->setText(QString::fromUtf8("×"));
    button->setAutoRaise(true);
    button->setCursor(Qt::PointingHandCursor);
    button->setToolTip(label);
    button->setAccessibleName(label);
    return button;
}

class ThreadTabPrefix final : public QWidget
{
public:
    explicit ThreadTabPrefix(QTabBar* bar) : QWidget(bar), tabs(bar)
    {
        setAttribute(Qt::WA_TransparentForMouseEvents);
    }

    bool hasChannel() const { return !in.isEmpty(); }

    void setChannelVisible(bool visible)
    {
        in = visible ? QStringLiteral(" %1 ").arg(NavigationUiController::tr("in")) : QString();
        QFont small = parentWidget()->font();
        if (small.pointSizeF() > 0) small.setPointSizeF(small.pointSizeF() * 0.9);
        else small.setPixelSize(qRound(small.pixelSize() * 0.9));
        setFont(small);
        const int side = parentWidget()->fontMetrics().height();
        setFixedSize(side + fontMetrics().horizontalAdvance(in), side);
        update();
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        // Programmatic selection (including Vim gt/gT) blocks currentChanged.
        const int current = tabs->currentIndex();
        const bool selected = current >= 0 && tabs->tabButton(current, QTabBar::LeftSide) == this;
        const auto color = selected
            ? documentHeaderPalette(palette()).resolve(palette()).color(QPalette::WindowText)
            : palette().color(QPalette::PlaceholderText);
        painter.drawPixmap(0, 0, IconUtils::tintedSymbolicPixmap(QStringLiteral(":/icons/message-balloon"),
            color, QSize(height(), height()), devicePixelRatioF()));
        const auto secondary = palette().color(QPalette::PlaceholderText);
        painter.setPen(selected && documentHeaderRole() != QPalette::Window
            ? AppearancePalette::receiptColor(secondary, palette().color(documentHeaderRole()))
            : secondary);
        painter.drawText(height(), parentWidget()->fontMetrics().ascent(), in);
    }
private:
    QTabBar* const tabs;
    QString in;
};

NavigationTabBar::NavigationTabBar(QWidget* parent) : DocumentTabBar(Area::Navigation, parent)
{
    connect(this, &QTabBar::currentChanged, this, [this] { refreshCloseButtons(); });
}

void NavigationTabBar::paintEvent(QPaintEvent* event)
{
    DocumentTabBar::paintEvent(event);
    QPainter painter(this);
    for (int i = 0; i < count(); ++i) {
        const auto state = decoration(i);
        if (!state.aliased || !tabRect(i).intersects(event->rect())) continue;
        QStyleOptionTab tab;
        initStyleOption(&tab, i);
        auto rect = style()->subElementRect(QStyle::SE_TabBarTabText, &tab, this);
        tab.text.replace(QStringLiteral("&&"), QStringLiteral("&"));
        const int width = tab.fontMetrics.horizontalAdvance(tab.text);
        const int offset = tab.fontMetrics.horizontalAdvance(tab.text.left(state.marked ? attentionPrefix.size() : 0));
        const int inset = qMax(0, (rect.width() - width) / 2);
        rect.adjust(inset + (isRightToLeft() ? 0 : offset), 0,
                    -inset - (isRightToLeft() ? offset : 0), 0);
        painter.setPen(tab.palette.color(QPalette::WindowText));
        drawAliasLine(painter, rect, tab.fontMetrics, width - offset,
            tab.state.testFlag(QStyle::State_MouseOver));
    }
}

void NavigationTabBar::changeEvent(QEvent* event)
{
    // QTabBar measures its side widgets during the style/font refresh.
    if (event->type() == QEvent::FontChange || event->type() == QEvent::StyleChange) {
        for (int i = 0; i < count(); ++i) {
            if (auto* prefix = static_cast<ThreadTabPrefix*>(tabButton(i, QTabBar::LeftSide)))
                prefix->setChannelVisible(prefix->hasChannel());
            if (auto* close = tabButton(i, QTabBar::RightSide))
                sizeCloseButton(close);
        }
    }
    DocumentTabBar::changeEvent(event);
    if (event->type() == QEvent::PaletteChange)
        refreshCloseButtons();
}

void NavigationTabBar::tabInserted(int tab)
{
    QTabBar::tabInserted(tab);
    auto* close = makeCloseButton(this, QCoreApplication::translate("Shortcuts", "Close tab"));
    close->setFocusPolicy(Qt::NoFocus);
    close->setProperty(ThemeTabCloseProperty, true);
    sizeCloseButton(close);
    setTabButton(tab, QTabBar::RightSide, close);
    if (tab == currentIndex())
        close->setPalette(documentHeaderPalette(palette()));
    connect(close, &QToolButton::clicked, this, [this, close] {
        // Tabs can move after the button is created.
        for (int i = 0; i < count(); ++i) {
            if (tabButton(i, QTabBar::RightSide) == close) {
                tabCloseRequested(i);
                return;
            }
        }
    });
}

void NavigationTabBar::refreshCloseButtons()
{
    for (int i = 0; i < count(); ++i) {
        const auto colors = i == currentIndex() ? documentHeaderPalette(palette()) : QPalette();
        if (auto* close = tabButton(i, QTabBar::RightSide)) close->setPalette(colors);
    }
}

void NavigationTabBar::sizeCloseButton(QWidget* close) const
{
    // A tool button's size hint includes a second set of frame margins.
    const int extent = std::max({18, fontMetrics().height(),
        style()->pixelMetric(QStyle::PM_TabCloseIndicatorWidth, nullptr, this),
        style()->pixelMetric(QStyle::PM_TabCloseIndicatorHeight, nullptr, this)});
    close->setFont(font());
    close->setFixedSize(extent, extent);
}

NavigationTabBar::Decoration NavigationTabBar::decoration(int index) const
{
    return tabData(index).value<Decoration>();
}

void NavigationTabBar::present(int index, QString title, bool thread, bool threadSpecific, Decoration state)
{
    auto* prefix = static_cast<ThreadTabPrefix*>(tabButton(index, LeftSide));
    if (thread && !prefix) {
        prefix = new ThreadTabPrefix(this);
        prefix->setChannelVisible(!threadSpecific);
        setTabButton(index, LeftSide, prefix);
    } else if (!thread && prefix) {
        setTabButton(index, LeftSide, nullptr);
        prefix->deleteLater();
    } else if (prefix && prefix->hasChannel() == threadSpecific) {
        prefix->setChannelVisible(!threadSpecific);
    }

    title.replace(QLatin1Char('&'), QStringLiteral("&&"));
    if (state.marked) title.prepend(attentionPrefix);
    const auto previous = decoration(index);
    if (state.aliased != previous.aliased || state.marked != previous.marked) {
        setTabData(index, QVariant::fromValue(state));
        update(tabRect(index));
    }
    if (tabText(index) != title) setTabText(index, title);
}
} // namespace Mattermost
