// SPDX-License-Identifier: MIT
#pragma once
#include <QObject>
#include <QPointer>
#include "backend/PostResidencyLease.h"

namespace Mattermost {
class Account;
class BackendChannel;
class BackendPost;

// One view's quoted-post observation. The repository owns authoritative
// bodies; this model owns only a scoped lease and async resolution.
class ComposerQuoteModel final : public QObject
{
    Q_OBJECT
public:
    explicit ComposerQuoteModel(QObject* parent = nullptr) : QObject(parent) {}
    void setTarget(Account& owner, BackendChannel& channel, const QString& id);
    void clear();
    const BackendPost* post() const;
signals:
    // Async resolution or account invalidation. setTarget() can be read
    // synchronously by the caller without waiting for this signal.
    void changed();
private:
    bool adoptResident();
    void resolve();
    void retry();
    QPointer<Account> _owner;
    QPointer<BackendChannel> _channel;
    QString _postId;
    PostResidencyLease _lease;
    quint64 _generation = 0;
    bool _attempted = false;
    bool _pending = false;
};
}
