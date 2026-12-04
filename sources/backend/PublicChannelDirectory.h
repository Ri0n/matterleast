#pragma once

#include <functional>
#include <list>

#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QStringList>
#include <QTimer>
#include <QVector>

#include "backend/PublicChannelPaging.h"
#include "backend/types/BackendChannel.h"

namespace Mattermost {

class Backend;
class BackendTeam;

// A session/team-scoped sparse channel directory. The frontend provides
// range demand and search text; there are no widget or geometry dependencies.
class PublicChannelDirectory final : public QObject
{
    Q_OBJECT
public:
    explicit PublicChannelDirectory(Backend& backend, BackendTeam& team,
                                    QObject* parent = nullptr);

    bool active() const { return active_; }
    bool searchMode() const { return searchMode_; }
    bool searching() const { return searching_; }
    bool failed() const { return searchMode_ ? searchFailed_ : pageFailed_; }
    bool hasMore() const { return !searchMode_ && !pagedEndKnown_; }
    int itemCount() const;
    int concreteCount() const;
    BackendChannel* channelAt(int index) const;
    bool isJoined(const BackendChannel& channel) const;
    void requestRange(int first, int last);
    void setSearchText(const QString& text);
    // Join only when needed and return a canonical, admitted channel ID.
    // An empty ID reports failure while this directory remains active.
    void openChannel(BackendChannel& channel, std::function<void(QString)> done);

signals:
    void resetting();
    void itemCountChanged(int count);
    void rangeAvailable(int first, int last);
    void rangeFinished(int first, int last);
    void memberCountsChanged(const QStringList& ids);
    void stateChanged();
    void retired();

private:
    struct PendingRange {
        int first;
        int last;
        QSet<int> pages;
    };

    void retire();
    void loadPage(int page);
    void completePage(int page);
    void finishAllRequests();
    void publishLoadedPages();
    void performSearch();
    void enterSearchResults(const QJsonArray& results, quint64 generation);
    void restorePagedMode();
    void requestMemberCounts(const QVector<BackendChannel*>& channels);

    Backend& backend_;
    QPointer<BackendTeam> team_;
    bool active_ = true;
    QTimer searchTimer_;
    std::list<BackendChannel> pageStorage_;
    QVector<BackendChannel*> pageChannels_;
    QSet<int> loadedPages_;
    QSet<int> inFlightPages_;
    QVector<PendingRange> pendingRanges_;
    int pagedItemCount_ = PublicChannelsPerPage;
    int concretePagedCount_ = 0;
    bool pagedEndKnown_ = false;
    bool pageFailed_ = false;

    std::list<BackendChannel> searchStorage_;
    QVector<BackendChannel*> searchChannels_;
    QString searchTerm_;
    quint64 searchGeneration_ = 0;
    bool searchMode_ = false;
    bool searching_ = false;
    bool searchFailed_ = false;
};

} // namespace Mattermost
