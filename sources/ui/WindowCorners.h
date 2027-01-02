// SPDX-License-Identifier: MIT
#pragma once
#include <QObject>
class QWidget;
class QSplitter;
class QTabWidget;
class QTabBar;
class QPainterPath;
class QRectF;

namespace Mattermost {
class ChatArea;

class WindowCorners : public QObject {
public:
    struct Radii { int topLeft = 0, topRight = 0, bottomRight = 0, bottomLeft = 0; };
    static QPainterPath outline(const QRectF& box, Radii radii, int inset);
    static WindowCorners* create(QSplitter*, QTabWidget*, QWidget* viewport, QWidget* destinations);
    virtual void setToolbar(QWidget* page, QWidget* toolbar) = 0;
    virtual void setPanes(QTabBar* navigation, ChatArea* central, ChatArea* docked) = 0;
    virtual void watchFocusFrame(QWidget*) = 0;
    virtual Radii focusRadii(QWidget* frame, QWidget* zone) const = 0;
protected:
    using QObject::QObject;
};
}
