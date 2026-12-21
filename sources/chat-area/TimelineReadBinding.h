// SPDX-License-Identifier: MIT
#pragma once
#include <QPointer>
#include <QTimer>
#include <functional>
#include <memory>

namespace Mattermost {
class Account;
class BackendChannel;
class TimelineModel;
class AbstractPostSource;

// One active conversation. Frontends decide when the model may observe a frame.
class TimelineReadBinding final : public QObject
{
public:
    TimelineReadBinding();
    void bind(Account& owner, BackendChannel& room, TimelineModel& timeline, const QString& rootId,
              std::function<bool()> active, TimelineModel* retainedParent = nullptr);
    void clear();
    void refresh();
    void reset();
    void pause() { timer.stop(); }
    void resume();
    quint64 generation() const { return epoch; }
    bool enabled() const;

private:
    void checkpoint();
    QTimer timer;
    std::unique_ptr<QObject> connections;
    QPointer<Account> account;
    QPointer<BackendChannel> channel;
    QPointer<TimelineModel> model, parentModel;
    QPointer<AbstractPostSource> source;
    QString root;
    std::function<bool()> active;
    quint64 epoch = 0, sentAt = 0;
    bool inFlight = false;
};
} // namespace Mattermost
