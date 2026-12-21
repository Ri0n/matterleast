// SPDX-License-Identifier: MIT
#include "Terminal.h"

#include <QByteArray>
#include <QSocketNotifier>
#include <QTimer>
#include <termpaint.h>
#include <cerrno>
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
    QSize extent;
    termpaint_terminal* terminal = nullptr;
    QTimer callback;
    std::unique_ptr<QSocketNotifier> reader, writer;
    QByteArray output, paste;
    qsizetype written = 0;
    bool acceptingPaste = false;
    QString pendingLabel;
    bool dirty = false;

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

    void pump()
    {
        if (broken) return;
        if (output.isEmpty() && dirty) {
            dirty = false;
            auto* surface = termpaint_terminal_get_surface(terminal);
            termpaint_surface_clear(surface, TERMPAINT_DEFAULT_COLOR, TERMPAINT_DEFAULT_COLOR);
            termpaint_surface_write_with_colors(surface, 0, 0, pendingLabel.toUtf8().constData(),
                                                TERMPAINT_DEFAULT_COLOR, TERMPAINT_DEFAULT_COLOR);
            termpaint_terminal_flush(terminal, false);
        }
        if (!drain()) return fail();
        writer->setEnabled(!output.isEmpty() || dirty);
    }

    void event(const termpaint_event& e)
    {
        // Copy borrowed bytes before returning to the decoder. Deliver outside its stack.
        if (e.type == TERMPAINT_EV_CHAR && !e.c.modifier) {
            const auto value = QString::fromUtf8(e.c.string, e.c.length);
            QTimer::singleShot(0, &screen, [this, value] { emit screen.textEntered(value); });
        } else if (e.type == TERMPAINT_EV_CHAR && e.c.modifier == TERMPAINT_MOD_CTRL) {
            const auto key = QString::fromUtf8(e.c.string, e.c.length);
            QTimer::singleShot(0, &screen, [this, key] { emit screen.controlPressed(key); });
        } else if (e.type == TERMPAINT_EV_KEY && e.key.atom == termpaint_input_escape()) {
            QTimer::singleShot(0, &screen, &Terminal::escapePressed);
        } else if (e.type == TERMPAINT_EV_PASTE) {
            if (e.paste.initial) {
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
                QTimer::singleShot(0, &screen, [this, value] { emit screen.pasted(value); });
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

bool Terminal::start()
{
    if (state) return false;
    auto next = std::make_unique<State>(*this);
    if (!next->open()) return false;
    state = std::move(next);
    return true;
}

QSize Terminal::size() const { return state ? state->extent : QSize(); }

void Terminal::resize()
{
    if (!state) return;
    const auto next = dimensions(state->fd);
    if (!next.isValid() || next == state->extent) return;
    state->extent = next;
    termpaint_surface_resize(termpaint_terminal_get_surface(state->terminal), next.width(), next.height());
    emit resized();
}

void Terminal::drawLabel(const QString& label)
{
    if (!state) return;
    state->pendingLabel = label;
    state->dirty = true;
    state->pump();
}
}
