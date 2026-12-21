// SPDX-License-Identifier: MIT
#pragma once
#include "TimelinePane.h"
#include "Composer.h"
#include "channel-tree/ChannelProjection.h"
#include <QPersistentModelIndex>
#include "navigation/LinkHints.h"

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
    void text(const QString& text, bool paste);
    bool back();
    bool flush() { return !editor || editor->flush(); }
    void warn(const QString& reason) { status = reason; emit changed(); }
    void retire(Account* account);

signals:
    void changed();

private:
    using Key = Terminal::Key;
    using Location = TimelinePane::Location;
    struct Row {
        QPersistentModelIndex index;
        QStringList path;
        int depth;
    };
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
    int sideWidth() const;
    QSize viewport() const;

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
    int selected = 0;
    bool queued = false, searching = false, reading = false;
    std::unique_ptr<TimelinePane> channel, thread;
};
} // namespace Mattermost
