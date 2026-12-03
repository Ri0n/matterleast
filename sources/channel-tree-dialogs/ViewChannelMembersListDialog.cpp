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

#include <QComboBox>
#include <QEvent>
#include <QDateTime>
#include <QFont>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QPalette>
#include <QPointer>
#include <QPushButton>
#include <QSizePolicy>

#include "backend/Backend.h"
#include "backend/Storage.h"
#include "backend/types/BackendChannel.h"
#include "backend/types/BackendChannelMember.h"
#include "backend/types/BackendUser.h"
#include "ui/AvatarUtils.h"
#include "ui/EmojiPresentation.h"
#include "ui_FilterListDialog.h"
#include "widgets/LongListWidget.h"

namespace Mattermost {
namespace {

constexpr int MemberRowHeight = 38;
constexpr int MemberAvatarSize = 28;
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

class ChannelMemberRow final : public QWidget
{
public:
    ChannelMemberRow(Account& account,
                     const BackendUser* user,
                     QString fallbackName,
                     QString role,
                     std::function<void(const BackendUser*, const QPoint&)> contextMenu,
                     std::function<void(bool)> changeRole,
                     QWidget* parent = nullptr)
        : QWidget(parent)
        , account_(&account)
        , user_(user)
        , fallbackName_(std::move(fallbackName))
        , role_(std::move(role))
        , contextMenu_(std::move(contextMenu))
        , changeRole_(std::move(changeRole))
    {
        setMinimumHeight(MemberRowHeight);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        setObjectName(QStringLiteral("channelMemberRow"));
        setProperty("memberUserId", user_ ? user_->id : fallbackName_);
        setContextMenuPolicy(Qt::CustomContextMenu);

        auto* layout = new QHBoxLayout(this);
        layout->setContentsMargins(6, 3, 8, 3);
        layout->setSpacing(8);

        avatar_ = new QLabel(this);
        avatar_->setFixedSize(MemberAvatarSize, MemberAvatarSize);
        avatar_->setAlignment(Qt::AlignCenter);
        layout->addWidget(avatar_);

        name_ = new QLabel(this);
        name_->setTextInteractionFlags(Qt::NoTextInteraction);
        layout->addWidget(name_, 3);

        roleLabel_ = new QLabel(this);
        roleLabel_->setObjectName(QStringLiteral("memberRole"));
        roleLabel_->setTextInteractionFlags(Qt::NoTextInteraction);
        layout->addWidget(roleLabel_, 1);

        customStatus_ = new QLabel(this);
        customStatus_->setObjectName(QStringLiteral("memberCustomStatus"));
        customStatus_->setTextFormat(Qt::RichText);
        customStatus_->setMinimumWidth(0);
        customStatus_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        layout->addWidget(customStatus_, 2);

        connect(this, &QWidget::customContextMenuRequested, this,
                [this](const QPoint& pos) {
            if (contextMenu_) {
                contextMenu_(user_, mapToGlobal(pos));
            }
        });

        if (user_) {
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

    void setRole(QString role, bool editable, bool admin, bool pending)
    {
        role_ = std::move(role);
        roleLabel_->setText(role_);
        if (editable && !roleEditor_) {
            roleEditor_ = new QComboBox(this);
            roleEditor_->setObjectName(QStringLiteral("memberRoleEditor"));
            roleEditor_->setAccessibleName(QObject::tr("Channel role"));
            roleEditor_->addItem(QObject::tr("Member"), false);
            roleEditor_->addItem(QObject::tr("Channel admin"), true);
            roleEditor_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
            roleEditor_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
            static_cast<QHBoxLayout*>(layout())->insertWidget(3, roleEditor_, 1);
            connect(roleEditor_, QOverload<int>::of(&QComboBox::activated), this,
                    [this](int index) {
                if (changeRole_)
                    changeRole_(roleEditor_->itemData(index).toBool());
            });
        }
        roleLabel_->setVisible(!editable);
        if (roleEditor_) {
            roleEditor_->setCurrentIndex(admin ? 1 : 0);
            roleEditor_->setEnabled(editable && !pending);
            roleEditor_->setVisible(editable);
        }
    }

protected:
    void changeEvent(QEvent* event) override
    {
        QWidget::changeEvent(event);
        if (event && (event->type() == QEvent::PaletteChange
                      || event->type() == QEvent::ApplicationPaletteChange
                      || event->type() == QEvent::StyleChange)) {
            updateAvatar();
        }
    }

private:
    void updateText()
    {
        name_->setText(memberDisplayName(user_, fallbackName_));
        roleLabel_->setText(role_);
        customStatus_->clear();
        customStatus_->setToolTip({});
        if (!user_) return;
        const auto& custom = user_->props.customStatus;
        const auto expiry = QDateTime::fromString(custom.expiresAt, Qt::ISODateWithMs);
        if (expiry.isValid() && expiry <= QDateTime::currentDateTimeUtc()) return;
        QString icon;
        if (!custom.emoji.isEmpty() && account_) {
            const auto emoji = account_->emojiRegistry().resolveByName(custom.emoji);
            icon = emoji ? emoji->unicodeString : QStringLiteral(":%1:").arg(custom.emoji);
            icon = icon.contains(QStringLiteral("<img"), Qt::CaseInsensitive)
                ? EmojiPresentation::normalizeHtml(icon, font(), EmojiPresentation::Mode::Reaction,
                                                   &account_->emojiRegistry())
                : icon.toHtmlEscaped();
        }
        customStatus_->setText(icon + (icon.isEmpty() || custom.text.isEmpty() ? QString() : QStringLiteral(" "))
                               + custom.text.toHtmlEscaped());
        customStatus_->setToolTip(custom.text);
    }

    void updateAvatar()
    {
        if (!user_ || user_->avatar.isNull()) {
            avatar_->clear();
            return;
        }
        const QPixmap pixmap = avatarPixmap(user_->avatar);
        if (pixmap.isNull())
            return;
        avatar_->setPixmap(AvatarUtils::withStatus(
            pixmap,
            MemberAvatarSize,
            user_->status,
            MemberPresenceBadgeSize,
            palette().color(QPalette::Window)));
    }

    QPointer<Account> account_;
    const BackendUser* user_ = nullptr;
    QString fallbackName_;
    QString role_;
    std::function<void(const BackendUser*, const QPoint&)> contextMenu_;
    std::function<void(bool)> changeRole_;
    QComboBox* roleEditor_ = nullptr;
    QLabel* avatar_ = nullptr;
    QLabel* name_ = nullptr;
    QLabel* roleLabel_ = nullptr;
    QLabel* customStatus_ = nullptr;
};

class ChannelMemberLongList final : public LongListWidget
{
public:
    using Factory = std::function<QWidget*(int)>;

    ChannelMemberLongList(Factory factory, QWidget* parent)
        : LongListWidget(parent)
        , factory_(std::move(factory))
    {
    }

protected:
    QWidget* createItemWidget(int index) override
    {
        return factory_ ? factory_(index) : nullptr;
    }

private:
    Factory factory_;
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
        QStringLiteral("Channel Members - Mattermost"),
        QStringLiteral("Members of channel '") + channel.display_name + QStringLiteral("':"),
        QStringLiteral("Filter users by name:"),
        {QDialogButtonBox::Close},
        QString(),
    };
    FilterListDialog::create(dialogCfg);
    addMembersButton = ui->buttonBox->addButton(tr("Add members…"), QDialogButtonBox::ActionRole);
    addMembersButton->setObjectName(QStringLiteral("addChannelMembersButton"));
    addMembersButton->hide();
    connect(addMembersButton, &QPushButton::clicked,
            this, &ViewChannelMembersListDialog::addMembers);

    ui->tableWidget->hide();
    const int tableIndex = ui->verticalLayout->indexOf(ui->tableWidget);

    QWidget* header = createHeaderRow();
    ui->verticalLayout->insertWidget(std::max(0, tableIndex), header);

    memberList = new ChannelMemberLongList(
        [this](int index) { return createMemberRow(index); }, this);
    memberList->setDefaultItemHeight(MemberRowHeight);
    memberList->setMaterializationLimit(120);
    memberList->setRequestBlockSize(24);
    memberList->setPrefetchScreens(1);
    ui->verticalLayout->insertWidget(std::max(0, tableIndex) + 1, memberList, 1);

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
        state.editable, state.admin, state.pending);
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

QWidget* ViewChannelMembersListDialog::createHeaderRow()
{
    auto* header = new QWidget(this);
    auto* layout = new QHBoxLayout(header);
    layout->setContentsMargins(6, 0, 8, 0);
    layout->setSpacing(8);

    auto* avatarSpacer = new QWidget(header);
    avatarSpacer->setFixedWidth(MemberAvatarSize);
    layout->addWidget(avatarSpacer);

    auto addHeader = [layout, header](
        const QString& text, int stretch, const QString& objectName = QString()) {
        auto* label = new QLabel(text, header);
        if (!objectName.isEmpty()) {
            label->setObjectName(objectName);
        }
        QFont font = label->font();
        font.setBold(true);
        label->setFont(font);
        layout->addWidget(label, stretch);
    };
    addHeader(tr("Full Name"), 3);
    addHeader(tr("Role"), 1, QStringLiteral("memberRoleHeader"));
    addHeader(tr("Custom status"), 2);
    return header;
}

QWidget* ViewChannelMembersListDialog::createMemberRow(int index)
{
    const BackendUser* user = directory.userAt(index);
    const QString userId = directory.userIdAt(index);
    if (userId.isEmpty()) return nullptr;
    if (!profileAccount) return nullptr;
    auto* row = new ChannelMemberRow(
        *profileAccount, user, userId, roleLabel(directory.roleState(userId).kind),
        [this](const BackendUser* rowUser, const QPoint& globalPos) {
            showMemberContextMenu(rowUser, globalPos);
        }, [this, userId](bool admin) { directory.setMemberRole(userId, admin); });
    refreshMemberRoleRow(row);
    return row;
}

void ViewChannelMembersListDialog::showMemberContextMenu(
    const BackendUser* user,
    const QPoint& globalPos)
{
    if (!user) {
        return;
    }
    QMenu menu(this);
    addContextMenuActions(
        menu, QVariant::fromValue(const_cast<BackendUser*>(user)));
    if (!menu.isEmpty()) {
        menu.exec(globalPos);
    }
}

void ViewChannelMembersListDialog::addContextMenuActions(
    QMenu& menu,
    const QVariant& selectedItemData)
{
    BackendUser* user = selectedItemData.value<BackendUser*>();
    if (!user) {
        return;
    }

    UserListDialog::addContextMenuActions(menu, selectedItemData);

    const auto state = directory.roleState(user->id);
    if (state.contextAction && !state.pending) {
        QAction* roleAction = menu.addAction(state.admin
            ? tr("Make Channel Member") : tr("Make Channel Admin"));
        roleAction->setObjectName(state.admin
            ? QStringLiteral("makeChannelMemberAction")
            : QStringLiteral("makeChannelAdminAction"));
        const QString userId = user->id;
        connect(roleAction, &QAction::triggered, this,
                [this, userId, admin = state.admin] { directory.setMemberRole(userId, !admin); });
    }

    menu.addAction(tr("Remove from channel"), this, [this, id = user->id] {
        if (directory.active()) backend.removeUserFromChannel(channel, id);
    });
}

} /* namespace Mattermost */
