// SPDX-License-Identifier: MIT
#pragma once
#include <QObject>
#include <QSize>
#include <memory>

namespace Mattermost {
class Terminal final : public QObject
{
    Q_OBJECT
public:
    Terminal();
    ~Terminal() override;
    static bool available();
    bool start();
    void resize();
    QSize size() const;
    // Only frontend-owned, single-line labels at this boundary.
    void drawLabel(const QString& label);

signals:
    void textEntered(const QString& text);
    void controlPressed(const QString& key);
    void pasteRejected();
    void pasted(const QString& text);
    void escapePressed();
    void resized();
    void failed();

private:
    struct State;
    std::unique_ptr<State> state;
};
}
