/**
 * @file UserListDialog.cpp
 * @brief
 * @author Lyubomir Filipov
 * @date Apr 16, 2022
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

#include "UserListDialog.h"
#include "graphics/AvatarImage.h"
#include "graphics/AvatarService.h"
#include "backend/Account.h"

#include <set>

#include <QDateTime>
#include <QDebug>
#include <QEvent>
#include <QLineEdit>
#include <QListWidget>
#include <QImageReader>
#include "ui/EmojiRaster.h"
#include <QPainter>
#include <QMenu>
#include <QMouseEvent>
#include <QPalette>
#include <QScrollBar>
#include <QTimer>

#include "backend/types/BackendChannelMember.h"
#include "backend/types/BackendTeamMember.h"
#include "backend/types/BackendUser.h"
#include "info-dialogs/UserProfileDialog.h"
#include "ui/AvatarUtils.h"
#include "DirectoryListWidgets.h"
#include "backend/types/UserCustomStatus.h"
#include "backend/emoji/EmojiInfo.h"
#include "backend/emoji/EmojiRegistry.h"
#include "ui_FilterListDialog.h"

namespace Mattermost {
namespace {

constexpr int UserListAvatarSize = 36;
constexpr int UserListPresenceBadgeSize = 9;

QIcon userListIcon(const BackendUser* user, const QColor& background)
{
    if (!user) return {};
    QPixmap avatar = avatarPixmap(user->avatar);
    if (avatar.isNull()) {
        avatar = QPixmap(UserListAvatarSize, UserListAvatarSize);
        avatar.fill(QApplication::palette().color(QPalette::Mid));
        QPainter painter(&avatar);
        painter.setPen(QApplication::palette().color(QPalette::Text));
        painter.drawText(avatar.rect(), Qt::AlignCenter, user->getDisplayName().left(1).toUpper());
    }
    return QIcon(AvatarUtils::withStatus(avatar,
                                         UserListAvatarSize,
                                         user->status,
                                         UserListPresenceBadgeSize,
                                         background));
}

} // namespace

UserListEntry::UserListEntry (const BackendUser* user, bool disabledItem)
:disabledItem (disabledItem)
,highlight (false)
{
	if (!user) {
		return;
	}

	fields[userName] = user->getDisplayName();

	if (!user->nickname.isEmpty()) {
		fields[userName] += " (" + user->nickname + ")";
	}

	fields[userStatus] = user->status;
	dataPointer = user;
}

UserListEntry::UserListEntry (const BackendTeamMember& teamMember)
:UserListEntry (teamMember.user)
{
	if (teamMember.isAdmin) {
		highlight = true;
	}
}

static QString timeToString (uint64_t timestamp)
{
	QDate currentDate = QDateTime::currentDateTime().date();
	QDateTime targetTime = QDateTime::fromMSecsSinceEpoch (timestamp);
	QDate targetDate = targetTime.date();

	QString format;

	if (currentDate.year() != targetDate.year()) {
		format = "dd MMM yyyy, hh:mm:ss";
	} else {
		format = "dd MMM, hh:mm:ss";
	}

	return targetTime.toString (format);
}

UserListEntry::UserListEntry (const BackendChannelMember& channelMember)
:UserListEntry (channelMember.user)
{
	fields[userMessageCount] = timeToString (channelMember.last_viewed_at);

	if (channelMember.isAdmin) {
		highlight = true;
	}
}

UserListDialog::UserListDialog (const FilterListDialogConfig& cfg, const std::map<QString, BackendUser>& allUsers, const QSet<const BackendUser*>* alreadyExistingUsers, QWidget* parent)
:FilterListDialog (parent)
{
	std::set<UserListEntry> entrySet;

	for (auto& it: allUsers) {
		bool isAlreadyExisting = alreadyExistingUsers->find (&it.second) != alreadyExistingUsers->end();
		entrySet.emplace (&it.second, isAlreadyExisting);
	}

	create (cfg, entrySet, {"Full Name", "Status"});
}

UserListDialog::UserListDialog (const FilterListDialogConfig& cfg, const std::vector<const BackendUser*>& allUsers, const QSet<const BackendUser*>* alreadyExistingUsers, QWidget* parent)
:FilterListDialog (parent)
{
	std::set<UserListEntry> entrySet;

	for (auto& it: allUsers) {
		bool isAlreadyExisting = alreadyExistingUsers->find (it) != alreadyExistingUsers->end();
		entrySet.emplace (it, isAlreadyExisting);
	}

	create (cfg, entrySet, {"Full Name", "Status"});
}

UserListDialog::~UserListDialog ()
{
    clearVisualConnections();
}

const BackendUser* UserListDialog::getSelectedUser ()
{
	auto selection = itemList()->selectedItems();

	if (selection.size() == 0) {
		return nullptr;
	}

	return selection.first()->data(Qt::UserRole).value<BackendUser*>();
}

void UserListDialog::setProfileBackend(Backend* backend, Account* account)
{
    profileBackend = backend;
    profileAccount = account;
}

void UserListDialog::changeEvent(QEvent* event)
{
    FilterListDialog::changeEvent(event);
    if (!event || (event->type() != QEvent::PaletteChange
                   && event->type() != QEvent::ApplicationPaletteChange
                   && event->type() != QEvent::StyleChange)) {
        return;
    }

    const auto users = dataToItemMap.keys();
    for (const BackendUser* user : users) {
        refreshUserVisual(user);
    }
}

void UserListDialog::create(const FilterListDialogConfig& cfg,
                            const std::set<UserListEntry>& users, const QStringList&)
{
    FilterListDialog::create(cfg);
    clearVisualConnections();
    dataToItemMap.clear();
    auto* list = itemList();
    list->clear();
    list->viewport()->installEventFilter(this);
    if (profileBackend && !avatarViewportTrackingInstalled) {
        avatarViewportTrackingInstalled = true;
        connect(list->verticalScrollBar(), &QScrollBar::valueChanged,
                this, [this](int) { ensureVisibleAvatars(); });
        connect(ui->filterLineEdit, &QLineEdit::textChanged, this, [this] {
            QTimer::singleShot(0, this, [this] { ensureVisibleAvatars(); });
        });
    }

    for (const UserListEntry& entry : users) {
        const BackendUser* user = entry.dataPointer;
        if (!user) continue;
        auto* item = new QListWidgetItem(entry.fields[UserListEntry::userName], list);
        item->setData(Qt::UserRole, QVariant::fromValue(const_cast<BackendUser*>(user)));
        item->setData(DirectoryMetaRole, QStringLiteral("@") + user->username
            + (entry.highlight ? tr(" · Team admin") : QString()));
        dataToItemMap[user] = item;
        if (entry.disabledItem) {
            item->setForeground(list->palette().brush(QPalette::Disabled, QPalette::Text));
            item->setToolTip(cfg.disabledItemTooltip);
        }
        if (entry.highlight) {
            QFont font = item->font();
            font.setBold(true);
            item->setFont(font);
        }
        refreshUserVisual(user);
        visualConnections.push_back(connect(user, &BackendUser::onAvatarChanged, this,
            [this, user] { refreshUserVisual(user); }));
        visualConnections.push_back(connect(user, &BackendUser::onStatusChanged, this,
            [this, user] { refreshUserVisual(user); }));
        visualConnections.push_back(connect(user, &BackendUser::onCustomStatusChanged, this,
            [this, user] { refreshUserVisual(user); }));
    }
    if (profileAccount) {
        visualConnections.push_back(connect(&profileAccount->emojiRegistry(), &EmojiRegistry::customEmojiAdded,
            this, [this](const QString& name) {
                for (const auto* user : dataToItemMap.keys()) {
                    if (UserCustomStatus::name(*user) == name) refreshUserVisual(user);
                }
            }));
    }
    setItemCountLabel(static_cast<uint32_t>(list->count()));
    applyFilter(ui->filterLineEdit->text());
    QTimer::singleShot(0, this, [this] { ensureVisibleAvatars(); });
}

void UserListDialog::clearVisualConnections()
{
    for (const QMetaObject::Connection& connection : visualConnections) {
        QObject::disconnect(connection);
    }
    visualConnections.clear();
}

void UserListDialog::refreshUserVisual(const BackendUser* user)
{
    if (!user) return;
    auto it = dataToItemMap.constFind(user);
    if (it == dataToItemMap.cend() || !it.value()) return;
    auto* item = it.value();
    item->setIcon(userListIcon(user, itemList()->palette().color(QPalette::Base)));
    const QString name = UserCustomStatus::name(*user);
    QString status;
    QIcon statusIcon;
    if (!name.isEmpty()) {
        const auto emoji = profileAccount ? profileAccount->emojiRegistry().resolveByName(name)
                                          : EmojiInfo::resolveBuiltInByName(name);
        const QString imagePath = emoji ? EmojiRegistry::presentationImagePath(*emoji) : QString();
        if (!imagePath.isEmpty()) {
            const QString path = EmojiRaster::sourcePath(imagePath);
            QImageReader reader(path);
            reader.setDecideFormatFromContent(true);
            const auto size = reader.size();
            if (size.isValid()) reader.setScaledSize(size.scaled(QSize(24, 24), Qt::KeepAspectRatio));
            const auto image = reader.read();
            if (!image.isNull()) statusIcon = QIcon(QPixmap::fromImage(image));
        }
        if (statusIcon.isNull()) {
            status = emoji && imagePath.isEmpty() && !emoji->unicodeString.contains(QStringLiteral("<img"), Qt::CaseInsensitive)
                ? emoji->unicodeString : QStringLiteral(":%1:").arg(name);
        }
    }
    const auto statusText = UserCustomStatus::text(*user);
    if (!status.isEmpty() && !statusText.isEmpty()) status += QLatin1Char(' ');
    status += statusText;
    item->setData(DirectoryStatusRole, status);
    item->setData(DirectoryStatusIconRole, statusIcon);
}

void UserListDialog::ensureVisibleAvatars()
{
    if (!profileBackend || !profileAccount || dataToItemMap.isEmpty()) return;
    auto* list = itemList();
    auto* avatars = AvatarService::forAccount(*profileAccount);
    if (!avatars) return;
    const QRect viewport = list->viewport()->rect();
    auto* first = list->itemAt(QPoint(1, 1));
    int row = first ? list->row(first) : 0;
    for (; row < list->count(); ++row) {
        auto* item = list->item(row);
        if (item->isHidden()) continue;
        const QRect bounds = list->visualItemRect(item);
        if (bounds.top() > viewport.bottom()) break;
        if (!bounds.intersects(viewport)) continue;
        auto* user = item->data(Qt::UserRole).value<BackendUser*>();
        if (user) avatars->ensureAvatar(*user);
    }
}

void UserListDialog::setItemCountLabel (uint32_t count)
{
	ui->usersCountLabel->setText(QString::number(count) + (count == 1 ? " user" : " users"));
}

void UserListDialog::showUserProfile(const BackendUser& user)
{
    if (profileAccount) UserProfileDialog::showTransient(*profileAccount, user, this);
    else UserProfileDialog::showTransient(user, this);
}

bool UserListDialog::eventFilter(QObject* watched, QEvent* event)
{
    const auto* existingList = static_cast<const UserListDialog*>(this)->itemList();
    if (!existingList || watched != existingList->viewport())
        return FilterListDialog::eventFilter(watched, event);
    auto* list = itemList();
    if (event->type() == QEvent::Leave) {
        list->viewport()->unsetCursor();
        pressedDirectoryIndex = QPersistentModelIndex();
        pressedDirectoryAction = 0;
    }
    if (event->type() != QEvent::MouseButtonPress && event->type() != QEvent::MouseButtonRelease
        && event->type() != QEvent::MouseButtonDblClick && event->type() != QEvent::MouseMove)
        return FilterListDialog::eventFilter(watched, event);
    const auto* mouse = static_cast<QMouseEvent*>(event);
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    const QPoint pos = mouse->position().toPoint();
#else
    const QPoint pos = mouse->pos();
#endif
    const auto index = list->indexAt(pos);
    const auto* user = index.data(Qt::UserRole).value<BackendUser*>();
    int action = 0;
    if (user) {
        const auto bounds = list->visualRect(index);
        if (DirectoryItemDelegate::avatarRect(bounds).contains(pos)) action = 1;
        else if (DirectoryItemDelegate::removeRect(bounds, QFontMetrics(list->item(index.row())->font().resolve(list->font())),
                     index.data(DirectoryRemoveRole).toString()).contains(pos)) action = 2;
    }
    if (event->type() == QEvent::MouseMove) {
        if (action) list->viewport()->setCursor(Qt::PointingHandCursor);
        else list->viewport()->unsetCursor();
        return FilterListDialog::eventFilter(watched, event);
    }
    if (mouse->button() != Qt::LeftButton)
        return FilterListDialog::eventFilter(watched, event);
    if (event->type() == QEvent::MouseButtonPress || event->type() == QEvent::MouseButtonDblClick) {
        pressedDirectoryIndex = action ? QPersistentModelIndex(index) : QPersistentModelIndex();
        pressedDirectoryAction = action;
        return action || FilterListDialog::eventFilter(watched, event);
    }
    const int pressed = pressedDirectoryAction;
    const bool activate = pressed && pressed == action && pressedDirectoryIndex == index;
    pressedDirectoryIndex = QPersistentModelIndex();
    pressedDirectoryAction = 0;
    if (activate && user) {
        if (action == 1) showUserProfile(*user);
        else removeDirectoryUser(*user);
    }
    return pressed || action || FilterListDialog::eventFilter(watched, event);
}

void UserListDialog::addContextMenuActions (QMenu& menu, const QVariant& selectedItemData)
{
	BackendUser *user = selectedItemData.value<BackendUser*>();

	if (!user) {
		qDebug() << "No user at pointed item";
		return;
	}

	menu.addAction ("View Profile", [this, user] {
        showUserProfile(*user);
	});
}

void UserListDialog::removeRowByData (const BackendUser& user)
{
	auto it = dataToItemMap.find (&user);

	if (it == dataToItemMap.end()) {
		qDebug() << "removeRowByData: no item found with given data " << &user;
		return;
	}

	delete itemList()->takeItem(itemList()->row(it.value()));
	dataToItemMap.erase (it);
    applyFilter(ui->filterLineEdit->text());
}

} /* namespace Mattermost */
