#pragma once

#include <QDialog>
#include "application/UserGroupsModel.h"

class QLabel;
class QLineEdit;
class QPushButton;
class QTableWidget;

namespace Mattermost {
class Account;

// Widgets presentation of the same group directory/editor model as Quick.
class UserGroupsDialog final : public QDialog
{
public:
    explicit UserGroupsDialog(Account& account, QWidget* parent = nullptr);

private:
    void refresh();
    void updateSelection();
    void openSelectedGroup();
    void openEditor();

    UserGroupsModel model;
    QLineEdit* searchEdit = nullptr;
    QTableWidget* table = nullptr;
    QPushButton* openButton = nullptr;
    QPushButton* createButton = nullptr;
    QLabel* statusLabel = nullptr;
};
}
