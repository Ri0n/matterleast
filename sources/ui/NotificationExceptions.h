// SPDX-License-Identifier: MIT
#pragma once

#include <QList>
#include <QPointer>
#include <QTreeWidget>
#include <QWidget>
#include "backend/ConversationsManager.h"

namespace Mattermost {
class Account;

class NotificationExceptions final : public QWidget
{
    Q_OBJECT
public:
    using Mode = ConversationsManager::NotificationRule::Mode;
    static QString modeLabel(Mode mode);
    explicit NotificationExceptions(const QList<Account*>& accounts, QWidget* parent);
    void apply();

protected:
    void showEvent(QShowEvent* event) override;
    void hideEvent(QHideEvent* event) override;

private:
    struct Entry {
        QPointer<Account> account;
        QString id;
        bool category;
        ConversationsManager::NotificationRule original, edited;
    };
    QVector<Entry> entries_;
    QTreeWidget* list_ = nullptr;
    void refreshNames(Account* only = nullptr);
    void updateName(QTreeWidgetItem* item);
    void prune();
};
} // namespace Mattermost
