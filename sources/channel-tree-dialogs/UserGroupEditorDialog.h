#pragma once

#include <QDialog>

class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class QTableWidget;

namespace Mattermost {
class UserGroupsModel;

// Renders the shared staged editor; does not perform server requests or own membership.
class UserGroupEditorDialog final : public QDialog
{
public:
    explicit UserGroupEditorDialog(UserGroupsModel& model, QWidget* parent = nullptr);
    void reject() override;

private:
    void buildUi();
    void refresh();
    void updateSelection();
    void addSelectedPerson();
    void removeSelectedMember();

    UserGroupsModel& model;
    QLineEdit* displayNameEdit = nullptr;
    QLineEdit* mentionEdit = nullptr;
    QLineEdit* userSearchEdit = nullptr;
    QListWidget* userSearchResults = nullptr;
    QTableWidget* memberTable = nullptr;
    QLabel* memberCountLabel = nullptr;
    QLabel* statusLabel = nullptr;
    QPushButton* addPersonButton = nullptr;
    QPushButton* removeMemberButton = nullptr;
    QPushButton* retryButton = nullptr;
    QPushButton* saveButton = nullptr;
    QPushButton* closeButton = nullptr;
    bool mentionEditedManually = false;
};
}
