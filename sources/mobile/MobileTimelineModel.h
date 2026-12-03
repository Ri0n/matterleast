// Copyright (c) 2026 Sergei Ilinykh
// SPDX-License-Identifier: MIT
#pragma once

#include <QAbstractListModel>
#include <QPointer>
#include <QVariantMap>
#include <QVector>
#include <QHash>
#include "chat-area/ManualUnreadVisibilityGate.h"
#include <map>
#include "navigation/NavigationTabsModel.h"
#include "backend/PostResidencyLease.h"

#include "chat-area/AbstractPostSource.h"
#include "long-list/LongListCore.h"

namespace Mattermost {

// A bounded presentation of the real sparse source. LongListCore owns all
// logical geometry; the QML viewport never creates delegates for missing slots.
class MobileTimelineModel final : public QAbstractListModel
{
    Q_OBJECT
    Q_PROPERTY(qreal extent READ extent NOTIFY extentChanged)
    Q_PROPERTY(qreal viewportOffset READ viewportOffset NOTIFY offsetRequested)
    Q_PROPERTY(bool canLoadEarlier READ canLoadEarlier NOTIFY extentChanged)
    Q_PROPERTY(bool atTail READ atTail NOTIFY edgeChanged)
    Q_PROPERTY(quint64 unreadCount READ unreadCount NOTIFY edgeChanged)
public:
    explicit MobileTimelineModel(QObject* parent = nullptr);
    ~MobileTimelineModel() override;
    enum Roles { KeyRole = Qt::UserRole + 1, TopRole, PayloadRole };
    int rowCount(const QModelIndex& parent = {}) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    qreal extent() const { return qreal(_geometry.totalHeight()); }
    qreal viewportOffset() const { return qreal(_offset); }
    bool canLoadEarlier() const { return _source && _source->canRequestBeforeFirst(); }
    bool atTail() const { return _tail; }
    quint64 unreadCount() const;
    void setUnreadState(quint64 count, const QString& firstUnreadId);
    void resetReadObservation(const QString& manualUnreadPostId = {}, bool preserveManualGate = false);
    // Takes ownership of the view's source chain.
    void setSource(AbstractPostSource* source, PostRepository* repository = nullptr,
                   const QString& loginUserId = {});
    void contentChanged();
    static QVariantMap postPayload(const BackendPost& post, const QString& loginUserId = {});
    AbstractPostSource* source() const { return _source.data(); }
    std::optional<NavigationTabsModel::ViewportAnchor> viewportBookmark() const;
    std::optional<NavigationTabsModel::ViewportAnchor> pendingViewportBookmark() const { return _restoreAnchor; }
    bool restoringViewport() const { return _restoreAnchor.has_value(); }
    void beginViewportRestore(const NavigationTabsModel::ViewportAnchor& anchor);
    bool tryRestoreViewport();
    void cancelViewportRestore();
    struct ReadCheckpoint {
        quint64 timestamp = 0;
        QString nextPostId;
    };
    ReadCheckpoint readCheckpoint(bool requireNextPost = true) const;
    quint64 observedAuthoritativeTailAt() const;
    Q_INVOKABLE void setViewport(qreal offset, qreal height, qreal width);
    Q_INVOKABLE void measure(const QString& key, qreal height, qreal width);
    Q_INVOKABLE void jumpToEnd();
    Q_INVOKABLE void jumpToUnreadOrEnd();
    Q_INVOKABLE void observeVisibleEdges(bool active);
    Q_INVOKABLE void loadEarlier();
    Q_INVOKABLE void retryDemand();

signals:
    void extentChanged();
    void edgeChanged();
    void offsetRequested(qreal offset);
    void residentMeasurementChanged();
    void visiblePostObserved(const QString& postId, bool authoritativeTail);

private:
    struct Row {
        QString key;
        qint64 top = 0;
        QVariantMap payload;
    };
    static constexpr int EstimatedHeight = 82;
    static constexpr int DelegateBudget = 96;
    void scheduleRefresh();
    void refresh();
    void reconcile(const QVector<Row>& next);
    void publishGeometry(const LongListCore::ViewAnchor& anchor);
    void resetGeometry();
    void remapGeometry();
    bool atEnd() const;
    LongListCore::Range desiredRange() const;
    QVariantMap payloadAt(int index) const;
    bool lowerEdgeVisible(const QString& key, int index) const;

    QPointer<AbstractPostSource> _source;
    QPointer<PostRepository> _repository;
    QString _loginUserId;
    std::map<QString, PostResidencyLease> _leases;
    LongListCore _geometry;
    QVector<Row> _rows;
    qint64 _offset = 0;
    int _height = 0;
    int _width = 0;
    bool _tail = true;
    quint64 _serverUnreadCount = 0;
    QString _firstUnreadId;
    QString _observedReadId;
    quint64 _observedReadAt = 0;
    bool _observedTail = false;
    ManualUnreadVisibilityGate _manualUnreadGate;
    QHash<QString, int> _residentMeasurements;
    bool _earlierPending = false;
    bool _refreshScheduled = false;
    bool _requestPending = false;
    bool _adjusting = false;
    std::optional<NavigationTabsModel::ViewportAnchor> _restoreAnchor;
};

} // namespace Mattermost
