// Copyright (c) 2026 Sergei Ilinykh
// SPDX-License-Identifier: MIT
#pragma once

#include <QAbstractListModel>
#include <QHash>
#include <QVariantMap>
#include "LongListCore.h"

namespace Mattermost {

// Sparse variable-height list presentation. The derived adapter owns source
// identity, asynchronous demand and payload policy; this class owns geometry,
// viewport and bounded delegate identities. No QtQuick/Widgets dependency.
class VirtualListModel : public QAbstractListModel
{
    Q_OBJECT
    Q_PROPERTY(qreal extent READ extent NOTIFY extentChanged)
    Q_PROPERTY(qreal viewportOffset READ viewportOffset NOTIFY viewportOffsetChanged)
    Q_PROPERTY(bool atTail READ atTail NOTIFY edgeChanged)
    Q_PROPERTY(bool thumbDragging READ thumbDragging NOTIFY edgeChanged)
    Q_PROPERTY(int estimatedItemHeight READ estimatedItemHeight WRITE setEstimatedItemHeight NOTIFY estimatedItemHeightChanged)
public:
    explicit VirtualListModel(QObject* parent = nullptr);
    enum Roles { KeyRole = Qt::UserRole + 1, TopRole, PayloadRole, RevisionRole };
    int rowCount(const QModelIndex& parent = {}) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;
    qreal extent() const { return qreal(_geometry.totalHeight()); }
    qreal viewportOffset() const { return qreal(_offset); }
    bool atTail() const { return _tail; }
    bool thumbDragging() const { return _thumbDragging; }
    int estimatedItemHeight() const { return _estimatedItemHeight; }
    void setEstimatedItemHeight(int height);
    Q_INVOKABLE void beginThumbDrag();
    Q_INVOKABLE void endThumbDrag(qreal offset);
    Q_INVOKABLE void cancelSeek();
    Q_INVOKABLE int rowHeight(const QString& key) const;
    Q_INVOKABLE void setViewport(qreal offset, qreal height, qreal width);
    // Trusted synchronous entry for native adapters/tests. Quick delegates
    // use the revision-fenced batched entry below.
    void measure(const QString& key, qreal height, qreal width);
    Q_INVOKABLE void queueMeasurement(const QString& key, const QString& revision,
                                       qreal height, qreal width);

signals:
    void extentChanged();
    void edgeChanged();
    void viewportOffsetChanged();
    // During native motion the viewport may already be beyond the last
    // sampled offset. Only the model's relative correction applies then.
    void offsetRequested(qreal offset, bool preserveMotion, qreal geometryDelta);
    void residentMeasurementChanged();
    void estimatedItemHeightChanged();

protected:
    struct Row {
        QString key;
        qint64 top = 0;
        QVariantMap payload;
        QString revision = {};
    };
    static constexpr int DelegateBudget = 96;
    static constexpr int SeekSeedCount = 20;
    virtual int logicalCount() const = 0;
    virtual int logicalIndex(const QString& key) const = 0;
    enum class Refresh { None, Viewport, Full };
    virtual void refresh(Refresh scope) = 0;
    virtual bool restoreSpecialAnchor() { return false; }
    void scheduleRefresh(Refresh scope = Refresh::Full);
    void reconcile(const QVector<Row>& next);
    void publishGeometry(const LongListCore::ViewAnchor& anchor, bool preserveMotion = false,
                         Refresh scope = Refresh::Full);
    void resetGeometry(bool preserveSeek = false);
    bool restoreSeekAnchor();
    bool resolveSeekTarget(int index, quint64 generation);
    bool seekTargetMeasured() const;
    bool layoutPending() const { return _pendingRefresh != Refresh::None || _measurementScheduled; }
    bool measurementsPending() const { return _measurementScheduled; }
    virtual void demandCoordinatesChanged() {}
    virtual void seekStarted() {}
    virtual void viewportScrolledUp() {}
    void remapGeometry();
    void insertGeometry(int first, int count);
    void removeGeometry(int first, int count);
    void promoteRow(const QString& oldKey, const QString& newKey, const QVariantMap& payload);
    LongListCore::Range desiredRange() const;
    // Keep already resident rows until the shared eviction policy needs space.
    // Desired missing slots reserve budget too; only the source decides availability.
    QVector<int> materializationIndices(const LongListCore::Range& desired) const;

    LongListCore _geometry;
    QVector<Row> _rows;
    qint64 _offset = 0;
    int _height = 0;
    int _width = 0;
    bool _readingUpwards = false;
    bool _tail = true;
    bool _thumbDragging = false;
    QHash<QString, int> _residentMeasurements;

private:
    struct Measurement {
        QString revision;
        int height = 0;
        int width = 0;
    };
    QString nextRevision();
    void applyMeasurements(const QHash<QString, Measurement>& measurements);
    QHash<QString, Measurement> _pendingMeasurements;
    int _estimatedItemHeight = 82;
    quint64 _nextRevision = 0;
    bool _measurementScheduled = false;
    Refresh _pendingRefresh = Refresh::None;
    bool _adjusting = false;
};

} // namespace Mattermost
