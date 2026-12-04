#include "PublicChannelDirectory.h"

#include <algorithm>
#include <utility>

#include "backend/Backend.h"
#include "backend/Storage.h"
#include "backend/types/BackendTeam.h"

namespace Mattermost {

PublicChannelDirectory::PublicChannelDirectory(Backend& backend, BackendTeam& team,
                                               QObject* parent)
    : QObject(parent), backend_(backend), team_(&team)
{
    pageChannels_.resize(pagedItemCount_);
    searchTimer_.setSingleShot(true);
    searchTimer_.setInterval(200);
    connect(&searchTimer_, &QTimer::timeout, this, &PublicChannelDirectory::performSearch);
    connect(&backend, &Backend::sessionEnding, this, &PublicChannelDirectory::retire);
    connect(&backend, &QObject::destroyed, this, &PublicChannelDirectory::retire);
    connect(&team, &BackendTeam::onLeave, this, &PublicChannelDirectory::retire);
    connect(&team, &QObject::destroyed, this, &PublicChannelDirectory::retire);
}

void PublicChannelDirectory::retire()
{
    if (!active_) return;
    active_ = false;
    searchTimer_.stop();
    ++searchGeneration_;
    finishAllRequests();
    emit retired();
}

int PublicChannelDirectory::itemCount() const
{
    return searchMode_ ? static_cast<int>(searchChannels_.size()) : pagedItemCount_;
}

int PublicChannelDirectory::concreteCount() const
{
    return searchMode_ ? static_cast<int>(searchChannels_.size()) : concretePagedCount_;
}

BackendChannel* PublicChannelDirectory::channelAt(int index) const
{
    if (!active_ || index < 0 || index >= itemCount()) return nullptr;
    const auto& channels = searchMode_ ? searchChannels_ : pageChannels_;
    return channels.value(index, nullptr);
}

bool PublicChannelDirectory::isJoined(const BackendChannel& channel) const
{
    return active_ && &channel.storage == &backend_.getStorage()
        && backend_.getStorage().getChannelById(channel.id) != nullptr
        && !backend_.getStorage().channelMembershipUnconfirmed(channel.id);
}

void PublicChannelDirectory::openChannel(BackendChannel& channel,
                                        std::function<void(QString)> done)
{
    if (!done) return;
    if (!active_ || !team_ || channel.id.isEmpty()
        || &channel.storage != &backend_.getStorage()) {
        done({});
        return;
    }
    if (isJoined(channel)) {
        done(channel.id);
        return;
    }
    if (channel.type != BackendChannel::publicChannel || channel.team != team_.data()) {
        done({});
        return;
    }
    const QString channelId = channel.id;
    QPointer<PublicChannelDirectory> guard(this);
    const auto complete = [guard, done](const QString& id) {
        if (guard && guard->active_) done(id);
    };
    backend_.addUserToChannel(channel, backend_.getLoginUser().id,
        [guard, channelId, complete] {
            if (!guard || !guard->active_ || !guard->team_) return;
            guard->backend_.retrieveChannel(*guard->team_, channelId,
                [complete](BackendChannel& admitted) { complete(admitted.id); },
                true, [complete] { complete({}); });
        }, [complete] { complete({}); });
}

void PublicChannelDirectory::requestRange(int first, int last)
{
    if (first < 0 || last < first) return;
    if (!active_ || searchMode_ || first >= pagedItemCount_) {
        emit rangeFinished(first, last);
        return;
    }
    PendingRange pending{first, last, {}};
    const int firstPage = first / PublicChannelsPerPage;
    const int lastPage = std::min(last, pagedItemCount_ - 1) / PublicChannelsPerPage;
    for (int page = firstPage; page <= lastPage; ++page) {
        if (!loadedPages_.contains(page)) pending.pages.insert(page);
    }
    if (pending.pages.isEmpty()) {
        emit rangeFinished(first, last);
        return;
    }
    // Install the range before submitting requests, including synchronous completion.
    const auto pages = pending.pages;
    pendingRanges_.push_back(std::move(pending));
    for (int page = firstPage; page <= lastPage; ++page) {
        if (pages.contains(page)) loadPage(page);
    }
}

void PublicChannelDirectory::loadPage(int page)
{
    if (!active_ || !team_ || page < 0 || loadedPages_.contains(page)
        || inFlightPages_.contains(page)) return;
    inFlightPages_.insert(page);
    QPointer<PublicChannelDirectory> guard(this);
    backend_.retrieveTeamPublicChannelsPage(team_->id, page, PublicChannelsPerPage,
        [guard, page](QJsonArray values) {
            if (!guard || !guard->active_) return;
            auto& self = *guard;
            self.inFlightPages_.remove(page);
            const int pageStart = page * PublicChannelsPerPage;
            const int needed = pageStart + static_cast<int>(values.size());
            if (self.pageChannels_.size() < needed) self.pageChannels_.resize(needed);

            QVector<BackendChannel*> countTargets;
            countTargets.reserve(values.size());
            int offset = 0;
            for (const auto& value : values) {
                const auto object = value.toObject();
                if (BackendChannel::getChannelType(object) != BackendChannel::publicChannel
                    || object.value(QStringLiteral("team_id")).toString() != self.team_->id
                    || object.value(QStringLiteral("id")).toString().isEmpty()
                    || offset >= PublicChannelsPerPage) continue;
                self.pageStorage_.emplace_back(self.backend_.getStorage(), object);
                auto* channel = &self.pageStorage_.back();
                self.pageChannels_[pageStart + offset++] = channel;
                countTargets.push_back(channel);
            }

            self.loadedPages_.insert(page);
            self.pageFailed_ = false;
            self.concretePagedCount_ = std::max(self.concretePagedCount_, pageStart + offset);
            // A late earlier full page must not re-open a known end or shrink
            // a directory already extended by a later full page.
            const int nextCount = publicChannelLogicalCountAfterPage(page, offset);
            if (publicChannelPageProvesEnd(offset)) {
                self.pagedItemCount_ = self.pagedEndKnown_
                    ? std::min(self.pagedItemCount_, nextCount) : nextCount;
                self.pagedEndKnown_ = true;
            } else if (!self.pagedEndKnown_) {
                self.pagedItemCount_ = std::max(self.pagedItemCount_, nextCount);
            }
            self.concretePagedCount_ = std::min(self.concretePagedCount_, self.pagedItemCount_);

            if (!self.searchMode_) {
                emit self.itemCountChanged(self.pagedItemCount_);
                const int availableLast = std::min(pageStart + offset, self.pagedItemCount_) - 1;
                if (availableLast >= pageStart) emit self.rangeAvailable(pageStart, availableLast);
                emit self.stateChanged();
            }
            self.requestMemberCounts(countTargets);
            self.completePage(page);
        },
        [guard, page] {
            if (!guard || !guard->active_) return;
            guard->inFlightPages_.remove(page);
            guard->pageFailed_ = true;
            guard->completePage(page);
            if (!guard->searchMode_) emit guard->stateChanged();
        });
}

void PublicChannelDirectory::completePage(int page)
{
    // Deliver completions only after modifying the queue, so range callbacks
    // may safely request additional pages.
    QVector<PendingRange> finished;
    for (int i = 0; i < pendingRanges_.size();) {
        auto& pending = pendingRanges_[i];
        pending.pages.remove(page);
        if (!pending.pages.isEmpty()) {
            ++i;
            continue;
        }
        finished.push_back(std::move(pending));
        pendingRanges_.removeAt(i);
    }
    for (const auto& pending : finished) emit rangeFinished(pending.first, pending.last);
}

void PublicChannelDirectory::finishAllRequests()
{
    const auto pending = std::exchange(pendingRanges_, {});
    for (const auto& range : pending) emit rangeFinished(range.first, range.last);
}

void PublicChannelDirectory::publishLoadedPages()
{
    for (int page : std::as_const(loadedPages_)) {
        const int first = page * PublicChannelsPerPage;
        int last = std::min({first + PublicChannelsPerPage, pagedItemCount_,
                             static_cast<int>(pageChannels_.size())}) - 1;
        while (last >= first && !pageChannels_.value(last)) --last;
        if (last >= first) emit rangeAvailable(first, last);
    }
}

void PublicChannelDirectory::setSearchText(const QString& text)
{
    if (!active_) return;
    searchTerm_ = text.trimmed();
    ++searchGeneration_;
    searchTimer_.stop();
    searchFailed_ = false;
    if (searchTerm_.isEmpty()) {
        restorePagedMode();
        return;
    }
    finishAllRequests();
    searchMode_ = true;
    searching_ = true;
    emit resetting();
    searchChannels_.clear();
    searchStorage_.clear();
    emit itemCountChanged(0);
    emit stateChanged();
    searchTimer_.start();
}

void PublicChannelDirectory::performSearch()
{
    if (!active_ || !team_ || searchTerm_.isEmpty()) return;
    const auto generation = searchGeneration_;
    QPointer<PublicChannelDirectory> guard(this);
    backend_.searchTeamPublicChannels(team_->id, searchTerm_,
        [guard, generation](QJsonArray results) {
            if (guard && guard->active_) guard->enterSearchResults(results, generation);
        },
        [guard, generation] {
            if (!guard || !guard->active_ || guard->searchGeneration_ != generation) return;
            guard->searching_ = false;
            guard->searchFailed_ = true;
            emit guard->stateChanged();
        });
}

void PublicChannelDirectory::enterSearchResults(const QJsonArray& results, quint64 generation)
{
    if (generation != searchGeneration_ || searchTerm_.isEmpty()) return;
    emit resetting();
    searchChannels_.clear();
    searchStorage_.clear();
    for (const auto& value : results) {
        const auto object = value.toObject();
        if (BackendChannel::getChannelType(object) != BackendChannel::publicChannel
            || !team_ || object.value(QStringLiteral("team_id")).toString() != team_->id
            || object.value(QStringLiteral("id")).toString().isEmpty()) continue;
        searchStorage_.emplace_back(backend_.getStorage(), object);
        searchChannels_.push_back(&searchStorage_.back());
    }
    searching_ = false;
    emit itemCountChanged(itemCount());
    if (itemCount()) emit rangeAvailable(0, itemCount() - 1);
    emit stateChanged();
    requestMemberCounts(searchChannels_);
}

void PublicChannelDirectory::restorePagedMode()
{
    finishAllRequests();
    searchMode_ = false;
    searching_ = false;
    emit resetting();
    searchChannels_.clear();
    searchStorage_.clear();
    emit itemCountChanged(itemCount());
    publishLoadedPages();
    emit stateChanged();
}

void PublicChannelDirectory::requestMemberCounts(const QVector<BackendChannel*>& channels)
{
    if (!active_) return;
    QStringList ids;
    ids.reserve(channels.size());
    for (const auto* channel : channels) {
        if (channel && !channel->id.isEmpty()) ids.push_back(channel->id);
    }
    ids.removeDuplicates();
    if (ids.isEmpty()) return;

    QPointer<PublicChannelDirectory> guard(this);
    backend_.retrieveChannelsMemberCounts(ids, [guard](QJsonObject counts) {
        if (!guard || !guard->active_ || counts.isEmpty()) return;
        const auto update = [&counts](const QVector<BackendChannel*>& rows) {
            for (auto* channel : rows) {
                if (!channel) continue;
                const auto it = counts.constFind(channel->id);
                if (it != counts.constEnd()) channel->member_count = it->toInt(-1);
            }
        };
        update(guard->pageChannels_);
        update(guard->searchChannels_);
        emit guard->memberCountsChanged(counts.keys());
    });
}

} // namespace Mattermost
