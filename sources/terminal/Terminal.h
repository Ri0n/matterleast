// SPDX-License-Identifier: MIT
#pragma once
#include <QObject>
#include <QSize>
#include <memory>
#include <QVector>
#include <QStringList>

namespace Mattermost {
class Terminal final : public QObject
{
    Q_OBJECT
public:
    Terminal();
    ~Terminal() override;
    static bool available();
    bool start();
    bool foreground() const;
    void resize();
    void redraw();
    void setMouseCapture(bool enabled);
    void setTheme(const QString& theme);
    bool bubbleTheme() const;
    void activity(int count, bool title, bool bell);
    QSize size() const;
    void stop();
    enum class Key { Escape, Tab, Enter, Backspace, Up, Down, Left, Right, Help, Servers, Channels, Switcher, Search, Hints, NextUnread, Home, Earlier, Later, WheelUp, WheelDown, End, Back, Forward, Submit, Quit };
    enum class Style { Normal, Title, Selected, Accent, Warning, Muted, Divider, Active, Section, Brand, Keycap, AuthorOne, AuthorTwo, AuthorThree, AuthorFour };
    struct Span {
        int x, y, columns;
        QString text;
        Style style = Style::Normal;
        bool tail = false;
        bool highlighted = false;
    };
    using Frame = QVector<Span>;
    QStringList wrap(const QString& text, int columns, bool words = false) const;
    int cells(const QString& text) const;
    void present(Frame frame, quint64 ticket = 0);

signals:
    void textEntered(const QString& text);
    void controlPressed(const QString& key);
    void pasteRejected();
    void pasted(const QString& text);
    void keyPressed(Key key);
    void clicked(int x, int y);
    void wheel(Key direction, int x, int y);
    void pasteStarted();
    void focusChanged(bool focused);
    void frameWritten(quint64 ticket);
    void resized();
    void repaintRequested();
    void failed();

private:
    struct State;
    QString themeName = QStringLiteral("auto");
    std::unique_ptr<State> state;
};
}
