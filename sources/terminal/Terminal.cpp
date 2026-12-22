// SPDX-License-Identifier: MIT
#include "Terminal.h"

#include <QByteArray>
#include <QSocketNotifier>
#include <QTimer>
#include <QTextBoundaryFinder>
#include <termpaint.h>
#include <utility>
#include <cerrno>
#include <cstdio>
#include <fcntl.h>
#include <langinfo.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <termios.h>
#include <unistd.h>

namespace Mattermost {
namespace {
QSize dimensions(int fd)
{
    winsize size{};
    if (::ioctl(fd, TIOCGWINSZ, &size) || !size.ws_col || !size.ws_row
        || size.ws_col > 2048 || size.ws_row > 1024)
        return {};
    return {size.ws_col, size.ws_row};
}
}

struct Terminal::State : termpaint_integration {
    explicit State(Terminal& owner) : screen(owner) {}
    Terminal& screen;
    int fd = -1;
    termios saved{};
    bool raw = false;
    bool broken = false;
    bool color = true, extended = false, ocean = false;
    bool bubble = false;
    int lastTitle = -1;
    void theme(const QString& name)
    {
        color = name != "mono" && !qEnvironmentVariableIsSet("NO_COLOR");
        ocean = name == "ocean";
        bubble = name == "bubble";
        extended = ocean || (name != "ansi" &&
            (qgetenv("TERM").contains("256color") || !qgetenv("COLORTERM").isEmpty()));
    }
    QSize extent;
    termpaint_terminal* terminal = nullptr;
    QTimer callback;
    std::unique_ptr<QSocketNotifier> reader, writer;
    QByteArray output, paste;
    qsizetype written = 0;
    bool acceptingPaste = false;
    bool mouseCapture = false;
    Frame pending;
    quint64 nextTicket = 0, writingTicket = 0;
    bool writing = false;
    bool dirty = false, fullPaint = true;

    // Only the dedicated terminal descriptor may move the cursor. Leave
    // diagnostics redirected by the caller (e.g. stderr to a file) intact.
    int savedOut = -1, savedErr = -1;
    bool isolate(int stream, int& backup)
    {
        struct stat tty{}, dest{};
        if (!::isatty(stream) || ::fstat(stream, &dest) || ::fstat(fd, &tty)
            || tty.st_rdev != dest.st_rdev) return true;
        backup = ::fcntl(stream, F_DUPFD_CLOEXEC, 3);
        if (backup < 0) return false;
        const int sink = ::open("/dev/null", O_WRONLY | O_CLOEXEC);
        if (sink < 0) return false;
        const int result = ::dup2(sink, stream);
        ::close(sink);
        return result >= 0;
    }

    static void restore(FILE* stream, int backup)
    {
        if (backup < 0) return;
        std::fflush(stream);
        while (::dup2(backup, ::fileno(stream)) < 0 && errno == EINTR) {}
        ::close(backup);
    }

    ~State()
    {
        callback.stop();
        reader.reset();
        writer.reset();
        if (terminal) {
            termpaint_terminal_free_with_restore(terminal);
            // A stalled peer must not prevent restoration of the line discipline.
            for (int i = 0; i < 4 && !output.isEmpty(); ++i) {
                pollfd pfd{fd, POLLOUT, 0};
                if (::poll(&pfd, 1, 25) <= 0 || !drain()) break;
            }
        }
        if (raw) {
            while (::tcsetattr(fd, TCSANOW, &saved) == -1 && errno == EINTR) {}
        }
        if (fd >= 0) ::close(fd);
        restore(stdout, savedOut);
        restore(stderr, savedErr);
    }

    void fail()
    {
        if (broken) return;
        broken = true;
        reader->setEnabled(false);
        writer->setEnabled(false);
        callback.stop();
        QTimer::singleShot(0, &screen, &Terminal::failed);
    }

    bool drain()
    {
        while (written < output.size()) {
            const auto n = ::write(fd, output.constData() + written, output.size() - written);
            if (n > 0) written += n;
            else if (n < 0 && errno == EINTR) continue;
            else return n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK);
        }
        written = 0;
        output.clear();
        return true;
    }

    static QStringList layout(termpaint_surface* surface, QString text, int room,
                              bool tail, bool wrap, int& used, bool words = false)
    {
        auto* measure = termpaint_text_measurement_new(surface);
        QStringList lines;
        for (auto& c : text) {
            const auto u = c.unicode();
            if (c.category() == QChar::Other_Control || u == 0x061c || u == 0x200e || u == 0x200f
                || (u >= 0x2028 && u <= 0x202e) || (u >= 0x2066 && u <= 0x206f))
                c = QChar::ReplacementCharacter;
        }
        QTextBoundaryFinder boundaries(QTextBoundaryFinder::Grapheme, text);
        if (tail) boundaries.toEnd();
        used = 0;
        QString visible;
        int breakAt = 0, breakCells = 0;
        while (true) {
            const auto from = boundaries.position();
            const auto to = tail ? boundaries.toPreviousBoundary() : boundaries.toNextBoundary();
            if (to < 0) break;
            auto cluster = text.mid(qMin(from, to), qAbs(to - from));
            termpaint_text_measurement_reset(measure);
            termpaint_text_measurement_feed_utf16(measure, cluster.utf16(), int(cluster.size()), true);
            int width = termpaint_text_measurement_last_width(measure);
            if (width < 1 || width > qMin(2, room) || cluster.size() > 32) {
                cluster = QStringLiteral("?");
                width = 1;
            }
            if (width + used > room) {
                if (!wrap) break;
                if (words && breakAt && !cluster.front().isSpace()) {
                    lines.append(visible.left(breakAt));
                    visible.remove(0, breakAt);
                    used -= breakCells;
                }
                if (!breakAt || used + width > room || cluster.front().isSpace()) {
                    lines.append(visible);
                    visible.clear();
                    used = 0;
                }
                breakAt = 0;
            }
            used += width;
            if (tail) visible.prepend(cluster);
            else visible.append(cluster);
            if (words && cluster.front().isSpace()) {
                breakAt = visible.size();
                breakCells = used;
            }
        }
        termpaint_text_measurement_free(measure);
        lines.append(visible);
        return lines;
    }

    void paint(const Span& span)
    {
        if (span.x < 0 || span.y < 0 || span.y >= extent.height()) return;
        const int room = qMin(span.columns, extent.width() - span.x);
        if (room <= 0) return;
        auto* surface = termpaint_terminal_get_surface(terminal);
        int used = 0;
        auto visible = layout(surface, span.text, room, span.tail, false, used).first();
        unsigned fg = TERMPAINT_DEFAULT_COLOR, bg = TERMPAINT_DEFAULT_COLOR;
        const auto ink = [this](unsigned index, unsigned basic) {
            return extended ? TERMPAINT_INDEXED_COLOR + index : basic;
        };
        if (color) switch (span.style) {
        case Style::Brand:
        case Style::Keycap:
            bg = ink(ocean ? 80 : 73, TERMPAINT_COLOR_CYAN); fg = ink(16, TERMPAINT_COLOR_BLACK); break;
        case Style::Title:
            bg = ink(ocean ? 17 : 237, TERMPAINT_COLOR_BLACK); fg = ink(253, TERMPAINT_COLOR_WHITE); break;
        case Style::Selected:
            bg = ink(ocean ? 30 : 24, TERMPAINT_COLOR_BLUE); fg = ink(231, TERMPAINT_COLOR_WHITE); break;
        case Style::Active:
            bg = ink(ocean ? 18 : 23, TERMPAINT_COLOR_BLACK); fg = ink(159, TERMPAINT_COLOR_CYAN); break;
        case Style::Muted: fg = ink(245, TERMPAINT_DEFAULT_COLOR); break;
        case Style::Divider: fg = ink(ocean ? 30 : 240, TERMPAINT_DEFAULT_COLOR); break;
        case Style::Section: fg = ink(110, TERMPAINT_COLOR_BLUE); break;
        case Style::Accent: fg = ink(ocean ? 80 : 73, TERMPAINT_COLOR_CYAN); break;
        case Style::Warning: fg = ink(179, TERMPAINT_COLOR_YELLOW); break;
        case Style::AuthorOne: fg = ink(111, TERMPAINT_COLOR_BLUE); break;
        case Style::AuthorTwo: fg = ink(174, TERMPAINT_COLOR_MAGENTA); break;
        case Style::AuthorThree: fg = ink(107, TERMPAINT_COLOR_GREEN); break;
        case Style::AuthorFour: fg = ink(173, TERMPAINT_COLOR_YELLOW); break;
        case Style::Normal: break;
        }
        if (bg != TERMPAINT_DEFAULT_COLOR) visible += QString(room - used, ' ');
        if (color && span.highlighted) {
            bg = ink(ocean ? 17 : 236, TERMPAINT_COLOR_BLACK);
            if (fg == TERMPAINT_DEFAULT_COLOR) fg = ink(253, TERMPAINT_COLOR_WHITE);
        }
        termpaint_surface_write_with_colors(surface, span.x, span.y, visible.toUtf8().constData(), fg, bg);
    }

    void pump()
    {
        if (broken) return;
        if (output.isEmpty() && dirty) {
            dirty = false;
            writingTicket = nextTicket;
            writing = true;
            auto* surface = termpaint_terminal_get_surface(terminal);
            termpaint_surface_clear(surface, TERMPAINT_DEFAULT_COLOR, TERMPAINT_DEFAULT_COLOR);
            for (const auto& span : std::as_const(pending)) paint(span);
            termpaint_terminal_flush(terminal, std::exchange(fullPaint, false));
        }
        if (!drain()) return fail();
        writer->setEnabled(!output.isEmpty() || dirty);
        if (output.isEmpty() && writing) {
            writing = false;
            emit screen.frameWritten(writingTicket);
        }
    }

    void event(const termpaint_event& e)
    {
        // Copy borrowed bytes before returning to the decoder. Deliver outside its stack.
        // CSI u and modifyOtherKeys can supply a printable character AND
        // Shift. Keep the decoded glyph, including layout-specific punctuation.
        constexpr int textModifiers = TERMPAINT_MOD_SHIFT | TERMPAINT_MOD_ALTGR;
        if (e.type == TERMPAINT_EV_CHAR && !(e.c.modifier & ~textModifiers)) {
            const auto value = QString::fromUtf8(e.c.string, e.c.length);
            QTimer::singleShot(0, &callback, [this, value] { emit screen.textEntered(value); });
        } else if (e.type == TERMPAINT_EV_CHAR && e.c.modifier == TERMPAINT_MOD_CTRL) {
            const auto key = QString::fromUtf8(e.c.string, e.c.length);
            QTimer::singleShot(0, &callback, [this, key] { emit screen.controlPressed(key); });
        } else if (e.type == TERMPAINT_EV_CHAR && e.c.modifier == TERMPAINT_MOD_ALT) {
            const auto key = QString::fromUtf8(e.c.string, e.c.length);
            if (key == "n" || key == "a" || key == "f")
                QTimer::singleShot(0, &callback, [this, key] {
                    emit screen.keyPressed(key == "f" ? Key::Hints : Key::NextUnread);
                });
        } else if (e.type == TERMPAINT_EV_MOUSE && e.mouse.action == TERMPAINT_MOUSE_PRESS
                   && !e.mouse.modifier && (e.mouse.button == 0 || e.mouse.button == 4 || e.mouse.button == 5)) {
            if (e.mouse.button == 0) {
                QTimer::singleShot(0, &callback, [this, x = e.mouse.x, y = e.mouse.y] { emit screen.clicked(x, y); });
                return;
            }
            const auto key = e.mouse.button == 4 ? Key::WheelUp : Key::WheelDown;
            QTimer::singleShot(0, &callback, [this, key, x = e.mouse.x, y = e.mouse.y] {
                emit screen.wheel(key, x, y);
            });
        } else if (e.type == TERMPAINT_EV_MISC) {
            const bool focused = e.misc.atom == termpaint_input_focus_in();
            if (focused || e.misc.atom == termpaint_input_focus_out())
                QTimer::singleShot(0, &callback, [this, focused] { emit screen.focusChanged(focused); });
        } else if (e.type == TERMPAINT_EV_KEY && !(e.key.modifier & ~textModifiers)) {
            const auto atom = e.key.atom;
            if (atom == termpaint_input_space()) {
                QTimer::singleShot(0, &callback, [this] { emit screen.textEntered(QStringLiteral(" ")); });
                return;
            }
            if (e.key.modifier) return;
            Key key;
            if (atom == termpaint_input_escape()) key = Key::Escape;
            else if (atom == termpaint_input_tab()) key = Key::Tab;
            else if (atom == termpaint_input_enter()) key = Key::Enter;
            else if (atom == termpaint_input_backspace()) key = Key::Backspace;
            else if (atom == termpaint_input_arrow_up()) key = Key::Up;
            else if (atom == termpaint_input_arrow_down()) key = Key::Down;
            else if (atom == termpaint_input_arrow_left()) key = Key::Left;
            else if (atom == termpaint_input_arrow_right()) key = Key::Right;
            else if (atom == termpaint_input_f1()) key = Key::Help;
            else if (atom == termpaint_input_f2()) key = Key::Servers;
            else if (atom == termpaint_input_f3()) key = Key::Channels;
            else if (atom == termpaint_input_f7()) key = Key::Back;
            else if (atom == termpaint_input_f8()) key = Key::Forward;
            else if (atom == termpaint_input_page_up()) key = Key::Earlier;
            else if (atom == termpaint_input_page_down()) key = Key::Later;
            else if (atom == termpaint_input_home()) key = Key::Home;
            else if (atom == termpaint_input_end()) key = Key::End;
            else if (atom == termpaint_input_f4()) key = Key::Submit;
            else if (atom == termpaint_input_f10()) key = Key::Quit;
            else return;
            QTimer::singleShot(0, &callback, [this, key] { emit screen.keyPressed(key); });
        } else if (e.type == TERMPAINT_EV_PASTE) {
            if (e.paste.initial) {
                QTimer::singleShot(0, &callback, [this] { emit screen.pasteStarted(); });
                acceptingPaste = true;
                paste.clear();
            }
            if (!acceptingPaste) return;
            if (paste.size() + qsizetype(e.paste.length) > 1024 * 1024) {
                acceptingPaste = false;
                paste.clear();
                QTimer::singleShot(0, &screen, &Terminal::pasteRejected);
                return;
            }
            if (e.paste.length) paste.append(e.paste.string, e.paste.length);
            if (e.paste.final) {
                auto value = QString::fromUtf8(paste);
                value.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
                value.replace(QLatin1Char('\r'), QLatin1Char('\n'));
                acceptingPaste = false;
                paste.clear();
                QTimer::singleShot(0, &callback, [this, value] { emit screen.pasted(value); });
            }
        }
    }

    bool open()
    {
        char path[256];
        if (!Terminal::available() || ::ttyname_r(STDIN_FILENO, path, sizeof path)) return false;
        // A separate open file description keeps O_NONBLOCK out of the parent shell.
        fd = ::open(path, O_RDWR | O_NONBLOCK | O_CLOEXEC | O_NOCTTY);
        struct stat a{}, b{};
        if (fd < 0 || ::fstat(fd, &a) || ::fstat(STDIN_FILENO, &b) || a.st_rdev != b.st_rdev
            || ::tcgetpgrp(fd) != ::getpgrp() || ::tcgetattr(fd, &saved)) return false;
        extent = dimensions(fd);
        if (!extent.isValid()) return false;
        std::fflush(stdout);
        std::fflush(stderr);
        if (!isolate(STDOUT_FILENO, savedOut) || !isolate(STDERR_FILENO, savedErr)) return false;
        auto mode = saved;
        ::cfmakeraw(&mode);
        if (::tcsetattr(fd, TCSANOW, &mode)) return false;
        raw = true;
        reader = std::make_unique<QSocketNotifier>(fd, QSocketNotifier::Read);
        writer = std::make_unique<QSocketNotifier>(fd, QSocketNotifier::Write);
        writer->setEnabled(false);
        callback.setSingleShot(true);
        callback.setInterval(30);
        termpaint_integration_init(this,
            [](termpaint_integration* i) { termpaint_integration_deinit(i); },
            [](termpaint_integration* i, const char* s, int n) { static_cast<State*>(i)->output.append(s, n); },
            [](termpaint_integration*) {});
        termpaint_integration_set_request_callback(this, [](termpaint_integration* i) {
            auto& timer = static_cast<State*>(i)->callback;
            if (!timer.isActive()) timer.start();
        });
        terminal = termpaint_terminal_new(this);
        termpaint_terminal_set_event_cb(terminal, [](void* context, termpaint_event* e) {
            static_cast<State*>(context)->event(*e);
        }, this);
        termpaint_terminal_setup_fullscreen(terminal, extent.width(), extent.height(), "");
        termpaint_terminal_set_cursor_visible(terminal, false);
        termpaint_terminal_request_focus_change_reports(terminal, true);
        termpaint_terminal_handle_paste(terminal, true);
        termpaint_terminal_request_tagged_paste(terminal, true);
        QObject::connect(&callback, &QTimer::timeout, &screen, [this] {
            termpaint_terminal_callback(terminal);
            pump();
        });
        QObject::connect(writer.get(), &QSocketNotifier::activated, &screen, [this] { pump(); });
        QObject::connect(reader.get(), &QSocketNotifier::activated, &screen, [this] {
            char buffer[4096];
            const auto n = ::read(fd, buffer, sizeof buffer);
            if (n < 0 && (errno == EINTR || errno == EAGAIN)) return;
            if (n <= 0) return fail();
            termpaint_terminal_add_input_data(terminal, buffer, unsigned(n));
            pump();
        });
        pump();
        return !broken;
    }
};

Terminal::Terminal() = default;
Terminal::~Terminal() = default;

bool Terminal::available()
{
    struct stat a{}, b{};
    return ::isatty(STDIN_FILENO) && ::isatty(STDOUT_FILENO)
        && !::fstat(STDIN_FILENO, &a) && !::fstat(STDOUT_FILENO, &b) && a.st_rdev == b.st_rdev
        && qgetenv("TERM") != "dumb" && QByteArray(nl_langinfo(CODESET)).toUpper() == "UTF-8";
}

bool Terminal::foreground() const
{
    return state && !state->broken && ::tcgetpgrp(state->fd) == ::getpgrp()
        && dimensions(state->fd) == state->extent;
}

bool Terminal::start()
{
    if (state) return false;
    auto next = std::make_unique<State>(*this);
    if (!next->open()) return false;
    next->theme(themeName);
    state = std::move(next);
    return true;
}

QSize Terminal::size() const { return state ? state->extent : QSize(); }

void Terminal::resize()
{
    if (!state) return;
    const auto next = dimensions(state->fd);
    if (!next.isValid() || next == state->extent) return;
    state->fullPaint = true;
    state->extent = next;
    termpaint_surface_resize(termpaint_terminal_get_surface(state->terminal), next.width(), next.height());
    emit resized();
}

void Terminal::setMouseCapture(bool enabled)
{
    if (!state || state->mouseCapture == enabled || qEnvironmentVariableIsSet("MATTERLEAST_NO_MOUSE")) return;
    state->mouseCapture = enabled;
    termpaint_terminal_set_mouse_mode(state->terminal, enabled ? TERMPAINT_MOUSE_MODE_CLICKS : TERMPAINT_MOUSE_MODE_OFF);
    state->pump();
}

void Terminal::setTheme(const QString& theme)
{
    // Shell loads the preference before start(), and stop() discards the TTY state on suspend.
    themeName = theme;
    if (!state) return;
    state->theme(themeName);
    redraw();
}

bool Terminal::bubbleTheme() const { return state && state->bubble; }

void Terminal::activity(int count, bool title, bool bell)
{
    if (!state || state->broken || state->output.size() > 8192) return;
    const int value = title ? count : -1;
    if (!bell && state->lastTitle == value) return;
    if (state->lastTitle != value) {
        state->lastTitle = value;
        const auto label = value > 0 ? QString("(%1) MatterLeast").arg(value) : QStringLiteral("MatterLeast");
        termpaint_terminal_set_title(state->terminal, label.toUtf8().constData(), TERMPAINT_TITLE_MODE_PREFER_RESTORE);
    }
    if (bell) state->output.append('\a');
    state->pump();
}

void Terminal::redraw()
{
    if (!state) return;
    state->fullPaint = true;
    resize();
    emit repaintRequested();
}

int Terminal::cells(const QString& text) const
{
    if (!state || text.isEmpty()) return 0;
    int used = 0;
    State::layout(termpaint_terminal_get_surface(state->terminal), text, 1000000, false, false, used);
    return used;
}

QStringList Terminal::wrap(const QString& text, int columns, bool words) const
{
    QStringList lines;
    if (!state || columns < 1) return lines;
    auto* surface = termpaint_terminal_get_surface(state->terminal);
    for (const auto& line : text.split('\n')) {
        int used = 0;
        lines += State::layout(surface, line, columns, false, true, used, words);
    }
    return lines;
}

void Terminal::stop() { state.reset(); }

void Terminal::present(Frame frame, quint64 ticket)
{
    if (!state) return;
    state->pending = std::move(frame);
    state->nextTicket = ticket;
    state->dirty = true;
    state->pump();
}
}
