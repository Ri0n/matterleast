// SPDX-License-Identifier: MIT
// Deliberately independent of the frameworks inside the bundle being replaced.
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <signal.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

namespace fs = std::filesystem;

namespace {
pid_t launch(const fs::path& app, const fs::path& stage = {})
{
    const auto child = fork();
    if (child == 0) {
        if (stage.empty())
            execl("/usr/bin/open", "open", "-n", app.c_str(), nullptr);
        else
            execl("/usr/bin/open", "open", "-n", "-W", app.c_str(), "--args",
                  "--matterleast-update-stage", stage.c_str(), nullptr);
        _exit(127);
    }
    return child;
}

enum class Startup { Healthy, Exited, Unknown };

Startup startup(pid_t child, const fs::path& marker)
{
    if (child <= 0) return Startup::Exited;
    for (int i = 0; i < 900; ++i) {
        const auto result = waitpid(child, nullptr, WNOHANG);
        if (fs::is_regular_file(marker)) return Startup::Healthy;
        if (result == child) return Startup::Exited;
        if (result < 0 && errno != EINTR) break;
        usleep(100000);
    }
    // Never exchange a bundle underneath a possibly running process.
    return Startup::Unknown;
}

bool verify(const fs::path& app)
{
    const auto child = fork();
    if (child == 0) {
        execl("/usr/bin/codesign", "codesign", "--verify", "--deep", "--strict", app.c_str(), nullptr);
        _exit(127);
    }
    if (child < 0) return false;
    int status = 0;
    while (waitpid(child, &status, 0) < 0)
        if (errno != EINTR) return false;
    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}
}

int main(int argc, char** argv)
{
    if (argc != 4) return 1;
    const auto parent = static_cast<pid_t>(std::strtol(argv[1], nullptr, 10));
    const fs::path app(argv[2]), stage(argv[3]), next = stage / "MatterLeast.app";
    struct stat info {};
    if (parent <= 1 || !app.is_absolute() || app.filename() != "MatterLeast.app"
        || stage.parent_path() != app.parent_path() || stage.filename().string().find(".matterleast-") != 0
        || lstat(stage.c_str(), &info) || !S_ISDIR(info.st_mode) || info.st_uid != getuid()
        || (info.st_mode & 0077) || fs::exists(stage / "startup.ok") || fs::is_symlink(app) || fs::is_symlink(next)
        || !fs::equivalent(argv[0], app / "Contents/MacOS/MatterLeastBundleUpdater")) return 2;

    for (int i = 0; i < 600 && kill(parent, 0) == 0; ++i) usleep(100000);
    if (kill(parent, 0) == 0 || errno != ESRCH) return 3;
    if (!verify(next) || renamex_np(app.c_str(), next.c_str(), RENAME_SWAP) != 0) {
        launch(app);
        return 4;
    }
    const auto marker = stage / "startup.ok";
    const auto state = startup(launch(app, stage.filename()), marker);
    if (state == Startup::Unknown) return 7;
    if (state == Startup::Exited) {
        if (renamex_np(app.c_str(), next.c_str(), RENAME_SWAP) != 0) return 5;
        launch(app);
        return 6;
    }
    std::error_code error;
    fs::remove(marker, error);
    fs::remove_all(next, error);
    fs::remove(stage, error);
    return 0;
}
