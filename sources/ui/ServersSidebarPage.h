#pragma once

#include <QWidget>

class QTreeView;
class QModelIndex;

namespace Mattermost {
class AccountManager;

// Shared-account domain model, per-Window Widgets presentation. No credentials
// or second account catalog live in this widget. QML can consume the same
// WorkspaceTreeModel and AccountManager mutation contract.
class ServersSidebarPage final : public QWidget
{
    Q_OBJECT
public:
    explicit ServersSidebarPage(AccountManager& accounts, QWidget* parent = nullptr);
    QWidget* toolbar() const { return _toolbar; }
    void applySidebarPalette(const QPalette& header, const QPalette& surface);

signals:
    void viewOpenRequested(const QString& viewId, const QString& accountId);
    void addServerRequested();
    void serverSettingsRequested(const QString& accountId);
    void disconnectRequested(const QString& accountId);
    void retryRequested(const QString& accountId);

private:
    void openSelected();
    void editLayout();

    AccountManager& _accounts;
    QWidget* _toolbar = nullptr;
    QTreeView* _tree = nullptr;
};

} // namespace Mattermost
