/**
 * @file UserSearchDialog.h
 * @brief Server-backed user search and DM/GM conversation picker.
 */

#pragma once

#include <functional>
#include <memory>

#include <QMap>
#include <QPointer>
#include <QSet>
#include <QTimer>
#include <QVector>

#include "UserListDialog.h"
#include "backend/UserDiscovery.h"

class QLayout;
class QLabel;
class QPushButton;
class QToolButton;
class QWidget;

namespace Mattermost {

class Backend;
class BackendChannel;

class UserSearchDialog : public UserListDialog {
public:
    using Mode = UserDiscovery::Mode;

    UserSearchDialog(Backend& backend,
                     const FilterListDialogConfig& cfg,
                     UserSearchOptions options,
                     const QSet<QString>& disabledUserIds = {},
                     QWidget* parent = nullptr,
                     Mode mode = Mode::UserSelection, Account* account = nullptr);

    static UserSearchDialog* showConversationPicker(Backend& backend,
                                                    QWidget* parent = nullptr, Account* account = nullptr);

    static UserSearchDialog* showChannelMemberPicker(Backend& backend,
                                                      BackendChannel& channel,
                                                      QWidget* parent = nullptr, Account* account = nullptr);

    const BackendUser* getSelectedUser();
    void setItemCountLabel(uint32_t count) override;

public slots:
    void accept() override;

private:
    void setupConversationUi();
    void showUsers();

    void handleConversationDoubleClick(int row);
    void addParticipants(const QStringList& userIds,
                         const QString& preferredConversationId = QString());
    void removeParticipant(const QString& userId);
    void rebuildParticipantChips();
    void updateConversationActions();
    void openSelectedConversation();
    void createConversation();
    void addSelectedChannelMembers();
    void setAddingMembers(bool adding);

    QString conversationIdForRow(int row) const;
    QStringList participantIdsForRow(int row) const;

    Backend& backend;
    FilterListDialogConfig cfg;
    UserDiscovery discovery;
    QSet<QString> disabledUserIds;
    bool handledExistingConversation = false;
    Mode mode = Mode::UserSelection;

    QWidget* participantHost = nullptr;
    QLayout* participantLayout = nullptr;
    QPushButton* openConversationButton = nullptr;
    QPushButton* newConversationButton = nullptr;
    QPushButton* addMembersButton = nullptr;
    QLabel* memberError = nullptr;
    QPointer<BackendChannel> memberChannel;
    std::unique_ptr<QObject> memberBatch;
    bool addingMembers = false;
    QSet<QString> selectedParticipantIds;
    QString preferredConversationId;
};

} // namespace Mattermost
