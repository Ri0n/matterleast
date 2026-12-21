// SPDX-License-Identifier: MIT
#pragma once
#include <QObject>
#include <QSize>
#include <memory>
#include <QVector>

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
    void stop();
    enum class Key { Escape, Tab, Enter, Backspace, Up, Down, Left, Right, Help, Servers, Submit, Quit };
    enum class Style { Normal, Title, Selected, Accent, Warning };
    struct Span {
        int x, y, columns;
        QString text;
        Style style = Style::Normal;
        bool tail = false;
    };
    using Frame = QVector<Span>;
    void present(Frame frame, quint64 ticket = 0);

signals:
    void textEntered(const QString& text);
    void controlPressed(const QString& key);
    void pasteRejected();
    void pasted(const QString& text);
    void keyPressed(Key key);
    void pasteStarted();
    void focusChanged(bool focused);
    void frameWritten(quint64 ticket);
    void resized();
    void failed();

private:
    struct State;
    std::unique_ptr<State> state;
};
}
