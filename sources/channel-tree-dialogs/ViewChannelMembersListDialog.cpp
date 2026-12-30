/**
 * @file ViewChannelMembersListDialog.cpp
 * @brief 'View Channel Members' context menu item dialog
 * @author Lyubomir Filipov
 * @date Apr 17, 2023
 *
 * Copyright 2021, 2022 Lyubomir Filipov
 *
 * This file is part of Mattermost-QT.
 *
 * Mattermost-QT is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * Mattermost-QT is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 * GNU Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with Mattermost-QT. if not, see https://www.gnu.org/licenses/.
 */

#include "ViewChannelMembersListDialog.h"
#include "graphics/AvatarImage.h"
#include "graphics/AvatarService.h"
#include "backend/Account.h"

#include "UserSearchDialog.h"

#include <algorithm>
#include <functional>
#include <utility>

#include <QVBoxLayout>
#include <QEvent>
#include <QFont>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QPalette>
#include <QPointer>
#include <QPushButton>
#include <QToolButton>
#include <QSizePolicy>

#include "backend/Backend.h"
#include "backend/Storage.h"
#include "backend/types/BackendChannel.h"
#include "backend/ActiveDirectory.h"
#include "backend/types/BackendChannelMember.h"
#include "backend/types/BackendUser.h"
#include "backend/types/UserCustomStatus.h"
#include "ui/AvatarUtils.h"
#include "ui/EmojiPresentation.h"
#include "ui_FilterListDialog.h"
#include "DirectoryListWidgets.h"

namespace Mattermost {
namespace {

constexpr int MemberRowHeight = 54;
constexpr int MemberAvatarSize = 36;
constexpr int MemberPresenceBadgeSize = 7;

QString memberDisplayName(const BackendUser* user, const QString& fallback)
{
    if (!user) {
        return fallback;
    }
    QString name = user->getDisplayName();
    if (name.isEmpty()) {
        name = user->username;
    }
    if (!user->nickname.isEmpty()) {
        name += QStringLiteral(" (") + user->nickname + QLatin1Char(')');
    }
    return name;
}

QString roleLabel(ChannelMemberRoleState::Kind kind)
{
    switch (kind) {
    case ChannelMemberRoleState::Kind::SystemAdmin: return QObject::tr("System admin");
    case ChannelMemberRoleState::Kind::ChannelAdmin: return QObject::tr("Channel admin");
    case ChannelMemberRoleState::Kind::Guest: return QObject::tr("Guest");
    case ChannelMemberRoleState::Kind::Member: return QObject::tr("Member");
    default: return QObject::tr("Unknown");
    }
}

class ChannelMemberRow final : public DirectoryRowWidget
{
public:
    ChannelMemberRow(Account& account,
                     const BackendUser* user,
                     QString fallbackName,
                     QString role,
                     std::function<void()> showProfile,
                     std::function<void()> removeMember,
                     std::function<void(bool)> changeRole,
                     QWidget* parent = nullptr)
        : DirectoryRowWidget(parent)
        , account_(&account)
        , user_(user)
        , fallbackName_(std::move(fallbackName))
        , role_(std::move(role))
        , changeRole_(std::move(changeRole))
    {
        setMinimumHeight(MemberRowHeight);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
        setObjectName(QStringLiteral("channelMemberRow"));
        setProperty("memberUserId", user_ ? user_->id : fallbackName_);

        auto* layout = new QHBoxLayout(this);
        layout->setContentsMargins(12, 6, 12, 6);
        layout->setSpacing(8);

        avatar_ = new QToolButton(this);
        avatar_->setObjectName(QStringLiteral("memberAvatar"));
        avatar_->setAutoRaise(true);
        avatar_->setFixedSize(MemberAvatarSize, MemberAvatarSize);
        avatar_->setIconSize(QSize(MemberAvatarSize, MemberAvatarSize));
        avatar_->setToolTip(QObject::tr("View profile"));
        avatar_->setAccessibleName(avatar_->toolTip());
        avatar_->setEnabled(user_ != nullptr);
        avatar_->setCursor(Qt::PointingHandCursor);
        connect(avatar_, &QToolButton::clicked, this, std::move(showProfile));
        layout->addWidget(avatar_, 0, Qt::AlignVCenter);

        auto* body = new QVBoxLayout;
        body->setSpacing(3);
        layout->addLayout(body, 1);
        title_ = new QHBoxLayout;
        title_->setSpacing(directoryStatusGap(fontMetrics()));
        body->addLayout(title_);
        name_ = new QLabel(this);
        name_->setTextFormat(Qt::PlainText);
        name_->setObjectName(QStringLiteral("memberName"));
        name_->setMinimumWidth(1);
        name_->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Preferred);
        title_->addWidget(name_);

        customStatus_ = new QLabel(this);
        customStatus_->setObjectName(QStringLiteral("memberCustomStatus"));
        customStatus_->setTextFormat(Qt::RichText);
        customStatus_->setMinimumWidth(0);
        customStatus_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        customStatus_->setVisible(false);
        title_->addWidget(customStatus_, 1);
        title_->addStretch();

        auto* actions = new QHBoxLayout;
        actions->setSpacing(8);
        body->addLayout(actions);
        roleEditor_ = new InlineActionButton(this);
        roleEditor_->setObjectName(QStringLiteral("memberRole"));
        roleEditor_->setAccessibleName(QObject::tr("Channel role"));
        actions->addWidget(roleEditor_);
        connect(roleEditor_, &QAbstractButton::clicked, this, [this] { openRoleMenu(roleEditor_); });
        // System administrators keep their read-only system-role label;
        // changing their channel membership role is a separate operation.
        channelRoleEditor_ = new InlineActionButton(this);
        channelRoleEditor_->setText(QObject::tr("Channel role"));
        channelRoleEditor_->setObjectName(QStringLiteral("memberChannelRole"));
        channelRoleEditor_->hide();
        actions->addWidget(channelRoleEditor_);
        connect(channelRoleEditor_, &QAbstractButton::clicked, this, [this] { openRoleMenu(channelRoleEditor_); });

        remove_ = new InlineActionButton(this);
        remove_->setText(QObject::tr("Remove"));
        remove_->setSymbolicIcon(QStringLiteral(":/icons/trash"));
        remove_->setObjectName(QStringLiteral("removeChannelMember"));
        remove_->setToolTip(QObject::tr("Remove from channel"));
        remove_->setAccessibleName(remove_->toolTip());
        remove_->setEnabled(user_ != nullptr);
        actions->addWidget(remove_);
        connect(remove_, &QAbstractButton::clicked, this, std::move(removeMember));
        actions->addStretch(1);

        if (user_) {
#ifdef MATTERLEAST_HAS_DIRECTORY
            if (auto* service = ActiveDirectory::forSession(account.backend()))
                connect(service, &ActiveDirectory::changed, this, [this] { updateText(); });
#endif
            connect(user_, &BackendUser::onAvatarChanged,
                    this, [this] { updateAvatar(); });
            connect(user_, &BackendUser::onStatusChanged,
                    this, [this] { updateText(); updateAvatar(); });
            connect(user_, &BackendUser::onCustomStatusChanged,
                    this, [this] { updateText(); });
            connect(&account.emojiRegistry(), &EmojiRegistry::customEmojiAdded,
                    this, [this](const QString&) { updateText(); });
            AvatarService::forAccount(account)->ensureAvatar(*user_);
        }

        updateText();
        updateAvatar();
    }

    void setRole(QString role, bool editable, bool admin, bool pending, bool contextAction)
    {
        role_ = std::move(role);
        admin_ = admin;
        roleEditor_->setText(role_);
        roleEditor_->setInteractive(editable);
        roleEditor_->setEnabled(editable && !pending);
        roleEditor_->setProperty("roleEditable", editable);
        channelRoleEditor_->setVisible(contextAction && !editable);
        channelRoleEditor_->setEnabled(contextAction && !pending);
    }

    void setRemovalState(bool allowed, bool pending) { remove_->setVisible(allowed); remove_->setEnabled(user_ && allowed && !pending); }

protected:
    void changeEvent(QEvent* event) override
    {
        QWidget::changeEvent(event);
        if (event && (event->type() == QEvent::PaletteChange
                      || event->type() == QEvent::ApplicationPaletteChange
                      || event->type() == QEvent::StyleChange
                      || event->type() == QEvent::FontChange)) {
            if (!title_ || !name_ || !customStatus_) return;
            updateText();
            updateAvatar();
        }
    }

private:
    void openRoleMenu(InlineActionButton* editor)
    {
        if (!changeRole_ || !editor->isEnabled()) return;
        auto* menu = new QMenu(editor);
        for (bool admin : {false, true}) {
            auto* action = menu->addAction(admin ? QObject::tr("Channel admin") : QObject::tr("Member"));
            action->setObjectName(admin ? QStringLiteral("selectChannelAdmin") : QStringLiteral("selectChannelMember"));
            action->setCheckable(true);
            action->setChecked(admin == admin_);
            connect(action, &QAction::triggered, this, [this, editor, admin] {
                if (editor->isEnabled() && admin != admin_) changeRole_(admin);
            });
        }
        connect(menu, &QMenu::aboutToHide, menu, &QObject::deleteLater);
        menu->popup(editor->mapToGlobal(QPoint(0, editor->height())));
    }

    void updateText()
    {
        title_->setSpacing(directoryStatusGap(name_->fontMetrics()));
        name_->setText(memberDisplayName(user_, fallbackName_));
        name_->setToolTip(name_->text());
        customStatus_->clear();
        customStatus_->setToolTip({});
        customStatus_->hide();
        if (!user_) return;
        const auto& custom = user_->props.customStatus;
        if (UserCustomStatus::isExpired(*user_)) return;
        QString icon;
        const auto emojiName = UserCustomStatus::name(*user_);
        if (!emojiName.isEmpty() && account_) {
            const auto emoji = account_->emojiRegistry().resolveByName(emojiName);
            icon = emoji ? emoji->unicodeString : QStringLiteral(":%1:").arg(emojiName);
            icon = icon.contains(QStringLiteral("<img"), Qt::CaseInsensitive)
                ? EmojiPresentation::normalizeHtml(icon, font(), EmojiPresentation::Mode::Reaction,
                                                   &account_->emojiRegistry())
                : icon.toHtmlEscaped();
        }
        // Rich text keeps image/Unicode emoji independent from the muted status text.
        const auto foreground = directoryStatusColor(palette().color(QPalette::WindowText));
        const auto background = palette().color(QPalette::Window);
        const int alpha = foreground.alpha();
        const auto mix = [alpha](int fg, int bg) { return (fg * alpha + bg * (255 - alpha) + 127) / 255; };
        const auto muted = QColor(mix(foreground.red(), background.red()),
                                  mix(foreground.green(), background.green()),
                                  mix(foreground.blue(), background.blue()));
        const QString statusText = custom.text.isEmpty() ? QString()
            : QStringLiteral("<span style=\"color:%1\">%2</span>").arg(muted.name(), custom.text.toHtmlEscaped());
        customStatus_->setText(icon + (icon.isEmpty() || statusText.isEmpty() ? QString() : QStringLiteral(" "))
                               + statusText);
        customStatus_->setToolTip(custom.text);
        customStatus_->setMaximumWidth(customStatus_->sizeHint().width());
        customStatus_->setVisible(!customStatus_->text().isEmpty());
    }

    void updateAvatar()
    {
        if (!user_) {
            avatar_->setIcon(QIcon());
            return;
        }
        QPixmap pixmap = avatarPixmap(user_->avatar);
        if (pixmap.isNull()) {
            pixmap = QPixmap(MemberAvatarSize, MemberAvatarSize);
            pixmap.fill(palette().color(QPalette::Mid));
            QPainter painter(&pixmap);
            painter.setPen(palette().color(QPalette::WindowText));
            painter.drawText(pixmap.rect(), Qt::AlignCenter, name_->text().left(1).toUpper());
        }
        avatar_->setIcon(QIcon(AvatarUtils::withStatus(
            pixmap,
            MemberAvatarSize,
            user_->status,
            MemberPresenceBadgeSize,
            palette().color(QPalette::Window))));
    }

    QPointer<Account> account_;
    const BackendUser* user_ = nullptr;
    QString fallbackName_;
    QString role_;
    std::function<void(bool)> changeRole_;
    InlineActionButton* roleEditor_ = nullptr;
    bool admin_ = false;
    QToolButton* avatar_ = nullptr;
    InlineActionButton* channelRoleEditor_ = nullptr;
    InlineActionButton* remove_ = nullptr;
    QHBoxLayout* title_ = nullptr;
    QLabel* name_ = nullptr;
    QLabel* customStatus_ = nullptr;
};

} // namespace

ViewChannelMembersListDialog::ViewChannelMembersListDialog(
    Account& account, Backend& backend,
    BackendChannel& channel, QWidget* parent)
    : UserListDialog(parent)
    , channel(channel)
    , backend(backend)
    , directory(backend, channel)
{
    Q_ASSERT(account.backend() == &backend);
    setProfileBackend(&backend, &account);
    setupVirtualList();
    connect(&directory, &ChannelMemberDirectory::resetting, this, [this] {
        memberList->setItemCount(0);
        setItemCountLabel(0);
    });
    connect(&directory, &ChannelMemberDirectory::itemCountChanged, this, [this](int count) {
        memberList->setItemCount(count);
        setItemCountLabel(static_cast<uint32_t>(count));
    });
    connect(&directory, &ChannelMemberDirectory::rangeAvailable, this, [this](int first, int last) {
        memberList->setRangeAvailable(first, last);
    });
    connect(&directory, &ChannelMemberDirectory::rangeFinished,
            memberList, &LongListWidget::finishRangeRequest);
    connect(&directory, &ChannelMemberDirectory::addPermissionChanged,
            this, &ViewChannelMembersListDialog::updateAddPermission);
    connect(&directory, &ChannelMemberDirectory::rolesChanged, this, [this](const QString& userId) {
        setProperty("channelRolePermissionReady", directory.rolePermissionReady());
        refreshMemberRoleRows(userId);
    });
    connect(&directory, &ChannelMemberDirectory::roleChangeFailed, this, [this](const QString& error) {
        QMessageBox::warning(this, tr("Change channel role"),
            error.isEmpty() ? tr("Could not change the member's role.") : error);
    });
    connect(&directory, &ChannelMemberDirectory::removalChanged,
            this, &ViewChannelMembersListDialog::refreshMemberRoleRows);
    connect(&directory, &ChannelMemberDirectory::removalFailed, this, [this](const QString& error) {
        QMessageBox::warning(this, tr("Remove from channel"),
            error.isEmpty() ? tr("Could not remove the member.") : error);
    });
    connect(&directory, &ChannelMemberDirectory::retired, this, &QDialog::close);
    directory.start();
}

ViewChannelMembersListDialog::~ViewChannelMembersListDialog()
{
    if (memberPicker) disconnect(memberPicker, nullptr, this, nullptr);
}

void ViewChannelMembersListDialog::setupVirtualList()
{
    FilterListDialogConfig dialogCfg {
        tr("Channel Members — %1").arg(channel.localDisplayName()),
        QString(),
        tr("Filter users by name:"),
        {QDialogButtonBox::Close},
        QString(),
    };
    FilterListDialog::create(dialogCfg);
    addMembersButton = ui->buttonBox->addButton(tr("Add members…"), QDialogButtonBox::ActionRole);
    addMembersButton->setObjectName(QStringLiteral("addChannelMembersButton"));
    addMembersButton->hide();
    connect(addMembersButton, &QPushButton::clicked,
            this, &ViewChannelMembersListDialog::addMembers);


    memberList = new DirectoryListWidget(
        [this](int index) { return createMemberRow(index); }, this);
    memberList->setDefaultItemHeight(MemberRowHeight);
    memberList->setMaterializationLimit(120);
    memberList->setRequestBlockSize(24);
    memberList->setPrefetchScreens(1);
    setListView(memberList);

    connect(memberList, &LongListWidget::rangeRequested, this,
            [this](int first,
                   int last,
                   LongListWidget::RequestReason,
                   quint64) {
        directory.requestRange(first, last);
    });

    connect(ui->filterLineEdit, &QLineEdit::textEdited,
            &directory, &ChannelMemberDirectory::setSearchText);
}

void ViewChannelMembersListDialog::updateAddPermission()
{
    addMembersButton->setVisible(directory.canAddMembers());
    addMembersButton->setEnabled(directory.canAddMembers() && !memberPicker);
}

void ViewChannelMembersListDialog::refreshMemberRoleRow(QWidget* widget)
{
    const auto state = directory.roleState(widget->property("memberUserId").toString());
    static_cast<ChannelMemberRow*>(widget)->setRole(roleLabel(state.kind),
        state.editable, state.admin, state.pending, state.contextAction);
    const auto id = widget->property("memberUserId").toString();
    static_cast<ChannelMemberRow*>(widget)->setRemovalState(directory.canRemoveMember(id), directory.removalPending(id));
}

void ViewChannelMembersListDialog::refreshMemberRoleRows(const QString& userId)
{
    for (QWidget* row : findChildren<QWidget*>(QStringLiteral("channelMemberRow"))) {
        if (userId.isEmpty() || row->property("memberUserId").toString() == userId)
            refreshMemberRoleRow(row);
    }
}

void ViewChannelMembersListDialog::addMembers()
{
    if (!directory.active()) return;
    if (memberPicker) {
        memberPicker->raise();
        memberPicker->activateWindow();
        return;
    }
    if (!directory.canAddMembers()) return;
    memberPicker = UserSearchDialog::showChannelMemberPicker(backend, channel, this, profileAccount.data());
    addMembersButton->setEnabled(false);
    connect(memberPicker, &QObject::destroyed, this, [this] {
        memberPicker.clear();
        directory.refreshAddPermission();
    });
}

QWidget* ViewChannelMembersListDialog::createMemberRow(int index)
{
    const BackendUser* user = directory.userAt(index);
    const QString userId = directory.userIdAt(index);
    if (userId.isEmpty()) return nullptr;
    if (!profileAccount) return nullptr;
    auto* row = new ChannelMemberRow(
        *profileAccount, user, userId, roleLabel(directory.roleState(userId).kind),
        [this, userId] {
            if (!directory.active()) return;
            if (const auto* current = backend.getStorage().getUserById(userId)) showUserProfile(*current);
        }, [this, userId] { directory.removeMember(userId); },
        [this, userId](bool admin) { directory.setMemberRole(userId, admin); });
    refreshMemberRoleRow(row);
    return row;
}

} /* namespace Mattermost */
