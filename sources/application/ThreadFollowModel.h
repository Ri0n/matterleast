// SPDX-License-Identifier: MIT
#pragma once

#include <QObject>
#include <QPointer>
#include <QString>

namespace Mattermost {
class Backend;

// View-local command state, not a second Following queue or membership cache.
class ThreadFollowModel final : public QObject
{
    Q_OBJECT
public:
    void bind(Backend* session, const QString& team, const QString& root);
    void clear() { bind(nullptr, {}, {}); }
    bool following() const { return _following; }
    bool canToggle() const;
    void toggle();
signals:
    void changed();
    void failed();
private:
    QPointer<Backend> _session;
    QObject* _scope = nullptr;
    QString _team, _root;
    bool _known = false, _following = false, _busy = false;
};
}
