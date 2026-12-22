// SPDX-License-Identifier: MIT
#pragma once
#include "ShortcutHelp.h"
#include "TimelinePane.h"
#include "Composer.h"
#include "application/PostCollectionModel.h"
#include "application/ThreadFollowModel.h"
#include "application/ThreadSearch.h"
#include "backend/UserDiscovery.h"
#include "channel-tree/SidebarQueueSources.h"
#include "channel-tree/ChannelProjection.h"
#include <QPersistentModelIndex>
#include <functional>
#include "navigation/LinkHints.h"

class QNetworkReply;
class QProcess;
namespace Mattermost {

class ConversationBrowser final : public QObject
{
    Q_OBJECT
public:
    ConversationBrowser(AccountManager& manager, Terminal& terminal);
    ~ConversationBrowser() override;
    void paint(Terminal::Frame& frame, quint64 ticket);
    void cancelRead(bool pause = false);
    void frameWritten(quint64 ticket, bool current);
    void key(Terminal::Key input);
    void click(int x, int y);
    void wheel(Terminal::Key direction, int x, int y);
    void text(const QString& text, bool paste);
    void dispatch(const QString& value, bool paste);
    bool back();
    bool flush() { return !editor || editor->flush(); }
    void warn(const QString& reason) { status = reason; emit changed(); }
    bool retire(Account* account);

signals:
    void showServers();
    void showLayout();
    void changed();

private:
    using Key = Terminal::Key;
    using Location = TimelinePane::Location;
    struct Row {
        QPersistentModelIndex index;
        QStringList path;
        int depth;
    };
    enum class Panel { Chat, Preview, Switcher, Activity, Attention, Collection, People, Views };
    struct Choice { QString key, label; Location target; bool draft = false; };
    void setupCommands();
    void rebuildChoices();
    void closePanel();
    void panelKey(Key input);
    void panelText(const QString& value, bool paste);
    void paintPanel(Terminal::Frame& frame);
    void runCommand(const QString& line);
    void bindFollow();
    void fetchFile(int index);
    void confirm();
    std::function<void(bool)> actionResult();
    quint64 actionGeneration = 0;
    void selectChoice();
    void focusMatch(const QString& id);
    Account* commandAccount() const;
    Panel panel = Panel::Chat;
    SidebarTreeModel queueModel;
    SidebarQueueSources queue;
    UnreadViewFilters filters;
    ThreadFollowModel follow;
    PostCollectionModel collection;
    QPointer<Account> panelOwner;
    std::unique_ptr<UserDiscovery> people;
    std::unique_ptr<ThreadSearch> matches;
    QSet<QString> participants;
    QVector<Choice> choices;
    QString prompt, confirmation, confirmedKey;
    quint64 confirmedRevision = 0, panelGeneration = 0;
    int choice = 0;
    bool entering = false, creating = false;
    QPointer<QNetworkReply> download;
    void schedule();
    void reconcile();
    void flatten();
    void append(SidebarTreeNode& parent, const QStringList& path, int depth);
    void activate();
    void nextUnread();
    void showHints();
    void typeHint(QChar key);
    void navigate(bool forward);
    bool open(Location target, bool replay = false);
    void save();
    void compose(bool recovered);
    void pendingAction(bool retry);
    std::unique_ptr<Composer> editor;
    QString cancelId;
    void clear();
    void parent();
    void filter(const QString& value);
    TimelinePane* active() const { return thread ? thread.get() : channel.get(); }
    struct Geometry {
        int side, divider, right, rows;
        bool framed;
        int left() const { return divider ? divider : side; }
        int width() const { return right - left() - 2; }
    };
    Geometry geometry(bool withThread) const;
    int preferredSide = 0;
    QString notificationMode;
    bool titleCount = false;
    QHash<QString, QString> bindings;
    int previousBadge = -1;
    QElapsedTimer quiet;
    void updateActivity(int count);
    bool configure(const QString& op, const QString& arg);
    QVector<QPair<int, QString>> actionsAt;
    QString lastDownload, downloadAccount, downloadPost, previewText;
    int downloadIndex = 0;
    QPointer<QProcess> previewProcess;
    void previewFile();
    static bool launch(const QString& program, const QStringList& arguments);

    AccountManager& manager;
    Terminal& terminal;
    QString viewId, search, status;
    QStringList accounts, beforeSearch;
    SidebarTreeModel model;
    SidebarChannelSources sources;
    SidebarTreeNode* shared = nullptr;
    QVector<Row> rows;
    std::optional<LinkHints> hints;
    QVector<QStringList> hintTargets;
    bool prefixG = false, help = false;
    ShortcutHelp shortcuts;
    int selected = 0, sidebarOffset = 0;
    int sidebarStart(int count);
    bool queued = false, searching = false, reading = false;
    std::unique_ptr<TimelinePane> channel, thread;
};
} // namespace Mattermost
