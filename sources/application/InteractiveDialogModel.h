// SPDX-License-Identifier: MIT
#pragma once
#include <QObject>
#include <QPointer>
#include <QJsonObject>
#include <QVariantList>
#include <QVariantMap>

namespace Mattermost {
class Backend;

// A view-owned, session-fenced interactive dialog. Frontends supply field
// values and render the definition; protocol and submission state are shared.
class InteractiveDialogModel final : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool busy READ busy NOTIFY changed)
    Q_PROPERTY(bool supported READ supported NOTIFY changed)
public:
    explicit InteractiveDialogModel(QObject* parent = nullptr) : QObject(parent) {}
    bool active() const { return !_token.isEmpty(); }
    bool busy() const { return _busy; }
    bool supported() const;
    QString token() const { return _token; }
    QVariantMap presentation() const;
    bool open(Backend& session, const QJsonObject& definition, const QString& url,
              const QString& channel, const QString& team);
    void clear();
    Q_INVOKABLE void submit(const QString& token, const QVariantList& values);
    Q_INVOKABLE void cancel(const QString& token);
    static bool fieldSupported(const QJsonObject& field);
    static QString collectSubmission(const QJsonObject& definition, const QVariantList& values,
                                     QJsonObject& submission);
signals:
    void changed();
    void opened(const QString& token, const QVariantMap& presentation);
    void closed(const QString& token, bool accepted);
    void failed(const QString& token, const QString& error);
private:
    void finish(bool accepted);
    QPointer<Backend> _session;
    QJsonObject _definition;
    QString _token, _url, _channel, _team;
    bool _busy = false;
};
}
