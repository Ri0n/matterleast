// SPDX-License-Identifier: MIT
#include "NotificationExceptions.h"
#include "backend/Account.h"
#include "backend/Backend.h"
#include "backend/Storage.h"
#include "backend/types/BackendChannel.h"
#include "backend/types/BackendTeam.h"

#include <QApplication>
#include <QComboBox>
#include <QDateTime>
#include <QFormLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLocale>
#include <QPushButton>
#include <QSignalBlocker>
#include <QTimer>
#include <QVBoxLayout>

namespace Mattermost {

QString NotificationExceptions::modeLabel(Mode mode)
{
    switch (mode) {
    case Mode::Inherit: return tr("Use defaults");
    case Mode::AlwaysSound: return tr("Always notify with sound");
    case Mode::AlwaysPopup: return tr("Always notify without sound");
    case Mode::Silent: return tr("Default notifications without sound");
    case Mode::Off: return tr("No message notifications");
    }
    return {};
}

NotificationExceptions::NotificationExceptions(const QList<Account*>& accounts, QWidget* parent)
    : QWidget(parent)
{
    auto* layout = new QVBoxLayout(this);
    auto* hint = new QLabel(tr("Add exceptions from the Notifications menu of a category or conversation. "
                               "Conversation rules take priority. Server mutes and pauses still apply."), this);
    hint->setWordWrap(true);
    layout->addWidget(hint);
    list_ = new QTreeWidget(this);
    list_->setObjectName(QStringLiteral("notificationExceptions"));
    list_->setRootIsDecorated(false);
    list_->setHeaderLabels({tr("Category or conversation"), tr("Server"), tr("Messages")});
    list_->header()->setStretchLastSection(false);
    list_->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    list_->header()->setSectionResizeMode(1, QHeaderView::Interactive);
    list_->header()->setSectionResizeMode(2, QHeaderView::Interactive);
    list_->setColumnWidth(2, 170);
    layout->addWidget(list_, 1);
    auto* empty = new QLabel(tr("No exceptions"), this);
    layout->addWidget(empty, 0, Qt::AlignCenter);
    auto* form = new QFormLayout;
    auto* mode = new QComboBox(this);
    mode->setObjectName(QStringLiteral("notificationExceptionMode"));
    for (int i = 0; i <= int(Mode::Off); ++i)
        mode->addItem(modeLabel(Mode(i)));
    form->addRow(tr("Messages"), mode);
    auto* pause = new QComboBox(this);
    pause->setObjectName(QStringLiteral("notificationExceptionPause"));
    form->addRow(tr("Pause"), pause);
    layout->addLayout(form);
    auto* remove = new QPushButton(tr("Delete exception"), this);
    remove->setObjectName(QStringLiteral("deleteNotificationException"));
    remove->setAutoDefault(false);
    layout->addWidget(remove, 0, Qt::AlignRight);

    for (auto* account : accounts) {
        if (!account) continue;
        auto& service = account->conversations();
        const auto* record = account->record();
        const auto server = record && !record->name.isEmpty() ? record->name : account->id();
        connect(account, &Account::sessionChanged, this, [this, account](Backend*) {
            if (isVisible()) refreshNames(account);
        });
        connect(&service, &ConversationsManager::notificationChannelNameChanged,
                this, [this, account](const QString& id) {
            for (int i = 0; i < list_->topLevelItemCount(); ++i) {
                auto* item = list_->topLevelItem(i);
                const auto& entry = entries_.at(item->data(0, Qt::UserRole).toInt());
                if (entry.account == account && !entry.category && entry.id == id)
                    updateName(item);
            }
        });
        for (bool category : {true, false}) {
            for (const auto& id : service.notificationRuleIds(category)) {
                const auto rule = service.notificationRule(id, category);
                auto* item = new QTreeWidgetItem(list_, {QString(), server, modeLabel(rule.mode)});
                item->setData(0, Qt::UserRole, int(entries_.size()));
                item->setToolTip(1, server);
                entries_.append(Entry{account, id, category, rule, rule});
                updateName(item);
            }
        }
    }
    list_->sortItems(0, Qt::AscendingOrder);
    connect(qApp, &QApplication::focusChanged, this, [this](QWidget* old, QWidget* next) {
        if (old && next && isAncestorOf(old) && !isAncestorOf(next) && next->window() == window())
            prune();
    });
    const auto select = [this, mode, pause, remove, empty](QTreeWidgetItem* item) {
        const QSignalBlocker blockMode(mode), blockPause(pause);
        for (QWidget* control : QList<QWidget*>{mode, pause, remove}) control->setEnabled(item != nullptr);
        mode->setCurrentIndex(-1);
        pause->clear();
        empty->setVisible(list_->topLevelItemCount() == 0);
        if (!item) return;
        const auto rule = entries_.at(item->data(0, Qt::UserRole).toInt()).edited;
        mode->setCurrentIndex(int(rule.mode));
        pause->addItem(tr("No pause"), 0);
        pause->addItem(QObject::tr("Mute for 10 minutes"), 10);
        pause->addItem(QObject::tr("Mute for 1 hour"), 60);
        pause->addItem(QObject::tr("Mute for 6 hours"), 360);
        if (rule.paused()) {
            pause->addItem(rule.until < 0 ? tr("Indefinite")
                : tr("Until %1").arg(QLocale().toString(QDateTime::fromMSecsSinceEpoch(rule.until), QLocale::ShortFormat)), -1);
            pause->setCurrentIndex(pause->count() - 1);
        }
    };
    connect(list_, &QTreeWidget::currentItemChanged, this, [this, select, empty](QTreeWidgetItem* current, QTreeWidgetItem* previous) {
        if (previous && !entries_.at(previous->data(0, Qt::UserRole).toInt()).edited.active()) {
            // Defer structural changes until Qt has finished updating selection.
            previous->setHidden(true);
            QTimer::singleShot(0, this, [this, previous, empty] {
                delete previous;
                empty->setVisible(!list_->topLevelItemCount());
            });
        }
        select(current);
    });
    connect(mode, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int index) {
        auto* item = list_->currentItem();
        if (!item || index < 0) return;
        auto& rule = entries_[item->data(0, Qt::UserRole).toInt()].edited;
        rule.mode = Mode(index);
        item->setText(2, modeLabel(rule.mode));
    });
    connect(pause, qOverload<int>(&QComboBox::currentIndexChanged), this, [this, pause](int index) {
        auto* item = list_->currentItem();
        if (!item || index < 0) return;
        auto& entry = entries_[item->data(0, Qt::UserRole).toInt()];
        const int minutes = pause->itemData(index).toInt();
        entry.edited.until = minutes < 0 ? entry.original.until
            : minutes == 0 ? 0 : QDateTime::currentMSecsSinceEpoch() + minutes * 60000;
    });
    connect(remove, &QPushButton::clicked, this, [this] {
        auto* item = list_->currentItem();
        if (!item) return;
        entries_[item->data(0, Qt::UserRole).toInt()].edited = {};
        prune();
    });
    if (list_->topLevelItemCount()) list_->setCurrentItem(list_->topLevelItem(0));
    select(list_->currentItem());
}

void NotificationExceptions::updateName(QTreeWidgetItem* item)
{
    const auto& entry = entries_.at(item->data(0, Qt::UserRole).toInt());
    if (!entry.account) return;
    auto& service = entry.account->conversations();
    auto* storage = entry.account->storage();
    QString name;
    QString teamId;
    if (entry.category) {
        if (const auto* group = service.notificationCategory(entry.id)) {
            name = group->displayName.isEmpty() ? group->type : group->displayName;
            teamId = group->teamId;
        }
    } else {
        name = service.notificationChannelName(entry.id);
        const auto* channel = storage->getChannelById(entry.id);
        if (channel && channel->team) teamId = channel->team->id;
    }
    const bool unresolved = name.isEmpty();
    if (name.isEmpty() && !entry.category)
        name = entry.account->backend() ? tr("Unknown conversation — %1").arg(entry.id)
                                        : tr("Server offline — %1").arg(entry.id);
    if (name.isEmpty()) name = entry.id;
    if (entry.category) name = tr("Category — %1").arg(name);
    if (const auto* team = storage->getTeamById(teamId))
        name += QStringLiteral(" · ") + team->display_name;
    item->setText(0, name);
    item->setToolTip(0, unresolved ? name : name + QLatin1Char('\n') + entry.id);
}

void NotificationExceptions::showEvent(QShowEvent* event)
{
    QWidget::showEvent(event);
    refreshNames();
}

void NotificationExceptions::refreshNames(Account* only)
{
    QSet<Account*> missing;
    for (int i = 0; i < list_->topLevelItemCount(); ++i) {
        auto* item = list_->topLevelItem(i);
        const auto& entry = entries_.at(item->data(0, Qt::UserRole).toInt());
        if (!entry.account || (only && entry.account != only)) continue;
        updateName(item);
        if (entry.category || !entry.edited.active()) continue;
        auto& service = entry.account->conversations();
        if (service.notificationChannelName(entry.id).isEmpty())
            missing.insert(entry.account.data());
        service.resolveNotificationChannelName(entry.id);
    }
    for (auto* account : missing) account->recoverNotificationLabels();
}

void NotificationExceptions::prune()
{
    auto* item = list_->currentItem();
    if (!item || entries_.at(item->data(0, Qt::UserRole).toInt()).edited.active()) return;
    const int row = list_->indexOfTopLevelItem(item);
    list_->setCurrentItem(list_->topLevelItemCount() == 1 ? nullptr
        : list_->topLevelItem(row == 0 ? 1 : row - 1));
}

void NotificationExceptions::hideEvent(QHideEvent* event)
{
    prune();
    QWidget::hideEvent(event);
}

void NotificationExceptions::apply()
{
    for (const auto& entry : entries_) {
        if (!entry.account) continue;
        auto& service = entry.account->conversations();
        auto rule = service.notificationRule(entry.id, entry.category);
        const bool modeChanged = entry.edited.mode != entry.original.mode;
        const bool pauseChanged = entry.edited.until != entry.original.until;
        if (!modeChanged && !pauseChanged) continue;
        if (modeChanged) rule.mode = entry.edited.mode;
        if (pauseChanged) rule.until = entry.edited.until;
        service.setNotificationRule(entry.id, entry.category, rule);
    }
}

} // namespace Mattermost
