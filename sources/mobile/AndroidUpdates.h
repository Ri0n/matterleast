// SPDX-License-Identifier: MIT
#pragma once

#include "update/UpdateTransfer.h"
#include <QSettings>
#include <QTimer>

namespace Mattermost {
class AndroidUpdates final : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QString status READ status NOTIFY changed)
    Q_PROPERTY(bool busy READ busy NOTIFY changed)
    Q_PROPERTY(bool available READ available NOTIFY changed)
    Q_PROPERTY(bool ready READ ready NOTIFY changed)
    Q_PROPERTY(bool automatic READ automatic WRITE setAutomatic NOTIFY changed)
    Q_PROPERTY(bool wifi READ wifi WRITE setWifi NOTIFY changed)
    Q_PROPERTY(bool nightly READ nightly WRITE setNightly NOTIFY changed)
public:
    explicit AndroidUpdates(QObject* parent);
    QString status() const { return _status; }
    bool busy() const { return _busy; }
    bool available() const { return _available; }
    bool ready() const { return _ready; }
    bool automatic() const;
    bool wifi() const;
    bool nightly() const;
    void setAutomatic(bool enabled);
    void setWifi(bool enabled);
    void setNightly(bool enabled);
    Q_INVOKABLE void checkNow();
    Q_INVOKABLE void download();
    Q_INVOKABLE void install();
    Q_INVOKABLE void skip();

signals:
    void changed();
    void notifyUser();

private:
    void check(bool automatic);
    void onOffer();
    void finish(const QString& message);
    void pollInstall();

    QSettings _settings;
    UpdateTransfer _transfer { UpdateTransfer::Target::AndroidArm64 };
    QTimer _poll;
    QString _status;
    QString _path;
    bool _busy = false;
    bool _available = false;
    bool _ready = false;
    bool _background = false;
};
} // namespace Mattermost
