// SPDX-License-Identifier: MIT
#pragma once
#include <QFileSystemWatcher>
#include <QThreadPool>
#include <QTimer>

// The plugin drains the shared worker before destroying this object.
class TicketMonitor final : public QObject {
    Q_OBJECT
public:
    TicketMonitor(QThreadPool& pool, QObject* parent);
signals:
    void available(const QString& domain, const QString& login);
private slots:
    void schedule();
private:
    void check();
    void watch(const QString& path);
    QThreadPool& worker;
    QTimer debounce, fallback;
    QFileSystemWatcher watcher;
    QString file, domain, login;
    long start = 0, end = 0;
    bool initialized = false, running = false, again = false;
};
