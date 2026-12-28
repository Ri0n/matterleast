#pragma once

// Q_OS_WIN is defined by QtGlobal, not by the compiler. Include it *before*
// testing the platform macro so AUTMOC and the implementation see the class.
#include <QtGlobal>
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)

#include "UpdateTransfer.h"
#include <QObject>
#include <QDateTime>
#include <QPointer>
#include <QString>
#include <QTimer>
#ifdef Q_OS_MACOS
#include <QTemporaryDir>
#include <memory>
#endif

namespace Mattermost {
class DesktopUpdateController final : public QObject
{
    Q_OBJECT
public:
    enum class State { Unavailable, Idle, Checking, Downloading, Preparing, Ready, Failed };
    Q_ENUM(State)

    explicit DesktopUpdateController(QObject* parent = nullptr);

    State state() const { return _state; }
    QString availableVersion() const { return _identity; }
    QString lastError() const { return _error; }
    bool canApply() const { return _state == State::Ready; }
    bool manualCheckActive() const { return !_automatic; }
    bool isBusy() const
    {
        return _state == State::Checking || _state == State::Downloading
            || _state == State::Preparing;
    }
    QString checkChannel() const;
    QDateTime lastCheckTime() const;
    QString lastCheckResult() const;
    qint64 downloadedBytes() const { return _transfer.received(); }
    qint64 downloadTotalBytes() const { return _transfer.size(); }

public slots:
    void checkNow();
    void startUpdateAndRestart();

signals:
    void stateChanged(State state);
    void progressChanged(qint64 received, qint64 total);
    void updatePrepared(const QString& identity);
    void errorOccurred(const QString& description);
    void manualCheckStarted();
    void noUpdateAvailable(const QString& description);
    void checkHistoryChanged();

private:
    void check(bool automatic);
    void offerReceived();
    void startPreparing(const QString& verifiedPackagePath);
    void stagePackage();
#ifdef Q_OS_WIN
    void restorePrepared();
#endif
    void setState(State state, const QString& error = {});
    void recordCheckResult(const QString& result);
    QString currentIdentity() const;
    bool installedLayout() const;

#ifdef Q_OS_MACOS
    std::unique_ptr<QTemporaryDir> _stage;
#ifdef Q_PROCESSOR_ARM_64
    UpdateTransfer _transfer { UpdateTransfer::Target::MacArm64 };
#else
    UpdateTransfer _transfer { UpdateTransfer::Target::MacX64 };
#endif
#else
    UpdateTransfer _transfer { UpdateTransfer::Target::WindowsX64 };
#endif
    QTimer _periodic;
    QString _root;
    QString _checkChannel;
    QString _identity;
    QString _sha256;
    State _state = State::Unavailable;
    QString _error;
    bool _automatic = true;
};
} // namespace Mattermost
#endif
