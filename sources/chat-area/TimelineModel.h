// Copyright (c) 2026 Sergei Ilinykh
// SPDX-License-Identifier: MIT
#pragma once
#include "ProjectedUserStatusWatch.h"

#include <QAbstractListModel>
#include <QPointer>
#include <QVariantMap>
#include <QVector>
#include <QHash>
#include <QTimer>
#include <QElapsedTimer>
#include "chat-area/ManualUnreadVisibilityGate.h"
#include "chat-area/UnreadEdgeShortcut.h"
#include <map>
#include <functional>
#include "navigation/NavigationTabsModel.h"
#include "backend/PostResidencyLease.h"

#include "chat-area/AbstractPostSource.h"
#include "long-list/VirtualListModel.h"
#include "long-list/ScrollMomentum.h"

namespace Mattermost {
class ReadReceiptService;

class Storage;
class BackendChannel;

// A bounded presentation of the real sparse source. LongListCore owns all
// logical geometry; the QML viewport never creates delegates for missing slots.
class TimelineModel final : public VirtualListModel
{
    Q_OBJECT
    Q_PROPERTY(bool canLoadEarlier READ canLoadEarlier NOTIFY extentChanged)
    Q_PROPERTY(quint64 unreadCount READ unreadCount NOTIFY edgeChanged)
    Q_PROPERTY(bool restoringViewport READ restoringViewport NOTIFY edgeChanged)
public:
    enum class TimestampMode { Default, Clock24 };
    explicit TimelineModel(QObject* parent = nullptr, TimestampMode mode = TimestampMode::Default);
    ~TimelineModel() override;

    Q_INVOKABLE int updateMotion(double velocity, double deceleration);
    bool canLoadEarlier() const { return _source && _source->canRequestBeforeFirst(); }
    quint64 unreadCount() const;
    void setUnreadState(quint64 count, const QString& firstUnreadId, const QString& readThroughId = {},
                        const QHash<QString, quint64>& readRoots = {});
    void setThreadRootId(const QString& id) { _threadRootId = id; }
    void resetReadObservation(const QString& manualUnreadPostId = {}, bool preserveManualGate = false, bool confirmed = true);
    // Takes ownership of the view's source chain.
    void setSource(AbstractPostSource* source, PostRepository* repository = nullptr,
                   const QString& loginUserId = {}, const Storage* storage = nullptr);
    const BackendPost* actionablePost(const QString& key, const QString& channelId) const;
    void contentChanged();
    void bindReadReceipts(ReadReceiptService* service);
    static QVariantMap postPayload(const BackendPost& post, const QString& loginUserId = {},
                                   const Storage* storage = nullptr);
    std::optional<qint64> offsetToReveal(const QString& key) const;
    AbstractPostSource* source() const { return _source.data(); }
    std::optional<NavigationTabsModel::ViewportAnchor> viewportBookmark() const;
    std::optional<NavigationTabsModel::ViewportAnchor> pendingViewportBookmark() const { return _restoreAnchor; }
    bool restoringViewport() const { return _restoreAnchor.has_value(); }
    void beginViewportRestore(const NavigationTabsModel::ViewportAnchor& anchor);
    bool tryRestoreViewport();
    bool adoptChannelContext(NavigationTabsModel::ViewportAnchor anchor,
                             const QStringList& ids, bool oldest, bool newest,
                             const std::function<void()>& unavailable);
    void resolveBookmark(BackendChannel& channel, const NavigationTabsModel::ViewportAnchor& anchor,
                         int perSide, std::function<bool()> current, std::function<void()> unavailable);
    void cancelViewportRestore();
    struct ReadCheckpoint {
        quint64 timestamp = 0;
        QString nextPostId;
    };
    ReadCheckpoint readCheckpoint(bool requireNextPost = true) const;
    quint64 observedAuthoritativeTailAt() const;
    Q_INVOKABLE void jumpToEnd();
    Q_INVOKABLE void jumpToUnreadOrEnd();
    // A frame-based frontend must never observe a partially rendered viewport.
    bool visibleLayoutReady() const;
    Q_INVOKABLE void observeVisibleEdges(bool active);
    Q_INVOKABLE void loadEarlier();
    Q_INVOKABLE void retryDemand();
    // Content coordinates from the existing Quick viewport. Only resident,
    // measured and actionable server rows can be swept by a selection gesture.
    Q_INVOKABLE QStringList residentPostKeysBetween(qreal first, qreal last) const;

signals:
    void visibleRootObserved(const QString& id);
    void visiblePostObserved(const QString& postId, bool authoritativeTail);

private:
    int logicalCount() const override;
    int logicalIndex(const QString& key) const override;
    void refresh(Refresh scope) override;
    void syncDemand(const LongListCore::Range& desired);
    bool restoreSpecialAnchor() override;
    void demandCoordinatesChanged() override;
    void seekStarted() override;
    void viewportScrolledUp() override { _unreadEdgeShortcut.reset(); }
    bool hasCurrentDemand() const;
    void finishDemand(int first, int last);
    QVariantMap payloadAt(int index) const;
    int firstUnreadEdgeIndex() const;
    unsigned measuredVisibility(const QString& key, int index) const;
    bool lowerEdgeVisible(const QString& key, int index) const
    {
        return measuredVisibility(key, index) & LongListCore::Bottom;
    }
    bool captureUnreadEntryBoundary();

    bool relativeThreadTimestamps() const;
    void updateTimestamps(QVector<Row>& rows);
    const TimestampMode _timestampMode;
    QTimer _timestampRefresh;
    ProjectedUserStatusWatch _statusWatch;
    QPointer<AbstractPostSource> _source;
    QPointer<PostRepository> _repository;
    QString _loginUserId;
    const Storage* _storage = nullptr;
    QPointer<ReadReceiptService> _readReceipts;
    QMetaObject::Connection _receiptConnection;
    std::map<QString, PostResidencyLease> _leases;
    QString _threadRootId;
    QHash<QString, quint64> _readRoots;
    quint64 _serverUnreadCount = 0;
    QString _firstUnreadId;
    QString _entryReadThroughId;
    QString _unreadBoundaryPostId;
    bool _unreadBoundaryEntryPending = true;
    bool _unreadStateKnown = false;
    QString _observedReadId;
    quint64 _observedReadAt = 0;
    bool _observedTail = false;
    ManualUnreadVisibilityGate _manualUnreadGate;
    UnreadEdgeShortcut _unreadEdgeShortcut;
    ScrollMomentum _motion;
    ScrollMomentum::Plan scrollPlan() const;
    struct PendingRange {
        LongListCore::Range range;
        quint64 epoch;
        ScrollMomentum::Time started;
    };
    QVector<PendingRange> _pendingRanges;
    quint64 _demandEpoch = 0;
    static constexpr int MaxPendingRanges = 3;
    std::optional<NavigationTabsModel::ViewportAnchor> _restoreAnchor;
    // Keep semantic placement after the first authoritative measurement. It
    // no longer gates read observations, but later reflow must retain it.
    std::optional<NavigationTabsModel::ViewportAnchor> _lockedAnchor;
    QElapsedTimer _sourceOpenTimer;
};

} // namespace Mattermost
