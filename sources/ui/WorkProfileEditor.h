// SPDX-License-Identifier: MIT
#pragma once
#include "backend/ActiveDirectory.h"
#ifdef MATTERLEAST_HAS_DIRECTORY
#include <QCoreApplication>
#include <QPointer>
#include <QWidget>
class QCheckBox;
class QComboBox;
class QDialog;

namespace Mattermost {
class Account;

class WorkProfileEditor final : public QWidget {
    Q_DECLARE_TR_FUNCTIONS(WorkProfileEditor)
public:
    WorkProfileEditor(Account& account, ActiveDirectory& service, QWidget* parent);
    static QWidget* settingsPage(const QList<Account*>& accounts, QDialog* dialog);
    static void open(Account& account, QWidget* parent);
    void save();
private:
    QPointer<ActiveDirectory> directory;
    QComboBox *source, *format;
    QCheckBox *search, *mail;
    bool dirty = false;
};
}
#endif
