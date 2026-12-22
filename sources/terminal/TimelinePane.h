// SPDX-License-Identifier: MIT
#pragma once
#include "Terminal.h"
#include "chat-area/TimelineReadBinding.h"
#include <QDeadlineTimer>
#include <QSet>
#include "chat-area/TimelineModel.h"
#include "navigation/ViewNavigationSession.h"

namespace Mattermost {
class Account;
class AccountManager;
class BackendChannel;

class TimelinePane final : public QObject
{
    Q_OBJECT
public:
    using Location = ViewNavigationSession::Location;
    bool bind(AccountManager& manager, Account& owner, BackendChannel& channel, const Location& target, QSize size);
    void paint(Terminal& tty, Terminal::Frame& frame, int x, int width, int height);
    void scroll(Terminal::Key key);
    void jumpToUnread();
    void setActive(bool active);
    void requestRead();
    void cancelRead(bool pause = false);
    void stageRead(quint64 ticket);
    void frameWritten(quint64 ticket, bool current);
    Location bookmark() const;
    QString selectedKey() const { return cursor; }
    const BackendPost* post(const QString& key) const { return model.actionablePost(key, address.channelId); }
    QString typing() const;
    quint64 rewind(const QString& id, bool failed = false);
    void rewindFailed(const QString& id, quint64 request);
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
        int indent = 0, header = 0, body = 0, footer = 0;
        QString time, author;
        Terminal::Style color = Terminal::Style::Accent;
    };
    static Layout formatPost(Terminal& tty, const QVariantMap& post, int width, const QString& revision);
    struct Visible {
        QString key;
        int top, bottom;
    };
    QPointer<Account> account;
    QSet<QString> visibleAuthors;
    TimelineModel model;
    ScrollMomentum momentum;
    QTimer animation;
    QElapsedTimer elapsed;
    void stopMotion();
    void advanceMotion();
    TimelineReadBinding reads;
    quint64 readGeneration = 0;
    QDeadlineTimer deadline;
    QTimer retryLayout;
    quint64 staged = 0;
    QString knownTail;
    bool presented = true;
    Location address;
    QSize viewport;
    QString cursor;
    QVector<Visible> visible;
    QHash<QString, Layout> cache;
    bool initialUnread = false, restoreFailed = false;
};
} // namespace Mattermost
