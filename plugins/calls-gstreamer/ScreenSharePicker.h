// SPDX-License-Identifier: GPL-2.0-or-later
// Adapted from Psi src/avcall/screensharecapture.h.
#pragma once
#include <QObject>
#include <QPointer>
#include <QDialog>
#include "gstscreencapturecontext.h"

class ScreenSharePicker final : public QObject
{
    Q_OBJECT
public:
    explicit ScreenSharePicker(QObject* parent = nullptr);
    ~ScreenSharePicker() override;
    static bool available();
    bool selecting() const { return selecting_; }
    bool active() const { return active_; }
    void select(QWidget* parent);
    void stop();
signals:
    void selectingChanged();
    void ready(const QString& source);
    void stopped();
    void failed(const QString& reason);
private:
    void showSources();
    void finish();
    PsiMedia::GstScreenCaptureContext backend_;
    QPointer<QWidget> parent_;
    QPointer<QDialog> picker_;
    quint64 generation_ = 0;
    bool selecting_ = false;
    bool active_ = false;
};
