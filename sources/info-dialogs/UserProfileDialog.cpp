/**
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

#include "backend/ActiveDirectory.h"
#include "UserProfileDialog.h"
#include "graphics/AvatarImage.h"
#include "graphics/AvatarService.h"
#include "backend/Account.h"
#include "ui_UserProfileDialog.h"


#include <QDialogButtonBox>
#include <QInputDialog>
#include <QLineEdit>
#include <QMessageBox>
#include "backend/DirectoryPolicy.h"
#include <QEvent>
#include <QLayoutItem>
#include <QPixmap>
#include <QPushButton>
#include <QTimer>

#include "backend/types/BackendUser.h"
#include "ui/UserStatusEmoji.h"
#include "ui/HoverEmoji.h"
#include "navigation/AppNavigationService.h"

namespace Mattermost {
namespace {

constexpr int ProfileAvatarSize = 128;

QString getString(const QString& str)
{
    return str.isEmpty() ? QStringLiteral("N/A") : str;
}

} // namespace

UserProfileDialog::UserProfileDialog(const BackendUser& user, QWidget* parent)
    : UserProfileDialog(nullptr, user, parent)
{
}

UserProfileDialog::UserProfileDialog(Account& account, const BackendUser& user, QWidget* parent)
    : UserProfileDialog(&account, user, parent)
{
}

UserProfileDialog::UserProfileDialog(Account* account,
                                     const BackendUser& user, QWidget* parent)
    : QDialog(parent)
    , ui(new Ui::UserProfileDialog)
{
    ui->setupUi(this);

    // Keep the primary profile action on the same baseline as Close. ActionRole
    // is ordered on the opposite side of the standard reject/close buttons by
    // the active platform style, instead of maintaining a second button row.
    ui->buttonBox->addButton(ui->messageButton, QDialogButtonBox::ActionRole);
    while (QLayoutItem* item = ui->actionsLayout->takeAt(0)) {
        delete item;
    }

    ui->avatar->setAlignment(Qt::AlignCenter);
    renderProfile(user);
    ui->messageButton->setVisible(account && !user.id.isEmpty());
    if (!account || user.id.isEmpty())
        return;

    connect(account, &QObject::destroyed, this, &QDialog::close);
    connect(&account->emojiRegistry(), &EmojiRegistry::customEmojiAdded, this, [this](const QString& name) {
        const auto* stored = model.user();
        if (stored && UserStatusEmoji::name(*stored) == name)
            refreshCustomStatus(*stored);
    });
    connect(&model, &UserProfileModel::changed, this, &UserProfileDialog::refreshProfile);
    connect(&model, &UserProfileModel::actionFinished, this,
        [this](const QString&, const QString&, const QString&, bool success, const QString& error) {
            if (!success)
                ui->messageButton->setToolTip(error);
        });
    connect(&model, &UserProfileModel::conversationReady, this, [this](const QString& accountId, const QString& channel) {
        auto* owner = model.account();
        if (!owner || owner->id() != accountId)
            return;
        // The profile may belong to a post in the outgoing thread. Finish
        // the dialog before navigation retires its parent and restores focus.
        const QPointer<Account> accountGuard(owner);
        const QString destination = channel;
        accept();
        if (accountGuard)
            emit accountGuard->navigation().conversationSelectionRequested(destination);
    });
    connect(ui->messageButton, &QPushButton::clicked, this, &UserProfileDialog::startDirectMessage);
    model.open(*account, user.id);
#ifdef MATTERLEAST_HAS_DIRECTORY
    if (auto* directory = ActiveDirectory::get(account->backend())) {
        auto* organization = new QLabel(this);
        organization->setTextFormat(Qt::PlainText);
        organization->setTextInteractionFlags(Qt::TextSelectableByMouse);
        organization->setWordWrap(true);
        ui->verticalLayout_2->insertWidget(1, organization);
        auto* link = new QPushButton(tr("Link domain login…"), this);
        ui->verticalLayout_2->insertWidget(2, link);
        connect(link, &QPushButton::clicked, directory, [this, directory] {
            const auto* person = model.user();
            if (!person) return;
            QPointer<ActiveDirectory> guard(directory);
            bool ok = false;
            const auto login = QInputDialog::getText(this, tr("Active Directory"),
                tr("Exact domain login for this session. Leave empty to reset."),
                QLineEdit::Normal, directory->manualLogin(person->id), &ok).trimmed();
            if (!ok || !guard || !model.user()) return;
            if (!login.isEmpty() && !DirectoryPolicy::validLogin(login)) {
                QMessageBox::warning(this, tr("Active Directory"), tr("Enter a login without a domain prefix."));
                return;
            }
            guard->setLogin(*model.user(), login);
        });
        connect(directory, &QObject::destroyed, link, &QWidget::hide);
        const auto refresh = [this, directory, organization, link] {
            const auto* person = model.user();
            link->setVisible(directory->enabled() && person);
            const auto login = person ? directory->loginFor(*person) : QString();
            auto fields = person ? directory->profile(*person) : QStringList();
            const bool manual = person && !directory->manualLogin(person->id).isEmpty();
            if (manual) fields.prepend(tr("Linked to %1").arg(login));
            organization->setVisible(!fields.isEmpty());
            organization->setText(tr("Active Directory") + QLatin1Char('\n') + fields.join(QLatin1Char('\n')));
            if (person) directory->request(login, true, manual ? QString() : person->email);
        };
        connect(directory, &ActiveDirectory::changed, this, refresh);
        connect(directory, &QObject::destroyed, organization, &QWidget::hide);
        refresh();
    }
#endif
}

UserProfileDialog::~UserProfileDialog()
{
    delete ui;
}

void UserProfileDialog::refreshProfile()
{
    const auto* stored = model.user();
    ui->messageButton->setEnabled(!model.conversationPending() && model.canOpenConversation());
    ui->messageButton->setText(model.conversationPending() ? tr("Starting…") : tr("Message"));
    if (!stored)
        return;
    renderProfile(*stored);
    if (auto* account = model.account())
        AvatarService::forAccount(*account)->ensureAvatar(*stored);
}

void UserProfileDialog::renderProfile(const BackendUser& user)
{
    setWindowTitle(QStringLiteral("Profile for ") + user.getDisplayName()
                   + QStringLiteral(" - Mattermost"));
    if (!user.avatar.isNull()) {
        ui->avatar->setPixmap(avatarPixmap(user.avatar).scaled(ProfileAvatarSize, ProfileAvatarSize,
            Qt::KeepAspectRatio, Qt::SmoothTransformation));
    } else {
        ui->avatar->clear();
    }
    ui->fullnameValue->setText(user.first_name + QLatin1Char(' ') + user.last_name);
    ui->nicknameValue->setText(getString(user.nickname));
    ui->usernameValue->setText(user.username);
    ui->emailValue->setText(user.email);
    ui->positionValue->setText(getString(user.position));
    ui->statusValue->setText(user.status);
    ui->timezoneValue->setText(user.timezone.automaticTimezone);
    refreshCustomStatus(user);
}

void UserProfileDialog::refreshCustomStatus(const BackendUser& user)
{
    const QString emojiName = UserStatusEmoji::name(user);
    const QString message = UserStatusEmoji::text(user);
    const bool hasStatus = !emojiName.isEmpty() || !message.isEmpty();
    HoverEmoji::clear(ui->customStatusEmoji);
    if (!hasStatus) {
        ui->customStatusEmoji->clear();
        ui->customStatusText->clear();
        ui->customStatusRow->hide();
        return;
    }

    if (!emojiName.isEmpty()) {
        // Backend-less legacy dialogs can still render built-in emoji.
        static EmojiRegistry builtins;
        auto* owner = model.account();
        EmojiRegistry& registry = owner ? owner->emojiRegistry() : builtins;
        QString source;
        const QPixmap image = UserStatusEmoji::pixmap(
            registry, user, 20, ui->customStatusEmoji->font(), &source);
        if (!image.isNull()) {
            HoverEmoji::setLabel(ui->customStatusEmoji, image, source);
        } else {
            // Keep emoji-only statuses visible even if the image is still
            // being resolved from the server.
            ui->customStatusEmoji->setText(
                QStringLiteral(":%1:").arg(emojiName));
        }
        ui->customStatusEmoji->show();
    } else {
        ui->customStatusEmoji->clear();
        ui->customStatusEmoji->hide();
    }
    ui->customStatusText->setText(message);
    ui->customStatusText->setVisible(!message.isEmpty());
    // Show the containing row last, after the emoji-only layout is complete.
    ui->customStatusRow->show();
}

UserProfileDialog* UserProfileDialog::showTransient(Account& account,
                                                    const BackendUser& user,
                                                    QWidget* parent)
{
    return showTransient(new UserProfileDialog(account, user, parent));
}

UserProfileDialog* UserProfileDialog::showTransient(const BackendUser& user,
                                                    QWidget* parent)
{
    return showTransient(new UserProfileDialog(user, parent));
}

UserProfileDialog* UserProfileDialog::showTransient(UserProfileDialog* dialog)
{
    if (!dialog) {
        return nullptr;
    }
    dialog->setWindowModality(Qt::NonModal);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->show();
    dialog->raise();
    dialog->activateWindow();
    return dialog;
}

bool UserProfileDialog::event(QEvent* event)
{
    if (event && event->type() == QEvent::WindowDeactivate
        && isVisible() && !isModal()) {
        // Closing from inside WindowDeactivate can destroy a delete-on-close
        // instance while Qt is still dispatching this event. Queue the close to
        // the next event-loop turn; visually it is still an immediate dismissal.
        QTimer::singleShot(0, this, &QWidget::close);
    }
    return QDialog::event(event);
}

void UserProfileDialog::startDirectMessage()
{
    if (model.conversationPending() || !model.canOpenConversation())
        return;
    ui->messageButton->setToolTip({});
    model.requestConversation(QStringLiteral("desktop"));
}

} /* namespace Mattermost */
