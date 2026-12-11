#pragma once

#include <QToolButton>
#include <QString>
#include <QPointer>
#include <QHash>

class QEvent;
class QPaintEvent;
class QShowEvent;
class QHBoxLayout;
class QWidget;

namespace Mattermost {

class ChannelTree;
class Account;

/**
 * Compact active-team selector used by the left sidebar.
 *
 * ChannelTree keeps one logical root item per Mattermost team. The selector
 * installs the active TeamItem as QTreeView's root index, so that logical root
 * remains available to the existing category/DnD code but is never rendered;
 * its categories are the visual top level of the sidebar. Team-scoped actions
 * that used to live on the now-unrendered TeamItem context menu therefore also
 * need a discoverable entry point in this selector menu.
 */
class TeamSelectorLabel final : public QToolButton
{
    Q_OBJECT

public:
    explicit TeamSelectorLabel(QWidget* parent = nullptr);

    QString activeTeamId() const { return activeTeamId_; }
    void refreshPresentation();

    QWidget* createTeamToolbar(QWidget* parent, QWidget* leadingControl = nullptr);

    /** Switch the selector belonging to context's window, if one exists. */
    static bool activateTeam(QWidget* context, const QString& teamId, const QString& accountId = {});

protected:
    void showEvent(QShowEvent* event) override;
    void paintEvent(QPaintEvent* event) override;
    void changeEvent(QEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void attachTree();
    void refreshTeams();
    void rebuildTeamToolbar();
    void refreshTeamToolbarIcons();
    void rebuildMergedToolbar();
    void refreshMergedTeams();
    void showTeamMenu(const QPoint& position);
    bool selectMergedTeam(const QString& accountId, const QString& teamId, bool persist);
    QStringList teamsForAccount(const QString& accountId) const;
    bool merged() const;
    void updateTeamToolbarSelection();
    bool setActiveTeam(const QString& teamId, bool persist);
    bool hasTeamRoot(const QString& teamId) const;
    Account* liveAccount(const QString& accountId) const;
    void startConversation(const QString& accountId);
    void showPublicChannels(const QString& accountId, const QString& teamId);
    void addAnotherTeam(const QString& accountId);

    ChannelTree* tree_ = nullptr;
    QPointer<QWidget> _teamToolbar;
    QPointer<QWidget> _teamButtonsHost;
    QHBoxLayout* _teamButtonsLayout = nullptr;
    QString activeTeamId_;
    QString preferredTeamId_;
    QString pendingJoinedTeamId_;
    QString pendingJoinedAccountId_;
    bool refreshScheduled_ = false;
    bool mergedToolbar_ = false;
};

} // namespace Mattermost
