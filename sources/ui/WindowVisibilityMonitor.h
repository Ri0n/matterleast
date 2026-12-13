// SPDX-License-Identifier: MIT
#pragma once

#include <QObject>
#include <QPointer>
#include <QWindow>

#include "plugins/api/WindowVisibilityAccessingHost.h"

class QWidget;

namespace Mattermost {

// Shared by desktop consumers, independent of plugin activation. Qt
// exposure is a platform hint, not an assertion about global Z order.
class WindowVisibilityMonitor final : public QObject
{
    Q_OBJECT
public:
    using Visibility = MatterLeast::PluginApi::WindowVisibility;
    using Observer = MatterLeast::PluginApi::WindowVisibilityAccessingHost::Observer;

    static WindowVisibilityMonitor& forWindow(QWidget& widget);
    Visibility visibility() const { return visibility_; }
    QMetaObject::Connection observe(QObject* context, Observer observer);
    QMetaObject::Connection observeFrames(QObject* context, std::function<void()> observer);
    bool requestFrame();

signals:
    void visibilityChanged(Visibility visibility);
    void frameReady();

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    explicit WindowVisibilityMonitor(QWidget& window);
    void scheduleRefresh();
    void refresh();

    QWidget& window_;
    QPointer<QWindow> handle_;
    Visibility visibility_ = Visibility::Unknown;
    bool refreshPending_ = false;
    bool framePending_ = false;
};

} // namespace Mattermost
