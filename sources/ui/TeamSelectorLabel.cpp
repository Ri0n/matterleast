#include "TeamSelectorLabel.h"

#include <algorithm>
#include <vector>

#include <QAbstractItemModel>
#include <QAction>
#include <QFrame>
#include <QEvent>
#include <QPainterPath>
#include <QHBoxLayout>
#include <QScrollArea>
#include <QScrollBar>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonObject>
#include <QMenu>
#include <QMessageBox>
#include <QPointer>
#include <QPainter>
#include <QPaintEvent>
#include <QStyleOptionToolButton>
#include <QShowEvent>
#include <QSizePolicy>
#include <QTimer>
#include <QWheelEvent>
#include <QContextMenuEvent>
#include <QPropertyAnimation>
#include <QActionGroup>
#include <QSignalBlocker>

#include "backend/Backend.h"
#include "backend/Account.h"
#include "backend/Storage.h"
#include "backend/types/BackendTeam.h"
#include "channel-tree/ChannelTree.h"
#include "channel-tree/SidebarItem.h"
#include "channel-tree-dialogs/TeamChannelsListDialog.h"
#include "channel-tree-dialogs/UserSearchDialog.h"
#include "options/MLOptions.h"
#include "ui/IconUtils.h"

namespace Mattermost {
namespace {

constexpr char ActiveTeamSetting[] = "sidebar/active_team_id";

// The platform style paints the submenu arrow. Keep a visible gap even
// with compact menu styles, without changing global QMenu metrics.
QString accountSubmenuLabel(const QString& label)
{
    return label + QString(2, QChar(0x00a0));
}

QString teamLabel(const BackendTeam& team)
{
    if (!team.display_name.trimmed().isEmpty()) {
        return team.display_name.trimmed();
    }
    if (!team.name.trimmed().isEmpty()) {
        return team.name.trimmed();
    }
    return team.id;
}

QString joinableTeamLabel(const QJsonObject& team)
{
    QString display = team.value(QStringLiteral("display_name")).toString().trimmed();
    const QString name = team.value(QStringLiteral("name")).toString().trimmed();
    if (display.isEmpty()) {
        display = name;
    }
    if (display.isEmpty()) {
        display = team.value(QStringLiteral("id")).toString();
    }
    if (!name.isEmpty() && name.compare(display, Qt::CaseInsensitive) != 0) {
        display += QStringLiteral(" (") + name + QLatin1Char(')');
    }
    return display;
}

} // namespace

TeamSelectorLabel::TeamSelectorLabel(QWidget* parent)
    : QToolButton(parent)
    , preferredTeamId_(MLOptions::instance()->value<QString>(
          QString::fromLatin1(ActiveTeamSetting)))
{
    setMinimumHeight(18);
    setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
    setToolButtonStyle(Qt::ToolButtonTextOnly);
    setAutoRaise(true);
    setAccessibleName(tr("Current team"));
    setCursor(Qt::PointingHandCursor);

    QFont labelFont = font();
    labelFont.setBold(true);
    setFont(labelFont);

    // The hidden selector is only the team context controller.
}

bool TeamSelectorLabel::activateTeam(QWidget* context, const QString& teamId, const QString& accountId)
{
    if (!context || teamId.isEmpty()) {
        return false;
    }
    QWidget* root = context->window();
    auto* selector = root
        ? root->findChild<TeamSelectorLabel*>(QStringLiteral("teamSelectorLabel"))
        : nullptr;
    if (!selector) return false;
    if (selector->merged())
        return !accountId.isEmpty() && selector->selectMergedTeam(accountId, teamId, true);
    return selector->setActiveTeam(teamId, true);
}



namespace {
class TeamPillButton final : public QToolButton {
public:
    using QToolButton::QToolButton;
protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        if (isChecked() || underMouse()) {
            QColor fill = palette().color(QPalette::Text);
            fill.setAlpha(isChecked() ? 36 : 14);
            QPainterPath path;
            path.addRoundedRect(QRectF(rect()).adjusted(1,1,-1,-1), 6, 6);
            p.fillPath(path, fill);
            if (isChecked()) {
                QColor edge = palette().color(QPalette::Text);
                edge.setAlpha(85);
                p.setPen(QPen(edge, 1));
                p.drawPath(path);
            }
        }
        QFont f = font();
        f.setBold(isChecked());
        p.setFont(f);
        const auto tint = property("teamColor").value<QColor>();
        p.setPen(tint.isValid() ? tint : palette().color(QPalette::Text));
        p.drawText(rect().adjusted(9, 0, -8, 0),
                   Qt::AlignLeft | Qt::AlignVCenter, text());
    }
};
class TeamDivider final : public QWidget {
public:
    using QWidget::QWidget;
protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        QColor gray = palette().color(QPalette::Text);
        gray.setAlpha(90);
        p.setPen(QPen(gray, 1, Qt::DotLine));
        p.drawLine(width()/2, 6, width()/2, height()-7);
    }
};
} // namespace

QWidget* TeamSelectorLabel::createTeamToolbar(QWidget* parent, QWidget* leadingControl)
{
    if (_teamToolbar) {
        return _teamToolbar;
    }
    auto* bar = new QWidget(parent);
    bar->setObjectName(QStringLiteral("teamToolbar"));
    bar->setFixedHeight(34);
    _teamToolbar = bar;
    bar->installEventFilter(this);
    auto* outer = new QHBoxLayout(bar);
    outer->setContentsMargins(4, 2, 4, 2);
    outer->setSpacing(3);
    if (leadingControl) {
        outer->addWidget(leadingControl);
    }

    auto* scroll = new QScrollArea(bar);
    scroll->setObjectName(QStringLiteral("teamButtonScrollArea"));
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    scroll->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    // The strip already has its own overflow arrows. Do not inherit the
    // platform scroll area's generic scrollbar-based minimum width.
    scroll->setMinimumWidth(36);
    scroll->setFixedHeight(30);
    scroll->viewport()->setAutoFillBackground(false);
    scroll->viewport()->installEventFilter(this);
    scroll->installEventFilter(this);

    auto* previous = new QToolButton(bar);
    previous->setObjectName(QStringLiteral("teamToolbarPrevious"));
    previous->setText(QStringLiteral("‹"));
    previous->setToolTip(tr("Previous teams"));
    previous->setAutoRaise(true);
    previous->setFixedSize(17, 26);
    previous->hide();
    outer->addWidget(previous);

    _teamButtonsHost = new QWidget(scroll);
    _teamButtonsHost->installEventFilter(this);
    _teamButtonsLayout = new QHBoxLayout(_teamButtonsHost);
    _teamButtonsLayout->setContentsMargins(0, 0, 0, 0);
    _teamButtonsLayout->setSpacing(3);
    // Qt may otherwise distribute spare width around the lone team pill.
    // Keep the team row at the same left edge as the channel list.
    _teamButtonsLayout->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    scroll->setWidget(_teamButtonsHost);
    outer->addWidget(scroll, 1);

    auto* next = new QToolButton(bar);
    next->setObjectName(QStringLiteral("teamToolbarNext"));
    next->setText(QStringLiteral("›"));
    next->setToolTip(tr("More teams"));
    next->setAutoRaise(true);
    next->setFixedSize(17, 26);
    next->hide();
    outer->addWidget(next);

    QScrollBar* horizontalBar = scroll->horizontalScrollBar();
    auto* animation = new QPropertyAnimation(horizontalBar, "value", horizontalBar);
    animation->setObjectName(QStringLiteral("teamStripScrollAnimation"));
    animation->setDuration(140);
    animation->setEasingCurve(QEasingCurve::OutCubic);
    connect(previous, &QToolButton::clicked, horizontalBar,
            [horizontalBar, animation] {
        animation->stop();
        horizontalBar->setValue(horizontalBar->value() - 90);
    });
    connect(next, &QToolButton::clicked, horizontalBar,
            [horizontalBar, animation] {
        animation->stop();
        horizontalBar->setValue(horizontalBar->value() + 90);
    });
    auto updateArrows = [horizontalBar, previous, next] {
        const bool overflow = horizontalBar->maximum() > horizontalBar->minimum();
        previous->setVisible(overflow);
        next->setVisible(overflow);
        previous->setEnabled(horizontalBar->value() > horizontalBar->minimum());
        next->setEnabled(horizontalBar->value() < horizontalBar->maximum());
    };
    connect(horizontalBar, &QScrollBar::rangeChanged, bar,
            [updateArrows](int, int) { updateArrows(); });
    connect(horizontalBar, &QScrollBar::valueChanged, bar,
            [updateArrows](int) { updateArrows(); });

    auto* add = new QToolButton(bar);
    add->setObjectName(QStringLiteral("teamToolbarAdd"));
    add->setIconSize(QSize(20, 20));
    add->setAutoRaise(true);
    add->setFixedSize(36, 28);
    add->setToolTip(tr("Add or browse conversations and teams"));
    add->setAccessibleName(tr("Add or browse conversations and teams"));
    add->setPopupMode(QToolButton::InstantPopup);
    auto* menu = new QMenu(add);
    auto* chats = menu->addAction(tr("Direct or group messages…"));
    chats->setObjectName(QStringLiteral("teamToolbarStartConversationAction"));
    connect(chats, &QAction::triggered, this, [this, chats] {
        startConversation(chats->property("accountId").toString());
    });
    auto* channels = menu->addAction(tr("Browse public channels…"));
    channels->setObjectName(QStringLiteral("teamToolbarBrowseChannelsAction"));
    connect(channels, &QAction::triggered, this, [this, channels] {
        showPublicChannels(channels->property("accountId").toString(),
                           channels->property("teamId").toString());
    });
    auto* teams = menu->addAction(tr("Add another team…"));
    teams->setObjectName(QStringLiteral("teamToolbarAddTeamAction"));
    connect(teams, &QAction::triggered, this, [this, teams] {
        addAnotherTeam(teams->property("accountId").toString());
    });

    auto* chatAccounts = new QMenu(menu);
    auto* channelTeams = new QMenu(menu);
    auto* teamAccounts = new QMenu(menu);
    connect(menu, &QMenu::aboutToShow, this,
            [this, chats, channels, teams, chatAccounts, channelTeams, teamAccounts] {
        const auto accountIds = tree_ ? tree_->visibleAccountRoots() : QStringList();
        const bool merged = accountIds.size() > 1;
        chatAccounts->clear();
        // QMenu::clear does not own the menuAction of a child QMenu.
        for (auto* submenu : channelTeams->findChildren<QMenu*>(QString(), Qt::FindDirectChildrenOnly))
            delete submenu;
        channelTeams->clear();
        teamAccounts->clear();
        const auto directAccount = tree_ && !merged ? tree_->boundAccountId() : QString();
        chats->setProperty("accountId", directAccount);
        channels->setProperty("accountId", directAccount);
        channels->setProperty("teamId", activeTeamId());
        teams->setProperty("accountId", directAccount);
        chats->setMenu(merged ? chatAccounts : nullptr);
        channels->setMenu(merged ? channelTeams : nullptr);
        teams->setMenu(merged ? teamAccounts : nullptr);
        if (!merged) {
            const auto* account = tree_ ? liveAccount(tree_->boundAccountId()) : nullptr;
            chats->setEnabled(account != nullptr);
            channels->setEnabled(account && !activeTeamId().isEmpty()
                && account->storage()->getTeamById(activeTeamId()));
            teams->setEnabled(account != nullptr);
            return;
        }

        for (const auto& accountId : accountIds) {
            const auto* account = liveAccount(accountId);
            if (!account) continue;
            const auto* record = account->record();
            QString label = record && !record->name.isEmpty() ? record->name : accountId;
            if (record && !record->loginName.isEmpty() && !record->serverBaseUrl.isEmpty())
                label += QStringLiteral(" — %1 (%2)").arg(record->loginName, record->serverBaseUrl);
            auto* chatAction = chatAccounts->addAction(label, this, [this, accountId] {
                startConversation(accountId);
            });
            chatAction->setProperty("accountId", accountId);
            auto* teamAction = teamAccounts->addAction(label, this, [this, accountId] {
                addAnotherTeam(accountId);
            });
            teamAction->setProperty("accountId", accountId);

            const auto& joinedTeams = account->storage()->teams;
            if (joinedTeams.empty()) continue;
            auto* accountTeams = channelTeams->addMenu(accountSubmenuLabel(label));
            accountTeams->menuAction()->setProperty("accountId", accountId);
            std::vector<const BackendTeam*> ordered;
            ordered.reserve(joinedTeams.size());
            for (const auto& entry : joinedTeams) ordered.push_back(&entry.second);
            std::sort(ordered.begin(), ordered.end(), [](const BackendTeam* a, const BackendTeam* b) {
                return teamLabel(*a).compare(teamLabel(*b), Qt::CaseInsensitive) < 0;
            });
            for (const auto* team : ordered) {
                const auto teamId = team->id;
                auto* action = accountTeams->addAction(teamLabel(*team), this, [this, accountId, teamId] {
                    showPublicChannels(accountId, teamId);
                });
                action->setProperty("accountId", accountId);
                action->setProperty("teamId", teamId);
            }
        }
        chats->setEnabled(!chatAccounts->isEmpty());
        channels->setEnabled(!channelTeams->isEmpty());
        teams->setEnabled(!teamAccounts->isEmpty());
    });
    add->setMenu(menu);
    outer->addWidget(add);

    // The legacy header selector is hidden, so its showEvent cannot attach.
    attachTree();
    rebuildTeamToolbar();
    refreshTeamToolbarIcons();
    return bar;
}

void TeamSelectorLabel::refreshTeamToolbarIcons()
{
    if (!_teamToolbar) {
        return;
    }

    // IconUtils returns pre-tinted pixmaps. Recreate them from each button's
    // current palette instead of reusing the initial dark/light snapshot.
    if (auto* add = _teamToolbar->findChild<QToolButton*>(
            QStringLiteral("teamToolbarAdd"))) {
        add->setIcon(IconUtils::tintedSymbolicIcon(
            QStringLiteral(":/icons/add"),
            add->palette().color(QPalette::ButtonText)));
    }
}

void TeamSelectorLabel::rebuildTeamToolbar()
{
    if (!_teamButtonsHost || !_teamButtonsLayout) return;
    if (merged()) {
        rebuildMergedToolbar();
        return;
    }
    if (mergedToolbar_) {
        mergedToolbar_ = false;
        _teamButtonsLayout->setSpacing(3);
        while (auto* item = _teamButtonsLayout->takeAt(0)) {
            if (auto* widget = item->widget()) { widget->hide(); widget->deleteLater(); }
            delete item;
        }
    }
    const int buttonHeight = std::max(28, _teamToolbar->fontMetrics().height() + 8);
    _teamToolbar->setFixedHeight(buttonHeight + 6);
    if (auto* scroll = _teamToolbar->findChild<QScrollArea*>(
            QStringLiteral("teamButtonScrollArea"))) {
        scroll->setFixedHeight(buttonHeight + 2);
    }

    std::vector<BackendTeam*> teams;
    if (tree_ && tree_->backendInstance()) {
        for (auto& entry : tree_->backendInstance()->getStorage().teams) {
            if (hasTeamRoot(entry.first)) teams.push_back(&entry.second);
        }
        std::sort(teams.begin(), teams.end(),
                  [](const BackendTeam* a, const BackendTeam* b) {
            return teamLabel(*a).compare(teamLabel(*b), Qt::CaseInsensitive) < 0;
        });
    }

    // Model rowsInserted can schedule several refreshes for a single team
    // admission. Preserve live buttons whenever membership/order is unchanged:
    // pending callbacks must never invalidate a button awaiting a mouse click.
    QStringList existingIds, desiredIds;
    for (int i = 0; i < _teamButtonsLayout->count(); ++i) {
        QWidget* widget = _teamButtonsLayout->itemAt(i)->widget();
        if (widget && !widget->property("teamId").toString().isEmpty()) {
            existingIds.push_back(widget->property("teamId").toString());
        }
    }
    for (const BackendTeam* team : teams) desiredIds.push_back(team->id);
    if (existingIds == desiredIds) {
        int minimumWidth = 0;
        for (int i = 0; i < _teamButtonsLayout->count(); ++i) {
            QWidget* widget = _teamButtonsLayout->itemAt(i)->widget();
            if (!widget) continue;
            minimumWidth += widget->width() + _teamButtonsLayout->spacing();
            if (auto* button = qobject_cast<QToolButton*>(widget)) {
                button->setFixedHeight(buttonHeight);
                const QString id = button->property("teamId").toString();
                for (const BackendTeam* team : teams) {
                    if (team->id != id) continue;
                    const QString label = teamLabel(*team);
                    const QString title = button->fontMetrics().elidedText(
                        label, Qt::ElideRight, 175);
                    button->setText(title);
                    button->setToolTip(label);
                    button->setAccessibleName(label);
                    button->setFixedWidth(std::max(
                        40, button->fontMetrics().horizontalAdvance(title) + 20));
                    break;
                }
            }
        }
        _teamButtonsHost->setMinimumWidth(std::max(1, minimumWidth));
        updateTeamToolbarSelection();
        return;
    }

    // Roots were genuinely added/removed. Retire old widgets after the current
    // event turn; ordinary selection never comes through this branch.
    while (QLayoutItem* item = _teamButtonsLayout->takeAt(0)) {
        if (QWidget* widget = item->widget()) {
            widget->hide();
            widget->deleteLater();
        }
        delete item;
    }
    int totalWidth = 0;
    for (BackendTeam* team : teams) {
        if (totalWidth) {
            auto* divider = new TeamDivider(_teamButtonsHost);
            divider->setObjectName(QStringLiteral("teamToolbarSeparator"));
            divider->installEventFilter(this);
            divider->setFixedSize(9, 28);
            _teamButtonsLayout->addWidget(divider);
            totalWidth += 9 + _teamButtonsLayout->spacing();
        }
        const QString id = team->id;
        const QString name = teamLabel(*team);
        auto* button = new TeamPillButton(_teamButtonsHost);
        button->setObjectName(QStringLiteral("teamToolbarTeamButton"));
        button->setProperty("teamId", id);
        button->installEventFilter(this);
        const QString title = button->fontMetrics().elidedText(
            name, Qt::ElideRight, 175);
        button->setText(title);
        button->setToolTip(name);
        button->setAccessibleName(name);
        button->setCheckable(true);
        button->setChecked(id == activeTeamId_);
        button->setFixedSize(
            std::max(40, button->fontMetrics().horizontalAdvance(title) + 20), buttonHeight);
        connect(button, &QToolButton::clicked, this,
                [this, id] { setActiveTeam(id, true); });
        _teamButtonsLayout->addWidget(button);
        totalWidth += button->width() + _teamButtonsLayout->spacing();
        if (id == activeTeamId_) {
            // Rebuilding after a team switch must reveal the selected
            // button, even if the row extends beyond the viewport.
            QPointer<QToolButton> selected(button);
            QPointer<QScrollArea> scroll = _teamToolbar->findChild<QScrollArea*>(
                QStringLiteral("teamButtonScrollArea"));
            if (scroll) {
                QTimer::singleShot(0, scroll, [scroll, selected] {
                    if (scroll && selected) {
                        scroll->ensureWidgetVisible(selected);
                    }
                });
            }
        }
    }
    _teamButtonsHost->setMinimumWidth(std::max(1, totalWidth));
    _teamButtonsHost->adjustSize();
}

void TeamSelectorLabel::updateTeamToolbarSelection()
{
    if (!_teamButtonsHost) return;
    if (merged()) {
        for (int i = 0; i < _teamButtonsLayout->count(); ++i) {
            auto* button = qobject_cast<QToolButton*>(_teamButtonsLayout->itemAt(i)->widget());
            if (!button) continue;
            button->setChecked(tree_->selectedTeamForAccount(button->property("accountId").toString())
                               == button->property("teamId").toString());
            button->update();
        }
        return;
    }
    QToolButton* selected = nullptr;
    for (auto* button : _teamButtonsHost->findChildren<QToolButton*>(
             QStringLiteral("teamToolbarTeamButton"))) {
        const bool active = button->property("teamId").toString() == activeTeamId_;
        if (button->isChecked() != active) {
            button->setChecked(active);
        }
        button->update();
        if (active) selected = button;
    }
    if (!selected || !_teamToolbar) return;
    if (auto* scroll = _teamToolbar->findChild<QScrollArea*>(
            QStringLiteral("teamButtonScrollArea"))) {
        QPointer<QToolButton> safeButton(selected);
        QPointer<QScrollArea> safeScroll(scroll);
        QTimer::singleShot(0, scroll, [safeButton, safeScroll] {
            if (safeButton && safeScroll) safeScroll->ensureWidgetVisible(safeButton);
        });
    }
}

void TeamSelectorLabel::showEvent(QShowEvent* event)
{
    QToolButton::showEvent(event);
    attachTree();
}

void TeamSelectorLabel::changeEvent(QEvent* event)
{
    QToolButton::changeEvent(event);
    if (event && (event->type() == QEvent::PaletteChange
                  || event->type() == QEvent::FontChange
                  || event->type() == QEvent::ApplicationFontChange
                  || event->type() == QEvent::ApplicationPaletteChange
                  || event->type() == QEvent::StyleChange)) {
        // The toolbar is detached from this hidden controller's own layout.
        // Rebuild after Qt finishes propagating the new application palette.
        QTimer::singleShot(0, this, [this] {
            rebuildTeamToolbar();
            refreshTeamToolbarIcons();
        });
    }
}

bool TeamSelectorLabel::eventFilter(QObject* watched, QEvent* event)
{
    auto* widget = qobject_cast<QWidget*>(watched);
    auto* scroll = _teamToolbar ? _teamToolbar->findChild<QScrollArea*>(
        QStringLiteral("teamButtonScrollArea")) : nullptr;
    const bool onStrip = widget && scroll
        && (widget == scroll || widget == scroll->viewport() || scroll->isAncestorOf(widget));
    if (onStrip && event && event->type() == QEvent::Wheel) {
        auto* wheel = static_cast<QWheelEvent*>(event);
        auto* bar = scroll->horizontalScrollBar();
        auto* animation = bar->findChild<QPropertyAnimation*>(QStringLiteral("teamStripScrollAnimation"));
        const QPoint pixels = wheel->pixelDelta();
        const QPoint angles = wheel->angleDelta();
        const int delta = !pixels.isNull() ? (pixels.x() ? pixels.x() : pixels.y())
            : (angles.x() ? angles.x() : angles.y());
        if (delta && bar->maximum() > bar->minimum()) {
            if (!pixels.isNull()) {
                if (animation) animation->stop();
                bar->setValue(bar->value() - delta);
            } else {
                const int base = animation && animation->state() == QAbstractAnimation::Running
                    ? animation->endValue().toInt() : bar->value();
                const int step = std::max(1, qRound(qAbs(delta) * 90.0 / 120.0));
                const int target = qBound(bar->minimum(), base + (delta > 0 ? -step : step), bar->maximum());
                if (animation) {
                    animation->stop();
                    if (target != bar->value()) {
                        animation->setStartValue(bar->value());
                        animation->setEndValue(target);
                        animation->start();
                    }
                } else {
                    bar->setValue(target);
                }
            }
            wheel->accept();
            return true;
        }
        // Never let the wheel change a checked team, even without overflow.
        wheel->accept();
        return true;
    }
    if (onStrip && event && event->type() == QEvent::ContextMenu) {
        auto* context = static_cast<QContextMenuEvent*>(event);
        showTeamMenu(context->globalPos());
        context->accept();
        return true;
    }
    if (watched == _teamToolbar && event
        && (event->type() == QEvent::PaletteChange
            || event->type() == QEvent::ApplicationPaletteChange
            || event->type() == QEvent::StyleChange)) {
        // The detached toolbar receives its own palette events; the hidden
        // TeamSelectorLabel controller is not a parent of these buttons.
        QTimer::singleShot(0, this, [this] { rebuildTeamToolbar(); refreshTeamToolbarIcons(); });
    }
    return QToolButton::eventFilter(watched, event);
}

void TeamSelectorLabel::paintEvent(QPaintEvent* event)
{
    QToolButton::paintEvent(event);

    QStyleOptionToolButton option;
    initStyleOption(&option);
    const QRect textRect = style()->subControlRect(
        QStyle::CC_ToolButton, &option, QStyle::SC_ToolButton, this);
    const QRect actualTextRect = fontMetrics().boundingRect(
        textRect, Qt::AlignCenter | Qt::TextShowMnemonic, text());
    if (actualTextRect.isEmpty()) {
        return;
    }

    const int x = actualTextRect.left();
    const int y = actualTextRect.bottom() + 1;
    QPen pen(palette().color(QPalette::ButtonText));
    pen.setStyle(Qt::DotLine);
    pen.setWidthF(1.0);

    QPainter painter(this);
    painter.setOpacity(underMouse() ? 0.8 : 0.45);
    painter.setPen(pen);
    painter.drawLine(x, y, actualTextRect.right(), y);
}

void TeamSelectorLabel::attachTree()
{
    auto* tree = window()
        ? window()->findChild<ChannelTree*>(QStringLiteral("channelList"))
        : nullptr;
    if (!tree) {
        QTimer::singleShot(0, this, [this] { attachTree(); });
        return;
    }
    if (tree_ == tree) {
        refreshTeams();
        return;
    }

    tree_ = tree;

    auto refreshLater = [this] {
        if (refreshScheduled_) return;
        refreshScheduled_ = true;
        QTimer::singleShot(0, this, [this] {
            refreshScheduled_ = false;
            refreshTeams();
            rebuildTeamToolbar();
        });
    };
    connect(tree_->model(), &QAbstractItemModel::rowsInserted,
            this, [refreshLater] { refreshLater(); });
    connect(tree_->model(), &QAbstractItemModel::rowsRemoved,
            this, [refreshLater] { refreshLater(); });
    connect(tree_->model(), &QAbstractItemModel::rowsMoved,
            this, [refreshLater] { refreshLater(); });
    connect(tree_->model(), &QAbstractItemModel::modelReset,
            this, [refreshLater] { refreshLater(); });
    connect(tree_, &QObject::destroyed, this, [this] { tree_ = nullptr; });

    refreshTeams();
}

bool TeamSelectorLabel::hasTeamRoot(const QString& teamId) const
{
    if (!tree_ || teamId.isEmpty()) {
        return false;
    }
    for (int i = 0; i < tree_->topLevelItemCount(); ++i) {
        SidebarTreeNode* item = tree_->topLevelItem(i);
        if (item
            && item->data(ChannelTree::ItemKindRole).toInt()
                == ChannelTree::TeamItemKind
            && tree_->accountVisible(item->data(SidebarItem::AccountIdRole).toString())
            && item->data(ChannelTree::ItemTeamIdRole).toString() == teamId) {
            return true;
        }
    }
    return false;
}

void TeamSelectorLabel::refreshPresentation()
{
    attachTree();
    rebuildTeamToolbar();
}

void TeamSelectorLabel::refreshTeams()
{
    if (!tree_) {
        return;
    }
    if (merged()) {
        refreshMergedTeams();
        return;
    }
    Backend* backend = tree_->backendInstance();
    if (!backend) {
        tree_->setRootIndex(QModelIndex());
        setText(tr("Team"));
        rebuildTeamToolbar();
        return;
    }

    QString firstRootId;
    for (int i = 0; i < tree_->topLevelItemCount(); ++i) {
        SidebarTreeNode* item = tree_->topLevelItem(i);
        if (!item
            || item->data(ChannelTree::ItemKindRole).toInt()
                != ChannelTree::TeamItemKind) {
            continue;
        }
        if (!tree_->accountVisible(item->data(SidebarItem::AccountIdRole).toString()))
            continue;
        item->setFlags(item->flags() & ~Qt::ItemIsSelectable);
        // Older selector code hid inactive top-level roots. rootIndex now scopes
        // the view instead, so every logical team root must remain addressable.
        tree_->setNodeHidden(item, false);
        if (firstRootId.isEmpty()) {
            firstRootId = item->data(ChannelTree::ItemTeamIdRole).toString();
        }
    }

    if (firstRootId.isEmpty()) {
        tree_->setRootIndex(QModelIndex());
        setText(tr("Team"));
        rebuildTeamToolbar();
        return;
    }

    if (!pendingJoinedTeamId_.isEmpty() && pendingJoinedAccountId_ == tree_->boundAccountId()
        && hasTeamRoot(pendingJoinedTeamId_)) {
        const QString joined = pendingJoinedTeamId_;
        pendingJoinedTeamId_.clear();
        pendingJoinedAccountId_.clear();
        preferredTeamId_.clear();
        setActiveTeam(joined, true);
        return;
    }

    const QString accountSelection = tree_->selectedTeamForAccount(tree_->boundAccountId());
    if (!accountSelection.isEmpty() && hasTeamRoot(accountSelection)) {
        setActiveTeam(accountSelection, false);
        return;
    }
    const QString saved = MLOptions::instance()->value<QString>(QStringLiteral("sidebar/active_team/") + tree_->boundAccountId());
    if (!saved.isEmpty() && hasTeamRoot(saved)) {
        setActiveTeam(saved, false);
        return;
    }
    if (!activeTeamId_.isEmpty() && hasTeamRoot(activeTeamId_)) {
        setActiveTeam(activeTeamId_, false);
        return;
    }

    if (!preferredTeamId_.isEmpty() && hasTeamRoot(preferredTeamId_)) {
        const QString preferred = preferredTeamId_;
        preferredTeamId_.clear();
        setActiveTeam(preferred, false);
        return;
    }

    preferredTeamId_.clear();
    setActiveTeam(firstRootId, false);
}

bool TeamSelectorLabel::setActiveTeam(const QString& teamId, bool persist)
{
    if (!tree_ || teamId.isEmpty() || !hasTeamRoot(teamId)) {
        return false;
    }
    Backend* backend = tree_->backendInstance();
    BackendTeam* team = backend ? backend->getStorage().getTeamById(teamId) : nullptr;
    if (!backend || !team) {
        return false;
    }

    QModelIndex rootIndex;
    for (int i = 0; i < tree_->topLevelItemCount(); ++i) {
        SidebarTreeNode* item = tree_->topLevelItem(i);
        if (!item
            || item->data(ChannelTree::ItemKindRole).toInt()
                != ChannelTree::TeamItemKind) {
            continue;
        }
        if (!tree_->accountVisible(item->data(SidebarItem::AccountIdRole).toString()))
            continue;
        tree_->setNodeHidden(item, false);
        if (item->data(ChannelTree::ItemTeamIdRole).toString() == teamId) {
            rootIndex = tree_->model()->index(i, 0, QModelIndex());
        }
    }
    if (!rootIndex.isValid()) {
        return false;
    }

    SidebarTreeNode* current = tree_->currentItem();
    if (current
        && current->data(ChannelTree::ItemTeamIdRole).toString() != teamId) {
        tree_->setCurrentItem(nullptr);
    }

    activeTeamId_ = teamId;
    tree_->setSelectedTeamForAccount(tree_->boundAccountId(), teamId);
    preferredTeamId_.clear();
    tree_->setProperty("_mmqt_active_team_id", teamId);

    // Make the team node the QTreeView root instead of trying to paint it away.
    // Its category children become the visual top level while all existing
    // Team node parentage remains intact for sidebar state and DnD.
    tree_->setRootIndex(rootIndex);

    setText(teamLabel(*team));
    setToolTip(tr("Switch team"));
    if (persist) {
        MLOptions::instance()->setValue(
            QString::fromLatin1(ActiveTeamSetting), activeTeamId_);
        MLOptions::instance()->setValue(QStringLiteral("sidebar/active_team/") + tree_->boundAccountId(), teamId);
    }
    tree_->viewport()->update();
    updateTeamToolbarSelection();
    return true;
}

bool TeamSelectorLabel::merged() const
{
    return tree_ && tree_->visibleAccountRoots().size() > 1;
}

QStringList TeamSelectorLabel::teamsForAccount(const QString& accountId) const
{
    QStringList ids;
    auto* account = liveAccount(accountId);
    if (!account) return ids;
    const auto& roots = tree_->sidebarModel()->teamRows();
    for (auto it = roots.cbegin(); it != roots.cend(); ++it) {
        if (it.key().first == accountId && account->storage()->getTeamById(it.key().second))
            ids.append(it.key().second);
    }
    std::sort(ids.begin(), ids.end(), [account](const QString& a, const QString& b) {
        const int order = teamLabel(*account->storage()->getTeamById(a)).compare(
            teamLabel(*account->storage()->getTeamById(b)), Qt::CaseInsensitive);
        return order == 0 ? a < b : order < 0;
    });
    return ids;
}

bool TeamSelectorLabel::selectMergedTeam(const QString& accountId, const QString& teamId, bool persist)
{
    if (!merged() || !teamsForAccount(accountId).contains(teamId)
        || !tree_->setSelectedTeamForAccount(accountId, teamId))
        return false;
    if (persist)
        MLOptions::instance()->setValue(QStringLiteral("sidebar/active_team/") + accountId, teamId);
    updateTeamToolbarSelection();
    return true;
}

void TeamSelectorLabel::refreshMergedTeams()
{
    tree_->setRootIndex(QModelIndex());
    activeTeamId_.clear();
    for (const auto& accountId : tree_->visibleAccountRoots()) {
        const auto ids = teamsForAccount(accountId);
        if (ids.isEmpty()) continue;
        QString selected = tree_->selectedTeamForAccount(accountId);
        bool persist = false;
        if (pendingJoinedAccountId_ == accountId && ids.contains(pendingJoinedTeamId_)) {
            selected = pendingJoinedTeamId_;
            pendingJoinedAccountId_.clear();
            pendingJoinedTeamId_.clear();
            persist = true;
        }
        if (!ids.contains(selected))
            selected = MLOptions::instance()->value<QString>(QStringLiteral("sidebar/active_team/") + accountId);
        if (!ids.contains(selected))
            selected = ids.first();
        selectMergedTeam(accountId, selected, persist);
    }
}

void TeamSelectorLabel::showTeamMenu(const QPoint& position)
{
    if (!tree_ || !_teamToolbar) return;
    auto* menu = new QMenu(_teamToolbar);
    menu->setObjectName(QStringLiteral("teamToolbarSelectionMenu"));
    connect(menu, &QMenu::aboutToHide, menu, &QObject::deleteLater);
    const QStringList accountIds = merged() ? tree_->visibleAccountRoots()
        : QStringList{tree_->boundAccountId()};
    for (const auto& accountId : accountIds) {
        auto* account = liveAccount(accountId);
        const auto ids = teamsForAccount(accountId);
        if (!account || ids.isEmpty()) continue;
        const auto* record = account->record();
        const QString label = record && !record->name.isEmpty() ? record->name : accountId;
        auto* sub = merged() ? menu->addMenu(accountSubmenuLabel(label)) : menu;
        auto* group = new QActionGroup(sub);
        group->setExclusive(true);
        for (const auto& id : ids) {
            auto* action = sub->addAction(teamLabel(*account->storage()->getTeamById(id)));
            action->setCheckable(true);
            action->setChecked((merged() ? tree_->selectedTeamForAccount(accountId) : activeTeamId_) == id);
            action->setProperty("accountId", accountId);
            action->setProperty("teamId", id);
            group->addAction(action);
            connect(action, &QAction::triggered, this, [this, accountId, id] {
                if (merged())
                    selectMergedTeam(accountId, id, true);
                else if (tree_ && tree_->boundAccountId() == accountId)
                    setActiveTeam(id, true);
            });
        }
    }
    if (!menu->isEmpty())
        menu->popup(position);
    else
        delete menu;
}

void TeamSelectorLabel::rebuildMergedToolbar()
{
    const int height = std::max(28, _teamToolbar->fontMetrics().height() + 8);
    _teamToolbar->setFixedHeight(height + 6);
    if (auto* scroll = _teamToolbar->findChild<QScrollArea*>(QStringLiteral("teamButtonScrollArea")))
        scroll->setFixedHeight(height + 2);
    const auto accounts = tree_->visibleAccountRoots();
    QVector<QPair<QString, QString>> desired, existing;
    bool multipleTeams = false;
    for (const auto& accountId : accounts) {
        const auto ids = teamsForAccount(accountId);
        multipleTeams |= ids.size() > 1;
        for (const auto& id : ids) desired.append(qMakePair(accountId, id));
    }
    for (int i = 0; i < _teamButtonsLayout->count(); ++i) {
        if (auto* button = qobject_cast<QToolButton*>(_teamButtonsLayout->itemAt(i)->widget()))
            existing.append(qMakePair(button->property("accountId").toString(),
                                      button->property("teamId").toString()));
    }
    if (!mergedToolbar_ || existing != desired) {
        mergedToolbar_ = true;
        while (auto* item = _teamButtonsLayout->takeAt(0)) {
            if (auto* widget = item->widget()) { widget->hide(); widget->deleteLater(); }
            delete item;
        }
        for (const auto& key : desired) {
            auto* button = new TeamPillButton(_teamButtonsHost);
            button->setObjectName(QStringLiteral("teamToolbarTeamButton"));
            button->setProperty("accountId", key.first);
            button->setProperty("teamId", key.second);
            button->setCheckable(true);
            button->installEventFilter(this);
            connect(button, &QToolButton::clicked, this, [this, key] {
                selectMergedTeam(key.first, key.second, true);
                updateTeamToolbarSelection();
            });
            _teamButtonsLayout->addWidget(button);
        }
    }
    const int spacing = std::max(8, 2 * _teamToolbar->fontMetrics().horizontalAdvance(QLatin1Char(' ')));
    _teamButtonsLayout->setSpacing(spacing);
    int width = 0;
    for (int i = 0; i < _teamButtonsLayout->count(); ++i) {
        auto* button = qobject_cast<QToolButton*>(_teamButtonsLayout->itemAt(i)->widget());
        if (!button) continue;
        const auto accountId = button->property("accountId").toString();
        auto* account = liveAccount(accountId);
        auto* team = account ? account->storage()->getTeamById(button->property("teamId").toString()) : nullptr;
        if (!team) continue;
        const QString name = teamLabel(*team);
        const auto* record = account->record();
        button->setToolTip((record && !record->name.isEmpty() ? record->name : accountId)
                           + QStringLiteral(" — ") + name);
        button->setAccessibleName(button->toolTip());
        button->setText(button->fontMetrics().elidedText(name, Qt::ElideRight, 175));
        const int index = accounts.indexOf(accountId);
        const bool dark = button->palette().color(QPalette::Base).lightness() < 128;
        const QColor tint = multipleTeams ? QColor::fromHsl((index * 137 + 205) % 360, 175, dark ? 185 : 88) : QColor();
        button->setProperty("teamColor", tint);
        QFont bold = button->font();
        bold.setBold(true);
        button->setFixedSize(std::max(40, QFontMetrics(bold).horizontalAdvance(button->text()) + 20), height);
        width += button->width();
    }
    width += std::max(0, static_cast<int>(desired.size()) - 1) * spacing;
    _teamButtonsHost->setMinimumWidth(std::max(1, width));
    _teamButtonsHost->adjustSize();
    updateTeamToolbarSelection();
}

Account* TeamSelectorLabel::liveAccount(const QString& accountId) const
{
    if (!tree_ || accountId.isEmpty() || !tree_->accountVisible(accountId))
        return nullptr;
    auto* account = tree_->accountForId(accountId);
    auto* session = tree_->backendForAccount(accountId);
    return account && session && account->backend() == session ? account : nullptr;
}

void TeamSelectorLabel::startConversation(const QString& accountId)
{
    if (auto* account = liveAccount(accountId))
        UserSearchDialog::showConversationPicker(*account, tree_);
}

void TeamSelectorLabel::showPublicChannels(const QString& accountId, const QString& teamId)
{
    auto* account = liveAccount(accountId);
    auto* team = account ? account->storage()->getTeamById(teamId) : nullptr;
    if (team)
        TeamChannelsListDialog::showForTeam(*account, *team, tree_);
}

void TeamSelectorLabel::addAnotherTeam(const QString& accountId)
{
    auto* account = liveAccount(accountId);
    if (!account) return;
    QPointer<TeamSelectorLabel> guard(this);
    const QPointer<Backend> session(account->backend());
    session->retrieveJoinableTeams(
        [guard, session, accountId](QJsonArray response) {
            auto* live = guard ? guard->liveAccount(accountId) : nullptr;
            if (!live || !session || live->backend() != session.data())
                return;

            Backend& backend = *session;
            QVector<QPair<QString, QString>> choices;
            choices.reserve(response.size());
            for (const QJsonValue& value : response) {
                const QJsonObject object = value.toObject();
                const QString id = object.value(QStringLiteral("id")).toString();
                if (id.isEmpty() || backend.getStorage().getTeamById(id)) {
                    continue;
                }
                if (object.value(QStringLiteral("delete_at")).toVariant().toULongLong() != 0) {
                    continue;
                }
                choices.push_back(qMakePair(joinableTeamLabel(object), id));
            }

            std::sort(choices.begin(), choices.end(),
                      [](const auto& lhs, const auto& rhs) {
                return lhs.first.compare(rhs.first, Qt::CaseInsensitive) < 0;
            });

            if (choices.isEmpty()) {
                QMessageBox::information(guard, guard->tr("Add team"),
                                         guard->tr("No additional public teams are available."));
                return;
            }

            QStringList labels;
            labels.reserve(choices.size());
            for (const auto& choice : choices) {
                labels.push_back(choice.first);
            }

            bool accepted = false;
            const QString selected = QInputDialog::getItem(
                guard, guard->tr("Add team"), guard->tr("Team:"),
                labels, 0, false, &accepted);
            const int index = labels.indexOf(selected);
            if (!accepted || index < 0) {
                return;
            }

            // The dialog runs a nested event loop. Never submit on a retired
            // session or an account that disappeared from the visible View.
            auto* current = guard ? guard->liveAccount(accountId) : nullptr;
            if (!current || !session || current->backend() != session.data())
                return;
            const auto teamId = choices.at(index).second;
            if (guard->tree_->accountVisible(accountId)) {
                guard->pendingJoinedAccountId_ = accountId;
                guard->pendingJoinedTeamId_ = teamId;
            }
            session->joinTeam(teamId);
        });
}

} // namespace Mattermost
