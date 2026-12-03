// Copyright (c) 2026 Sergei Ilinykh
// SPDX-License-Identifier: MIT
#pragma once

#include <QAbstractListModel>
#include <QPointer>
#include <QVariantMap>
#include <QVector>
#include <map>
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
    Q_PROPERTY(bool canLoadEarlier READ canLoadEarlier NOTIFY extentChanged)
public:
    explicit MobileTimelineModel(QObject* parent = nullptr);
    ~MobileTimelineModel() override;
    enum Roles { KeyRole = Qt::UserRole + 1, TopRole, PayloadRole };
    int rowCount(const QModelIndex& parent = {}) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    qreal extent() const { return qreal(_geometry.totalHeight()); }
    bool canLoadEarlier() const { return _source && _source->canRequestBeforeFirst(); }
    // Takes ownership of the view's source chain.
    void setSource(AbstractPostSource* source, PostRepository* repository = nullptr);
    void contentChanged();
    Q_INVOKABLE void setViewport(qreal offset, qreal height, qreal width);
    Q_INVOKABLE void measure(const QString& key, qreal height, qreal width);
    Q_INVOKABLE void jumpToEnd();
    Q_INVOKABLE void loadEarlier();
    Q_INVOKABLE void retryDemand();

signals:
    void extentChanged();
    void offsetRequested(qreal offset);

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

    QPointer<AbstractPostSource> _source;
    QPointer<PostRepository> _repository;
    std::map<QString, PostResidencyLease> _leases;
    LongListCore _geometry;
    QVector<Row> _rows;
    qint64 _offset = 0;
    int _height = 0;
    int _width = 0;
    bool _tail = true;
    bool _refreshScheduled = false;
    bool _requestPending = false;
    bool _adjusting = false;
};

} // namespace Mattermost
