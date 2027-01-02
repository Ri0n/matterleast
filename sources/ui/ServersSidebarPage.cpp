#include "WorkProfileEditor.h"
#include "ui/ThemeIconWidgets.h"
#include "ServersSidebarPage.h"

#include <algorithm>
#include <utility>

#include <QAbstractItemView>
#include <QApplication>
#include <QFrame>
#include <QIcon>
#include <QPainter>
#include <QMouseEvent>
#include <QHelpEvent>
#include <QToolTip>
#include <QPixmap>
#include <QStyledItemDelegate>
#include <QStyle>
#include <QStyleOptionViewItem>
#include <functional>
#include "ui/IconUtils.h"
#include "ui/FocusColor.h"
#include <QPointer>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QItemSelectionModel>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QSignalBlocker>
#include <QToolButton>
#include <QTreeView>
#include <QVBoxLayout>

#include "backend/AccountManager.h"
#include "backend/Account.h"
#include "workspaces/WorkspaceLayout.h"
#include "workspaces/WorkspaceTreeModel.h"

namespace Mattermost {
namespace {

class ServersTree final : public QTreeView
{
public:
    using QTreeView::QTreeView;

protected:
    bool viewportEvent(QEvent* event) override
    {
        // Qt sets MouseOver on individual cells after drawRow begins.
        if (event->type() == QEvent::MouseMove)
            _mouseY = static_cast<QMouseEvent*>(event)->pos().y();
        else if (event->type() == QEvent::Leave)
            _mouseY = -1;
        return QTreeView::viewportEvent(event);
    }

    void drawRow(QPainter* painter, const QStyleOptionViewItem& option,
                 const QModelIndex& index) const override
    {
        auto row = option;
        row.state &= ~QStyle::State_HasFocus;
        row.palette = viewport()->palette();
        const auto& colors = selectionColors();
        QColor fill, ink;
        const bool selected = selectionModel()->isSelected(index);
        if (selected) {
            fill = colors.sidebarSelected.isValid() ? colors.sidebarSelected : colors.menu;
            ink = colors.sidebarSelectedText.isValid() ? colors.sidebarSelectedText : colors.menuText;
            if (!fill.isValid()) {
                fill = row.palette.highlight().color();
                ink = row.palette.highlightedText().color();
            }
        } else if (isEnabled() && _mouseY >= row.rect.top() && _mouseY <= row.rect.bottom() && _mouseY >= 0) {
            fill = colors.sidebarHover.isValid() ? colors.sidebarHover : colors.hoverFill(31);
            ink = colors.sidebarHoverText;
            if (!fill.isValid()) {
                fill = row.palette.highlight().color();
                fill.setAlphaF(0.12f);
            }
        }
        const QRect bounds(0, row.rect.top(), viewport()->width(), row.rect.height());
        if (selected && colors.sidebarSelected.isValid())
            paintSidebarSelection(*painter, bounds, fill, row.palette.highlight().color());
        else if (fill.isValid())
            painter->fillRect(bounds, fill);
        if (ink.isValid())
            row.palette.setColor(QPalette::Text, ink);
        QTreeView::drawRow(painter, row, index);
    }

private:
    int _mouseY = -1;
};

// Keep the QtCore model independent of the Widgets presentation. Its
// ConnectionStateRole also lets a future QML tree render the same state.
class ServerStatusDelegate final : public QStyledItemDelegate
{
public:
    using Action = std::function<void(const QModelIndex&)>;
    explicit ServerStatusDelegate(Action edit, Action connectOrDisconnect,
                                  QObject* parent)
        : QStyledItemDelegate(parent), _edit(std::move(edit)),
          _connectOrDisconnect(std::move(connectOrDisconnect))
    {
    }

    static AccountConnectionState connectionState(const QModelIndex& index)
    {
        return static_cast<AccountConnectionState>(
            index.data(WorkspaceTreeModel::ConnectionStateRole).toInt());
    }

    static bool canToggleConnection(const QModelIndex& index)
    {
        switch (connectionState(index)) {
        case AccountConnectionState::Connected:
        case AccountConnectionState::Disconnected:
        case AccountConnectionState::Unavailable:
        case AccountConnectionState::AuthenticationRequired:
            return true;
        default:
            return false;
        }
    }

    static bool showStatus(AccountConnectionState state)
    {
        return state == AccountConnectionState::Unavailable
            || state == AccountConnectionState::AuthenticationRequired;
    }

    void paint(QPainter* painter, const QStyleOptionViewItem& option,
               const QModelIndex& index) const override
    {
        QStyleOptionViewItem decorated(option);
        initStyleOption(&decorated, index);
        decorated.state &= ~(QStyle::State_Selected | QStyle::State_MouseOver | QStyle::State_HasFocus);
        const int kind = index.data(WorkspaceTreeModel::NodeKindRole).toInt();
        const bool account = kind == WorkspaceTreeModel::AccountNode;
        if (account) {
            const auto state = connectionState(index);
            if (showStatus(state)) {
                decorated.text.append(QChar::LineSeparator);
                decorated.text.append(index.data(WorkspaceTreeModel::StatusRole).toString().simplified());
            }
            QColor color;
            switch (state) {
            case AccountConnectionState::Connected:
                color = QColor(38, 165, 102); break;
            case AccountConnectionState::Connecting:
            case AccountConnectionState::SetupRequired:
                color = QColor(217, 150, 33); break;
            case AccountConnectionState::Unavailable:
            case AccountConnectionState::AuthenticationRequired:
                color = QColor(199, 79, 68); break;
            case AccountConnectionState::Disconnected:
                color = option.palette.color(QPalette::Mid); break;
            }
            QPixmap marker(21, 21);
            marker.fill(Qt::transparent);
            {
                QPainter icon(&marker);
                icon.setRenderHint(QPainter::Antialiasing);
                icon.scale(1.5, 1.5);
                icon.setPen(QPen(color, 1.5));
                icon.setBrush(state == AccountConnectionState::Disconnected
                    ? Qt::NoBrush : QBrush(color));
                icon.drawEllipse(QRectF(2.5, 2.5, 9, 9));
                if (state == AccountConnectionState::Connected) {
                    icon.setPen(QPen(Qt::white, 1.5, Qt::SolidLine,
                                     Qt::RoundCap, Qt::RoundJoin));
                    icon.drawLine(QPointF(4.5, 7), QPointF(6.5, 9));
                    icon.drawLine(QPointF(6.5, 9), QPointF(10, 5.5));
                }
            }
            decorated.icon = QIcon(marker);
            decorated.decorationSize = QSize(21, 21);
            decorated.features |= QStyleOptionViewItem::HasDecoration;
        }
        if (account)
            decorated.rect.adjust(0, 0, -2 * ActionHitWidth, 0);
        QStyle* style = decorated.widget ? decorated.widget->style()
                                        : QApplication::style();
        style->drawControl(QStyle::CE_ItemViewItem, &decorated, painter,
                           decorated.widget);
        if (!account)
            return;

        const auto draw = [&](int slot, const QString& path, bool enabled) {
            const QRect hit = actionRect(option.rect, slot);
            const QRect iconRect(hit.center().x() - ActionExtent / 2,
                                 hit.center().y() - ActionExtent / 2,
                                 ActionExtent, ActionExtent);
            painter->save();
            painter->setOpacity(painter->opacity() *
                (enabled ? (option.state.testFlag(QStyle::State_MouseOver)
                    ? 1.0 : 0.48) : 0.22));
            IconUtils::tintedSymbolicIcon(
                path, option.palette.color(QPalette::Text)).paint(painter, iconRect);
            painter->restore();
        };
        // Settings are anchored to the right edge, exactly like the category
        // accessory slot. Connection control occupies the adjacent slot.
        draw(0, QStringLiteral(":/icons/menu-settings"), true);
        draw(1, QStringLiteral(":/icons/menu-power"), canToggleConnection(index));
    }

    bool editorEvent(QEvent* event, QAbstractItemModel*,
                     const QStyleOptionViewItem& option,
                     const QModelIndex& index) override
    {
        if (index.data(WorkspaceTreeModel::NodeKindRole).toInt()
            != WorkspaceTreeModel::AccountNode)
            return false;
        if (event->type() != QEvent::MouseButtonPress
            && event->type() != QEvent::MouseButtonRelease
            && event->type() != QEvent::MouseButtonDblClick)
            return false;
        const auto* mouse = static_cast<QMouseEvent*>(event);
        if (mouse->button() != Qt::LeftButton)
            return false;
        if (actionRect(option.rect, 0).contains(mouse->pos())) {
            if (event->type() == QEvent::MouseButtonRelease && _edit)
                _edit(index);
            return true;
        }
        if (actionRect(option.rect, 1).contains(mouse->pos())) {
            if (event->type() == QEvent::MouseButtonRelease
                && canToggleConnection(index) && _connectOrDisconnect)
                _connectOrDisconnect(index);
            return true;
        }
        return false;
    }

    bool helpEvent(QHelpEvent* event, QAbstractItemView* view,
                   const QStyleOptionViewItem& option,
                   const QModelIndex& index) override
    {
        if (index.data(WorkspaceTreeModel::NodeKindRole).toInt()
            == WorkspaceTreeModel::AccountNode) {
            QString label;
            if (actionRect(option.rect, 0).contains(event->pos()))
                label = QObject::tr("Edit server");
            else if (actionRect(option.rect, 1).contains(event->pos())) {
                const auto state = connectionState(index);
                if (state == AccountConnectionState::Connected)
                    label = QObject::tr("Disconnect");
                else if (canToggleConnection(index) && state != AccountConnectionState::AuthenticationRequired)
                    label = QObject::tr("Connect");
                else
                    label = QObject::tr("Enter credentials in server settings");
            }
            if (!label.isEmpty()) {
                QToolTip::showText(event->globalPos(), label, view);
                return true;
            }
            if (event->type() == QEvent::ToolTip) {
                // Diagnostics may contain server-provided text.
                const auto text = index.data(Qt::ToolTipRole).toString().toHtmlEscaped()
                    .replace(QLatin1Char('\n'), QStringLiteral("<br/>"));
                QToolTip::showText(event->globalPos(), QStringLiteral("<qt>%1</qt>").arg(text), view);
                return true;
            }
        }
        return QStyledItemDelegate::helpEvent(event, view, option, index);
    }

    QSize sizeHint(const QStyleOptionViewItem& option,
                   const QModelIndex& index) const override
    {
        QSize hint = QStyledItemDelegate::sizeHint(option, index);
        const bool status = index.data(WorkspaceTreeModel::NodeKindRole).toInt() == WorkspaceTreeModel::AccountNode
            && showStatus(connectionState(index));
        hint.setHeight(qMax(30, status ? option.fontMetrics.lineSpacing() * 2 + 8 : hint.height()));
        return hint;
    }
private:
    static constexpr int ActionExtent = 20;
    static constexpr int ActionHitWidth = 30;
    static QRect actionRect(const QRect& row, int slot)
    {
        return QRect(row.right() - (slot + 1) * ActionHitWidth + 1, row.top(),
                     ActionHitWidth, row.height());
    }
    Action _edit;
    Action _connectOrDisconnect;
};

// Edits are staged in a plain WorkspaceLayout and committed only once on
// acceptance. No view reparenting, Backend restart, or keyring action can be
// triggered by an intermediate checkbox edit.
class WorkspaceLayoutDialog final : public QDialog
{
public:
    explicit WorkspaceLayoutDialog(AccountManager& manager, QWidget* parent)
        : QDialog(parent), _manager(manager), _draft(manager.layout())
    {
        setWindowTitle(tr("Server layout"));
        resize(520, 680);
        auto* outer = new QVBoxLayout(this);
        auto* description = new QLabel(
            tr("Profiles define which servers stay connected together. "
               "Views choose the visible subset and preserve their own tabs."), this);
        description->setWordWrap(true);
        outer->addWidget(description);

        auto* profileGroup = new QGroupBox(tr("Connection profile"), this);
        auto* profileLayout = new QVBoxLayout(profileGroup);
        auto* profileRow = new QHBoxLayout;
        _profiles = new QComboBox(this);
        _profiles->setObjectName(QStringLiteral("serverLayoutProfiles"));
        profileRow->addWidget(new QLabel(tr("Profile"), this));
        profileRow->addWidget(_profiles, 1);
        auto* addProfile = new ThemeToolButton(this);
        addProfile->setText(QStringLiteral("+"));
        addProfile->setToolTip(tr("New profile"));
        auto* removeProfile = new ThemeToolButton(this);
        removeProfile->setText(QStringLiteral("−"));
        removeProfile->setToolTip(tr("Delete profile"));
        auto* upProfile = new ThemeToolButton(this);
        upProfile->setText(QStringLiteral("↑"));
        upProfile->setToolTip(tr("Move profile up"));
        auto* downProfile = new ThemeToolButton(this);
        downProfile->setText(QStringLiteral("↓"));
        downProfile->setToolTip(tr("Move profile down"));
        profileRow->addWidget(upProfile);
        profileRow->addWidget(downProfile);
        profileRow->addWidget(addProfile);
        profileRow->addWidget(removeProfile);
        profileLayout->addLayout(profileRow);
        auto* profileForm = new QFormLayout;
        _profileName = new QLineEdit(this);
        _profileName->setObjectName(QStringLiteral("serverLayoutProfileName"));
        profileForm->addRow(tr("Profile name"), _profileName);
        profileLayout->addLayout(profileForm);
        auto* profileMemberLabel = new QLabel(
            tr("Servers connected together when this profile is active"), this);
        profileMemberLabel->setWordWrap(true);
        profileLayout->addWidget(profileMemberLabel);
        _profileMembers = new QListWidget(this);
        _profileMembers->setObjectName(QStringLiteral("serverLayoutProfileMembers"));
        profileLayout->addWidget(_profileMembers, 1);
        outer->addWidget(profileGroup, 1);

        auto* viewGroup = new QGroupBox(tr("View"), this);
        auto* viewLayout = new QVBoxLayout(viewGroup);
        auto* viewRow = new QHBoxLayout;
        _views = new QComboBox(this);
        _views->setObjectName(QStringLiteral("serverLayoutViews"));
        viewRow->addWidget(new QLabel(tr("View"), this));
        viewRow->addWidget(_views, 1);
        auto* addView = new ThemeToolButton(this);
        addView->setText(QStringLiteral("+"));
        addView->setToolTip(tr("New view"));
        auto* removeView = new ThemeToolButton(this);
        removeView->setText(QStringLiteral("−"));
        removeView->setToolTip(tr("Delete view"));
        auto* upView = new ThemeToolButton(this);
        upView->setText(QStringLiteral("↑"));
        upView->setToolTip(tr("Move view up"));
        auto* downView = new ThemeToolButton(this);
        downView->setText(QStringLiteral("↓"));
        downView->setToolTip(tr("Move view down"));
        viewRow->addWidget(upView);
        viewRow->addWidget(downView);
        viewRow->addWidget(addView);
        viewRow->addWidget(removeView);
        viewLayout->addLayout(viewRow);

        auto* form = new QFormLayout;
        _viewName = new QLineEdit(this);
        _viewName->setObjectName(QStringLiteral("serverLayoutViewName"));
        form->addRow(tr("View name"), _viewName);
        viewLayout->addLayout(form);
        auto* memberLabel = new QLabel(
            tr("Servers visible in this view (choose from the profile above, in sidebar order)"), this);
        memberLabel->setWordWrap(true);
        viewLayout->addWidget(memberLabel);
        _members = new QListWidget(this);
        _members->setObjectName(QStringLiteral("serverLayoutMembers"));
        viewLayout->addWidget(_members, 1);

        auto* order = new QHBoxLayout;
        auto* up = new QPushButton(tr("Move up"), this);
        auto* down = new QPushButton(tr("Move down"), this);
        order->addWidget(up);
        order->addWidget(down);
        order->addStretch();
        viewLayout->addLayout(order);
        outer->addWidget(viewGroup, 1);

        auto* buttons = new QDialogButtonBox(
            QDialogButtonBox::Save | QDialogButtonBox::Cancel, this);
        outer->addWidget(buttons);
        connect(buttons, &QDialogButtonBox::accepted, this,
                &WorkspaceLayoutDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
        connect(_profiles, QOverload<int>::of(&QComboBox::currentIndexChanged),
                this, [this] { rebuildProfileMembers(); rebuildViews(); });
        connect(_views, QOverload<int>::of(&QComboBox::currentIndexChanged),
                this, [this] { rebuildMembers(); });
        connect(_profileName, &QLineEdit::textEdited, this,
                [this](const QString& name) {
            if (auto* profile = selectedProfile()) {
                profile->name = name;
                _profiles->setItemText(_profiles->currentIndex(), name);
            }
        });
        connect(_profileMembers, &QListWidget::itemChanged, this,
                [this](QListWidgetItem* item) {
            auto* profile = selectedProfile();
            if (!profile) return;
            const QString id = item->data(Qt::UserRole).toString();
            _draft.setProfileMember(profile->id, id, item->checkState() == Qt::Checked);
            rebuildMembers();
        });
        connect(_viewName, &QLineEdit::textEdited, this,
                [this](const QString& name) {
            if (auto* view = selectedView()) {
                view->name = name;
                _views->setItemText(_views->currentIndex(), name);
            }
        });
        connect(_members, &QListWidget::itemChanged, this,
                [this](QListWidgetItem* item) {
            if (auto* view = selectedView()) {
                const QString id = item->data(Qt::UserRole).toString();
                int position = 0;
                for (int i = 0; i < _members->row(item); ++i)
                    if (_members->item(i)->checkState() == Qt::Checked) ++position;
                _draft.setViewMember(view->id, id, item->checkState() == Qt::Checked, position);
            }
        });
        connect(addView, &QToolButton::clicked, this, [this] { addNewView(); });
        connect(upView, &QToolButton::clicked, this, [this] { moveView(-1); });
        connect(downView, &QToolButton::clicked, this, [this] { moveView(1); });
        connect(upProfile, &QToolButton::clicked, this, [this] { moveProfile(-1); });
        connect(downProfile, &QToolButton::clicked, this, [this] { moveProfile(1); });
        connect(removeView, &QToolButton::clicked, this, [this] { deleteView(); });
        connect(addProfile, &QToolButton::clicked, this, [this] { addNewProfile(); });
        connect(removeProfile, &QToolButton::clicked, this, [this] { deleteProfile(); });
        connect(up, &QPushButton::clicked, this, [this] { moveMember(-1); });
        connect(down, &QPushButton::clicked, this, [this] { moveMember(1); });

        QString activeProfile;
        for (const auto& view : _draft.views)
            if (view.id == _draft.activeViewId) {
                activeProfile = view.profileId;
                break;
            }
        rebuildProfiles(activeProfile);
        rebuildViews(_draft.activeViewId);
    }

    void accept() override
    {
        QString error;
        for (const auto& profile : _draft.profiles) {
            if (profile.name.trimmed().isEmpty() || profile.accountIds.isEmpty()) {
                rebuildProfiles(profile.id);
                QMessageBox::warning(this, tr("Invalid server layout"),
                    tr("Every profile needs a name and at least one connected server."));
                return;
            }
        }
        for (const auto& view : _draft.views) {
            if (view.name.trimmed().isEmpty() || view.accountIds.isEmpty()) {
                rebuildProfiles(view.profileId);
                rebuildViews(view.id);
                QMessageBox::warning(this, tr("Invalid server layout"),
                    tr("Every view needs a name and at least one visible server."));
                return;
            }
        }
        if (!_draft.validateEdit(&error) || !_manager.applyLayoutEdits(_draft, &error)) {
            QMessageBox::warning(this, tr("Invalid server layout"), error);
            return;
        }
        QDialog::accept();
    }

private:
    WorkspaceLayout::Profile* selectedProfile()
    {
        const QString id = _profiles->currentData().toString();
        for (auto& profile : _draft.profiles)
            if (profile.id == id) return &profile;
        return nullptr;
    }
    WorkspaceLayout::View* selectedView()
    {
        const QString id = _views->currentData().toString();
        for (auto& view : _draft.views)
            if (view.id == id) return &view;
        return nullptr;
    }
    void rebuildProfiles(const QString& preferred = {})
    {
        const QSignalBlocker blocker(_profiles);
        const QString id = preferred.isEmpty() ? _profiles->currentData().toString()
                                               : preferred;
        _profiles->clear();
        for (const auto& profile : _draft.profiles)
            _profiles->addItem(profile.name, profile.id);
        const int index = _profiles->findData(id);
        _profiles->setCurrentIndex(index >= 0 ? index : 0);
        rebuildProfileMembers();
        rebuildViews();
    }
    void rebuildProfileMembers()
    {
        const QSignalBlocker blocker(_profileMembers);
        _profileMembers->clear();
        auto* profile = selectedProfile();
        _profileName->setEnabled(profile);
        _profileName->setText(profile ? profile->name : QString());
        _profileMembers->setEnabled(profile);
        if (!profile) return;
        for (const auto& account : _draft.accounts) {
            auto* item = new QListWidgetItem(account.name, _profileMembers);
            item->setData(Qt::UserRole, account.id);
            item->setToolTip(account.serverBaseUrl);
            item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
            item->setCheckState(profile->accountIds.contains(account.id)
                ? Qt::Checked : Qt::Unchecked);
        }
    }
    void rebuildViews(const QString& preferred = {})
    {
        const QSignalBlocker blocker(_views);
        const QString id = preferred.isEmpty() ? _views->currentData().toString()
                                               : preferred;
        _views->clear();
        if (auto* profile = selectedProfile()) {
            for (const auto& view : _draft.views)
                if (view.profileId == profile->id)
                    _views->addItem(view.name, view.id);
        }
        const int index = _views->findData(id);
        _views->setCurrentIndex(index >= 0 ? index : 0);
        rebuildMembers();
    }
    void rebuildMembers()
    {
        const QSignalBlocker blocker(_members);
        _members->clear();
        auto* view = selectedView();
        auto* profile = selectedProfile();
        _viewName->setEnabled(view);
        _viewName->setText(view ? view->name : QString());
        if (!view || !profile) return;

        QStringList ordered = view->accountIds;
        for (const QString& id : profile->accountIds)
            if (!ordered.contains(id)) ordered.append(id);
        for (const QString& id : ordered) {
            const auto* account = _draft.account(id);
            if (!account) continue;
            auto* item = new QListWidgetItem(account->name, _members);
            item->setData(Qt::UserRole, id);
            item->setToolTip(account->serverBaseUrl);
            item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
            item->setCheckState(view->accountIds.contains(id)
                ? Qt::Checked : Qt::Unchecked);
        }
    }
    void addNewView()
    {
        const auto* profile = selectedProfile();
        if (!profile) return;
        const QString id = _draft.addView(profile->id, tr("New view"));
        if (id.isEmpty()) return;
        rebuildViews(id);
        _viewName->setFocus();
        _viewName->selectAll();
    }
    void deleteView()
    {
        const auto* view = selectedView();
        if (!view) return;
        if (!_draft.removeView(view->id)) {
            QMessageBox::information(this, tr("Cannot delete view"),
                                     tr("Every profile needs at least one view."));
            return;
        }
        rebuildViews();
    }
    void addNewProfile()
    {
        if (_draft.accounts.isEmpty()) return;
        const auto* current = selectedProfile();
        const QString account = current && !current->accountIds.isEmpty()
            ? current->accountIds.first() : _draft.accounts.first().id;
        const QString id = _draft.addProfile(tr("New profile"), account);
        if (id.isEmpty()) return;
        rebuildProfiles(id);
        _profileName->setFocus();
        _profileName->selectAll();
    }
    void deleteProfile()
    {
        const auto* profile = selectedProfile();
        if (profile && _draft.removeProfile(profile->id)) rebuildProfiles();
    }
    void moveProfile(int offset)
    {
        const auto* profile = selectedProfile();
        const QString id = profile ? profile->id : QString{};
        if (_draft.moveProfile(id, offset)) rebuildProfiles(id);
    }
    void moveView(int offset)
    {
        const auto* view = selectedView();
        const QString id = view ? view->id : QString{};
        if (_draft.moveView(id, offset)) rebuildViews(id);
    }
    void moveMember(int offset)
    {
        auto* view = selectedView();
        auto* item = _members->currentItem();
        if (!view || !item || item->checkState() != Qt::Checked) return;
        const QString id = item->data(Qt::UserRole).toString();
        if (!_draft.moveViewMember(view->id, id, offset)) return;
        rebuildMembers();
        for (int i = 0; i < _members->count(); ++i)
            if (_members->item(i)->data(Qt::UserRole).toString() == id) {
                _members->setCurrentRow(i);
                break;
            }
    }

    AccountManager& _manager;
    WorkspaceLayout _draft;
    QComboBox* _profiles = nullptr;
    QLineEdit* _profileName = nullptr;
    QListWidget* _profileMembers = nullptr;
    QComboBox* _views = nullptr;
    QLineEdit* _viewName = nullptr;
    QListWidget* _members = nullptr;
};

} // namespace

void ServersSidebarPage::applySidebarPalette(const QPalette& header, const QPalette& surface)
{
    _toolbar->setPalette(header);
    _tree->viewport()->setAutoFillBackground(true);
    _tree->viewport()->setPalette(surface);
    _tree->viewport()->update();
}

ServersSidebarPage::ServersSidebarPage(AccountManager& accounts, QWidget* parent)
    : QWidget(parent), _accounts(accounts)
{
    setObjectName(QStringLiteral("serversSidebarPage"));
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    // Let the tallest action determine the row height during live font previews.
    _toolbar = new QWidget(this);
    _toolbar->setAutoFillBackground(true);
    _toolbar->setObjectName(QStringLiteral("serversToolbar"));
    auto* toolbarLayout = new QHBoxLayout(_toolbar);
    toolbarLayout->setContentsMargins(4, 3, 3, 3);
    toolbarLayout->setSpacing(4);
    // The tab already names this surface; keep its toolbar icon-only.
    toolbarLayout->addStretch();
    auto* add = new ThemeIconButton(_toolbar);
    add->setObjectName(QStringLiteral("serversAdd"));
    add->setProperty(ThemeIconToolbarProperty, true);
    add->setAttribute(Qt::WA_LayoutUsesWidgetRect);
    sizeInterfaceAction(add, 20, {30, 28});
    add->setProperty(ThemeIconResourceProperty, QStringLiteral(":/icons/add"));
    add->setToolTip(tr("Add server"));
    add->setAccessibleName(tr("Add server"));
    toolbarLayout->addWidget(add);
    auto* editLayout = new ThemeIconButton(_toolbar);
    editLayout->setObjectName(QStringLiteral("serversEditLayout"));
    editLayout->setProperty(ThemeIconToolbarProperty, true);
    editLayout->setAttribute(Qt::WA_LayoutUsesWidgetRect);
    sizeInterfaceAction(editLayout, 20, {28, 28});
    editLayout->setProperty(ThemeIconResourceProperty, QStringLiteral(":/icons/menu-settings"));
    editLayout->setToolTip(tr("Edit layout"));
    editLayout->setAccessibleName(tr("Edit layout"));
    toolbarLayout->addWidget(editLayout);
    layout->addWidget(_toolbar);

    _tree = new ServersTree(this);
    _tree->setObjectName(QStringLiteral("serversWorkspaceTree"));
    _tree->setModel(_accounts.workspaceTreeModel());
    _tree->setHeaderHidden(true);
    _tree->setFrameShape(QFrame::NoFrame);
    _tree->setMouseTracking(true);
    _tree->viewport()->setAttribute(Qt::WA_Hover);
    _tree->setItemDelegate(new ServerStatusDelegate(
        [this](const QModelIndex& index) {
            const QString id = index.data(
                WorkspaceTreeModel::AccountIdRole).toString();
            if (!id.isEmpty()) emit serverSettingsRequested(id);
        },
        [this](const QModelIndex& index) {
            const QString id = index.data(
                WorkspaceTreeModel::AccountIdRole).toString();
            if (id.isEmpty()) return;
            const auto state = ServerStatusDelegate::connectionState(index);
            const auto* record = _accounts.layout().account(id);
            if (state == AccountConnectionState::Connected)
                emit disconnectRequested(id);
            else if (state == AccountConnectionState::AuthenticationRequired
                     || (record && !record->hasConnectionIdentity()))
                emit serverSettingsRequested(id);
            else
                emit retryRequested(id);
        }, _tree));
    _tree->setEditTriggers(QAbstractItemView::NoEditTriggers);
    _tree->setContextMenuPolicy(Qt::CustomContextMenu);
    _tree->expandAll();
    layout->addWidget(_tree, 1);

    connect(_tree, &QTreeView::doubleClicked, this,
            [this](const QModelIndex&) { openSelected(); });
    connect(_tree, &QTreeView::customContextMenuRequested, this,
            [this](const QPoint& point) {
        const QModelIndex index = _tree->indexAt(point);
        if (!index.isValid()) return;
        _tree->setCurrentIndex(index);
        QMenu menu(this);
        menu.addAction(tr("Open"), this, &ServersSidebarPage::openSelected);
        if (index.data(WorkspaceTreeModel::NodeKindRole).toInt()
            == WorkspaceTreeModel::AccountNode) {
            const QString id = index.data(WorkspaceTreeModel::AccountIdRole).toString();
            auto* owner = _accounts.account(id);
            menu.addAction(tr("Edit server…"), this, [this, id] {
                if (_accounts.account(id)) emit serverSettingsRequested(id);
            });
            if (owner && !owner->backend()) {
                auto* remove = menu.addAction(tr("Remove server…"), this, [this, id] {
                    if (!_accounts.account(id)) return;
                    if (QMessageBox::question(this, tr("Remove server"),
                            tr("Remove this server from all profiles and views?"),
                            QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes)
                        return;
                    if (!_accounts.removeAccount(id))
                        QMessageBox::warning(this, tr("Remove server"), tr("Could not remove server."));
                });
                remove->setObjectName(QStringLiteral("removeAccount"));
                remove->setEnabled(!owner->loginInProgress());
            }
#ifdef MATTERLEAST_HAS_DIRECTORY
            QPointer<ActiveDirectory> directory = ActiveDirectory::get(owner ? owner->backend() : nullptr);
            if (directory) {
                menu.addAction(WorkProfileEditor::tr("Work profile"), this, [this, id, directory] {
                    auto* current = _accounts.account(id);
                    if (directory && current && ActiveDirectory::get(current->backend()) == directory)
                        WorkProfileEditor::open(*current, this);
                });
            }
#endif
        }
        menu.addAction(tr("Edit layout…"), this,
                       &ServersSidebarPage::editLayout);
        menu.exec(_tree->viewport()->mapToGlobal(point));
    });
    connect(add, &QPushButton::clicked, this, &ServersSidebarPage::addServerRequested);
    connect(editLayout, &QPushButton::clicked, this, &ServersSidebarPage::editLayout);
    connect(_accounts.workspaceTreeModel(), &QAbstractItemModel::rowsInserted,
            this, [this] { _tree->expandAll(); });
    connect(&_accounts, &AccountManager::layoutChanged,
            this, [this] { _tree->expandAll(); });
}

void ServersSidebarPage::openSelected()
{
    const QModelIndex index = _tree->currentIndex();
    if (!index.isValid()) return;
    const int kind = index.data(WorkspaceTreeModel::NodeKindRole).toInt();
    if (kind != WorkspaceTreeModel::AccountNode && kind != WorkspaceTreeModel::ViewNode)
        return;
    const QString viewId = index.data(WorkspaceTreeModel::ViewIdRole).toString();
    const QString accountId = index.data(WorkspaceTreeModel::AccountIdRole).toString();
    if (!viewId.isEmpty())
        emit viewOpenRequested(viewId, accountId);
}

void ServersSidebarPage::editLayout()
{
    WorkspaceLayoutDialog dialog(_accounts, this);
    dialog.exec();
}

} // namespace Mattermost
