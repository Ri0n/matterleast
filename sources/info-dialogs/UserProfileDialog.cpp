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

#include <QAction>
#include <QApplication>
#include <QDialogButtonBox>
#include <QEvent>
#include <QLayoutItem>
#include <QLineEdit>
#include <QPixmap>
#include <QPushButton>
#include <QTimer>
#include <QVBoxLayout>

#include "backend/types/BackendUser.h"
#include "ui/UserStatusEmoji.h"
#include "ui/HoverEmoji.h"
#include "navigation/AppNavigationService.h"

namespace Mattermost {
namespace {

constexpr int ProfileAvatarSize = 128;

bool setField(QLabel* label, QLabel* value, const QString& text)
{
    const bool visible = !text.trimmed().isEmpty();
    label->setAlignment(Qt::AlignLeft | Qt::AlignTop);
    value->setTextFormat(Qt::PlainText);
    value->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    value->setWordWrap(true);
    value->setText(text);
    label->setVisible(visible);
    value->setVisible(visible);
    return visible;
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
    ui->profileLayout->setAlignment(Qt::AlignTop);
    ui->organization->hide();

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
    if (auto* directory = ActiveDirectory::forSession(account->backend())) {
        auto* link = new QAction(tr("Link domain login…"), this);
        link->setObjectName(QStringLiteral("linkDomainLogin"));
        addAction(link);
        setContextMenuPolicy(Qt::ActionsContextMenu);
        connect(link, &QAction::triggered, directory, [this, directory] {
            const auto* person = model.user();
            if (!person || !directory->enabled()) return;

            auto* editor = new QDialog(this);
            editor->setAttribute(Qt::WA_DeleteOnClose);
            editor->setWindowTitle(tr("Active Directory"));
            auto* layout = new QVBoxLayout(editor);
            auto* help = new QLabel(tr("If the automatic match is missing or incorrect, enter this person's "
                                       "Active Directory login without the domain. MatterLeast will use it "
                                       "to look up their name and profile for this session only. "
                                       "Their Mattermost account stays unchanged."), editor);
            help->setWordWrap(true);
            layout->addWidget(help);
            auto* label = new QLabel(tr("Domain login (leave blank to restore automatic matching)"), editor);
            label->setWordWrap(true);
            layout->addWidget(label);
            auto* input = new QLineEdit(directory->manualLogin(person->id), editor);
            label->setBuddy(input);
            layout->addWidget(input);
            auto* error = new QLabel(tr("Enter a valid login without a domain prefix."), editor);
            error->setWordWrap(true);
            error->hide();
            layout->addWidget(error);
            auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, editor);
            layout->addWidget(buttons);
            connect(input, &QLineEdit::textChanged, editor, [buttons, error](const QString& text) {
                const auto login = text.trimmed();
                const bool valid = login.isEmpty() || DirectoryPolicy::validLogin(login);
                buttons->button(QDialogButtonBox::Ok)->setEnabled(valid);
                error->setVisible(!valid);
            });
            connect(buttons, &QDialogButtonBox::accepted, editor, &QDialog::accept);
            connect(buttons, &QDialogButtonBox::rejected, editor, &QDialog::reject);
            connect(directory, &QObject::destroyed, editor, &QDialog::reject);
            connect(directory, &ActiveDirectory::changed, editor, [directory, editor] {
                if (!directory->enabled()) editor->reject();
            });
            connect(editor, &QDialog::accepted, directory, [this, directory, input, id = person->id] {
                const auto* current = model.user();
                if (!current || current->id != id) return;
                directory->setLogin(*current, input->text().trimmed());
            });
            input->selectAll();
            editor->open();
        });
        connect(directory, &QObject::destroyed, link, &QObject::deleteLater);
        const auto refresh = [this, directory, link] {
            const auto* person = model.user();
            if (person) renderProfile(*person);
            link->setVisible(directory->enabled() && person);
            const auto login = person ? directory->loginFor(*person) : QString();
            const auto fields = person ? directory->profile(*person) : DirectoryPolicy::Profile{};
            const bool manual = person && !directory->manualLogin(person->id).isEmpty();
            bool any = false;
            any |= setField(ui->ad_nameLabel, ui->ad_nameValue, fields.name);
            any |= setField(ui->ad_positionLabel, ui->ad_positionValue, fields.position);
            any |= setField(ui->ad_departmentLabel, ui->ad_departmentValue, fields.department);
            any |= setField(ui->ad_companyLabel, ui->ad_companyValue, fields.company);
            any |= setField(ui->ad_managerLabel, ui->ad_managerValue, fields.manager);
            any |= setField(ui->ad_cityLabel, ui->ad_cityValue, fields.city);
            any |= setField(ui->ad_officeLabel, ui->ad_officeValue, fields.office);
            any |= setField(ui->ad_phoneLabel, ui->ad_phoneValue, fields.phone);
            any |= setField(ui->ad_emailLabel, ui->ad_emailValue, fields.email);
            any |= setField(ui->ad_matchedLoginLabel, ui->ad_matchedLoginValue, fields.matchedLogin);
            any |= setField(ui->ad_linkedLoginLabel, ui->ad_linkedLoginValue, manual ? login : QString());
            ui->organization->setVisible(any);
            if (person) directory->request(login, true, manual ? QString() : person->email);
        };
        connect(directory, &ActiveDirectory::changed, this, refresh);
        connect(directory, &QObject::destroyed, ui->organization, &QWidget::hide);
        connect(&model, &UserProfileModel::changed, this, [guard = QPointer<ActiveDirectory>(directory), refresh] {
            if (guard) refresh();
        });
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
    setField(ui->fullnameLabel, ui->fullnameValue, user.getDisplayName());
    setField(ui->nicknameLabel, ui->nicknameValue, user.nickname);
    setField(ui->usernameLabel, ui->usernameValue, user.username);
    setField(ui->emailLabel, ui->emailValue, user.email);
    setField(ui->positionLabel, ui->positionValue, user.position);
    setField(ui->statusLabel, ui->statusValue, user.status);
    setField(ui->timezoneLabel, ui->timezoneValue, user.timezone.automaticTimezone);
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
        // The child may open after deactivation or close before the queued
        // dismissal runs. Check ownership at both points.
        const auto ownsActiveWindow = [this] {
            const auto* modal = QApplication::activeModalWidget();
            const auto* popup = QApplication::activePopupWidget();
            return (modal && modal->parentWidget() == this)
                || (popup && popup->parentWidget() == this);
        };
        if (!ownsActiveWindow()) {
            QTimer::singleShot(0, this, [this, ownsActiveWindow] {
                if (!ownsActiveWindow()) close();
            });
        }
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
