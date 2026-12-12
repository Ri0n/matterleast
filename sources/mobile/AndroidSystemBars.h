// SPDX-License-Identifier: MIT
#pragma once

#include <QObject>
#include <QColor>
#include <QPointer>
#include <QWindow>

namespace Mattermost {

// Android window chrome and IME geometry; no media or account ownership.
class AndroidSystemBars final : public QObject
{
    Q_OBJECT
    Q_PROPERTY(qreal keyboardTop READ keyboardTop NOTIFY keyboardTopChanged)
public:
    AndroidSystemBars();
    ~AndroidSystemBars() override;
    void observeWindow(QWindow* window);
    qreal keyboardTop() const { return _keyboardTop; }
    void updateKeyboardTop(int pixels);
    Q_INVOKABLE void setImmersive(bool enabled);
    Q_INVOKABLE void backgroundTask();
    Q_INVOKABLE void setCallScreenAwake(bool enabled);
    Q_INVOKABLE void setAppearance(const QColor& background, const QColor& header, bool dark);

signals:
    void keyboardTopChanged();

private:
    QPointer<QWindow> _window;
    qreal _keyboardTop = -1;
};

} // namespace Mattermost
