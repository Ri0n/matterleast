#include "backend/ActiveDirectory.h"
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
#include <QCheckBox>
#include <QPointer>
#include "backend/Backend.h"
#include "backend/types/BackendUser.h"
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
            return true;
        default:
            return false;
        }
    }

    void paint(QPainter* painter, const QStyleOptionViewItem& option,
               const QModelIndex& index) const override
    {
        QStyleOptionViewItem decorated(option);
        initStyleOption(&decorated, index);
        const int kind = index.data(WorkspaceTreeModel::NodeKindRole).toInt();
        const bool account = kind == WorkspaceTreeModel::AccountNode;
        if (account || kind == WorkspaceTreeModel::PendingNode) {
            const auto state = kind == WorkspaceTreeModel::PendingNode
                ? AccountConnectionState::Connecting : connectionState(index);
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
                else if (canToggleConnection(index))
                    label = QObject::tr("Connect");
                else
                    label = QObject::tr("Enter credentials in server settings");
            }
            if (!label.isEmpty()) {
                QToolTip::showText(event->globalPos(), label, view);
                return true;
            }
        }
        return QStyledItemDelegate::helpEvent(event, view, option, index);
    }

    QSize sizeHint(const QStyleOptionViewItem& option,
                   const QModelIndex& index) const override
    {
        QSize hint = QStyledItemDelegate::sizeHint(option, index);
        // QTreeView uses uniform row heights. Even if the first row is a
        // profile rather than an account, reserve enough room for the 21px
        // status marker and its vertical margins.
        hint.setHeight(qMax(hint.height(), 30));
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

ServersSidebarPage::ServersSidebarPage(AccountManager& accounts, QWidget* parent)
    : QWidget(parent), _accounts(accounts)
{
    setObjectName(QStringLiteral("serversSidebarPage"));
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 5, 4, 4);
    layout->setSpacing(5);

    // Let the tallest action determine the row height during live font previews.
    auto* toolbar = new QWidget(this);
    toolbar->setObjectName(QStringLiteral("serversToolbar"));
    auto* toolbarLayout = new QHBoxLayout(toolbar);
    toolbarLayout->setContentsMargins(4, 3, 4, 3);
    toolbarLayout->setSpacing(3);
    // The tab already names this surface; keep its toolbar icon-only.
    toolbarLayout->addStretch();
    auto* add = new ThemeIconButton(toolbar);
    add->setObjectName(QStringLiteral("serversAdd"));
    add->setProperty(ThemeIconToolbarProperty, true);
    add->setAttribute(Qt::WA_LayoutUsesWidgetRect);
    sizeInterfaceAction(add, 20, {30, 28});
    add->setProperty(ThemeIconResourceProperty, QStringLiteral(":/icons/add"));
    add->setToolTip(tr("Add server"));
    add->setAccessibleName(tr("Add server"));
    toolbarLayout->addWidget(add);
    auto* editLayout = new ThemeIconButton(toolbar);
    editLayout->setObjectName(QStringLiteral("serversEditLayout"));
    editLayout->setProperty(ThemeIconToolbarProperty, true);
    editLayout->setAttribute(Qt::WA_LayoutUsesWidgetRect);
    sizeInterfaceAction(editLayout, 20, {28, 28});
    editLayout->setProperty(ThemeIconResourceProperty, QStringLiteral(":/icons/menu-settings"));
    editLayout->setToolTip(tr("Edit layout"));
    editLayout->setAccessibleName(tr("Edit layout"));
    toolbarLayout->addWidget(editLayout);
    layout->addWidget(toolbar);

    _tree = new QTreeView(this);
    _tree->setObjectName(QStringLiteral("serversWorkspaceTree"));
    _tree->setModel(_accounts.workspaceTreeModel());
    _tree->setHeaderHidden(true);
    _tree->setFrameShape(QFrame::NoFrame);
    _tree->setMouseTracking(true);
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
            if (ServerStatusDelegate::connectionState(index)
                == AccountConnectionState::Connected)
                emit disconnectRequested(id);
            else
                emit retryRequested(id);
        }, _tree));
    _tree->setEditTriggers(QAbstractItemView::NoEditTriggers);
    _tree->setUniformRowHeights(true);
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
            menu.addAction(tr("Edit server…"), this,
                           &ServersSidebarPage::editSelectedAccount);
#ifdef MATTERLEAST_HAS_DIRECTORY
            const QString id = index.data(WorkspaceTreeModel::AccountIdRole).toString();
            auto* owner = _accounts.account(id);
            QPointer<ActiveDirectory> directory = ActiveDirectory::get(owner ? owner->backend() : nullptr);
            auto* action = menu.addAction(tr("Active Directory…"), this, [this, id, directory] {
                auto* current = _accounts.account(id);
                auto* session = current ? current->backend() : nullptr;
                if (!directory || !session || ActiveDirectory::get(session) != directory) return;
                QDialog dialog(this);
                dialog.setWindowTitle(tr("Active Directory"));
                auto* form = new QVBoxLayout(&dialog);
                auto* explanation = new QLabel(tr("Only enable this if @%1 on %2 belongs to your organization’s domain. "
                    "Visible usernames are looked up over LDAPS. Directory names are shown locally.")
                    .arg(session->getLoginUser().username, session->serverDomain()), &dialog);
                explanation->setTextFormat(Qt::PlainText);
                explanation->setWordWrap(true);
                form->addWidget(explanation);
                auto* enabled = new QCheckBox(tr("Use Active Directory for this account"), &dialog);
                enabled->setChecked(directory->enabled());
                form->addWidget(enabled);
                auto* source = new QComboBox(&dialog);
                source->addItems({tr("Display name"), tr("Russian full name from description"), tr("Common name")});
                source->setCurrentIndex(directory->nameSource());
                form->addWidget(source);
                auto* mail = new QCheckBox(tr("Try work email if a profile login is missing"), &dialog);
                mail->setToolTip(tr("Sends the profile email to your domain only if the login has no match."));
                mail->setChecked(directory->mailEnabled());
                form->addWidget(mail);
                auto* search = new QCheckBox(tr("Search the directory when starting a chat"), &dialog);
                search->setChecked(directory->searchable());
                form->addWidget(search);
                auto* note = new QLabel(tr("Search sends typed names to your domain and up to 10 matching "
                    "logins to this Mattermost server. Use description search only with an indexed attribute."), &dialog);
                note->setWordWrap(true);
                form->addWidget(note);
                for (QWidget* widget : {static_cast<QWidget*>(source), static_cast<QWidget*>(search), static_cast<QWidget*>(mail)}) {
                    widget->setEnabled(enabled->isChecked());
                    connect(enabled, &QCheckBox::toggled, widget, &QWidget::setEnabled);
                }
                auto* status = new QLabel(directory->domain(), &dialog);
                status->setTextFormat(Qt::PlainText);
                status->setWordWrap(true);
                form->addWidget(status);
                auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, &dialog);
                auto* apply = buttons->addButton(tr("Apply and check"), QDialogButtonBox::ApplyRole);
                form->addWidget(buttons);
                connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
                connect(session, &Backend::sessionEnding, &dialog, &QDialog::reject);
                connect(directory.data(), &ActiveDirectory::checked, &dialog, [=](const QString& message) {
                    status->setText(message);
                    enabled->setChecked(directory && directory->enabled());
                    apply->setEnabled(true);
                });
                connect(apply, &QPushButton::clicked, &dialog, [=] {
                    if (!directory) return;
                    apply->setEnabled(false);
                    status->setText(tr("Checking your domain account…"));
                    directory->configure(enabled->isChecked(), search->isChecked(), mail->isChecked(), source->currentIndex());
                });
                dialog.resize(440, dialog.sizeHint().height());
                dialog.exec();
            });
            action->setEnabled(!directory.isNull());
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

void ServersSidebarPage::editSelectedAccount()
{
    const QString id = _tree->currentIndex().data(
        WorkspaceTreeModel::AccountIdRole).toString();
    if (!id.isEmpty())
        emit serverSettingsRequested(id);
}

void ServersSidebarPage::editLayout()
{
    WorkspaceLayoutDialog dialog(_accounts, this);
    dialog.exec();
}

} // namespace Mattermost
