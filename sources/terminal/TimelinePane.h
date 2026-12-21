// SPDX-License-Identifier: MIT
#pragma once
#include "Terminal.h"
#include "chat-area/TimelineModel.h"
#include "navigation/ViewNavigationSession.h"

namespace Mattermost {
class Account;
class BackendChannel;

class TimelinePane final : public QObject
{
    Q_OBJECT
public:
    using Location = ViewNavigationSession::Location;
    bool bind(Account& owner, BackendChannel& channel, const Location& target, QSize size);
    void paint(Terminal& tty, Terminal::Frame& frame, int x, int width, int height);
    void scroll(Terminal::Key key);
    void jumpToUnread();
    void setActive(bool active);
    void updateUnread(Account& owner, BackendChannel& channel);
    Location bookmark() const;
    QString selectedKey() const { return cursor; }
    QString selectedRoot() const;
    QVector<QPair<QString, int>> visibleRoots() const;
    bool selectRoot(const QString& key);
    const Location& location() const { return address; }

signals:
    void changed();
    void invalidated();

private:
    struct Layout {
        QString revision;
        QStringList lines;
        int width = 0;
    };
    struct Visible {
        QString key;
        int top, bottom;
    };
    TimelineModel model;
    Location address;
    QSize viewport;
    QString cursor;
    QVector<Visible> visible;
    QHash<QString, Layout> cache;
    bool initialUnread = false, restoreFailed = false;
};
} // namespace Mattermost
