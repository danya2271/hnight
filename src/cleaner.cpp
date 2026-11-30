#include "hnight/core.hpp"

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <fcntl.h>
#include <sstream>
#include <stdexcept>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

namespace hnight {
namespace {
struct Fd {
    int value = -1;
    explicit Fd(int descriptor) : value(descriptor) {}
    ~Fd() { if (value >= 0) close(value); }
    Fd(const Fd&) = delete;
    Fd& operator=(const Fd&) = delete;
};

void error(CleanStats& stats, const std::string& text) {
    if (stats.errors.size() < 32) stats.errors.push_back(text);
}

void visit(int fd, dev_t device, std::time_t cutoff, bool apply, CleanStats& stats, unsigned int depth) {
    if (depth > 64) { error(stats, "Превышена глубина обхода 64"); return; }
    const int copy = dup(fd);
    if (copy < 0) { error(stats, std::strerror(errno)); return; }
    DIR* directory = fdopendir(copy);
    if (!directory) { close(copy); error(stats, std::strerror(errno)); return; }
    while (true) {
        errno = 0;
        const auto* entry = readdir(directory);
        if (!entry) {
            if (errno != 0) error(stats, std::strerror(errno));
            break;
        }
        const std::string name = entry->d_name;
        if (name == "." || name == "..") continue;
        struct stat before{};
        if (fstatat(fd, name.c_str(), &before, AT_SYMLINK_NOFOLLOW) != 0) {
            if (errno != ENOENT) error(stats, name + ": " + std::strerror(errno));
            continue;
        }
        if (before.st_dev != device || before.st_uid != geteuid()) { ++stats.skipped; continue; }
        if (S_ISDIR(before.st_mode)) {
            Fd child(openat(fd, name.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));
            if (child.value < 0) {
                if (errno != ENOENT) error(stats, name + ": " + std::strerror(errno));
                continue;
            }
            struct stat opened{};
            if (fstat(child.value, &opened) != 0 || opened.st_ino != before.st_ino || opened.st_dev != device) { ++stats.skipped; continue; }
            visit(child.value, device, cutoff, apply, stats, depth + 1);
            continue;
        }
        if (!S_ISREG(before.st_mode) || before.st_nlink != 1 || before.st_mtime >= cutoff ||
            name == "lock" || name == ".lock" || name.ends_with(".lock") || name.ends_with(".part")) {
            ++stats.skipped;
            continue;
        }
        // O_NOFOLLOW and descriptor-relative traversal never dereference links.
        Fd file(openat(fd, name.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC));
        if (file.value < 0) { if (errno != ENOENT) error(stats, name + ": " + std::strerror(errno)); continue; }
        struct stat current{};
        if (fstat(file.value, &current) != 0 || !S_ISREG(current.st_mode) || current.st_ino != before.st_ino ||
            current.st_dev != device || current.st_nlink != 1 || current.st_mtime >= cutoff) { ++stats.skipped; continue; }
        if (flock(file.value, LOCK_EX | LOCK_NB) != 0) { ++stats.skipped; continue; }
        if (apply && unlinkat(fd, name.c_str(), 0) != 0) {
            if (errno != ENOENT) error(stats, name + ": " + std::strerror(errno));
            continue;
        }
        ++stats.files;
        stats.bytes += current.st_size > 0 ? static_cast<std::uint64_t>(current.st_size) : 0;
    }
    closedir(directory);
}

struct CleanLock {
    int fd = -1;
    explicit CleanLock(bool system) {
        const auto directory = system ? fs::path("/run/hnight") : user_cache_path() / "hnight";
        if (fs::create_directories(directory)) fs::permissions(directory, fs::perms::owner_all);
        struct stat status{};
        if (lstat(directory.c_str(), &status) != 0 || !S_ISDIR(status.st_mode) || status.st_uid != geteuid() || (status.st_mode & 0022) != 0)
            throw std::runtime_error("Небезопасный каталог блокировки: " + directory.string());
        fd = open((directory / "clean.lock").c_str(), O_CREAT | O_RDWR | O_CLOEXEC | O_NOFOLLOW, 0600);
        if (fd < 0) throw std::runtime_error("Нельзя создать блокировку очистки");
        if (flock(fd, LOCK_EX | LOCK_NB) != 0) {
            close(fd);
            fd = -1;
            throw std::runtime_error("Очистка уже выполняется другим hnight");
        }
    }
    ~CleanLock() { if (fd >= 0) close(fd); }
    CleanLock(const CleanLock&) = delete;
    CleanLock& operator=(const CleanLock&) = delete;
};

CleanupReport perform_clean(const Config& config, bool system, bool apply, const Runner& runner) {
    CleanupReport report;
    std::ostringstream output;
    output << (apply ? "ОЧИСТКА" : "ПЛАН (без изменений)") << ": "
           << (system ? "системные кеши" : "кеши текущего пользователя")
           << ", файлы строго старше " << config.days << " дней\n";
    auto tree = [&](const fs::path& path) {
        const auto stats = clean_tree(path, config.days, apply);
        output << path.string() << ": " << stats.files << " файлов, " << format_bytes(stats.bytes)
               << " логического размера, пропущено " << stats.skipped << '\n';
        for (const auto& failure : stats.errors) { report.ok = false; output << "  Ошибка: " << failure << '\n'; }
    };
    auto external = [&](const Command& command, bool execute_in_preview) {
        output << command_text(command) << '\n';
        if (apply || execute_in_preview) {
            const auto result = runner(command);
            output << result.output;
            if (result.code != 0) { report.ok = false; output << "Код завершения: " << result.code << '\n'; }
        }
    };
    if (system) {
        if (config.pacman && fs::exists("/var/lib/pacman")) {
            if (fs::exists("/var/lib/pacman/db.lck")) {
                report.ok = false;
                output << "pacman занят (db.lck): пакетный кеш пропущен\n";
            } else {
                output << "Pacman: сохраняем минимум " << config.keep_versions << " версий каждого пакета.\n";
                external({"paccache", apply ? "--remove" : "--dryrun", "--cachedir", "/var/cache/pacman/pkg",
                    "--keep", std::to_string(config.keep_versions), "--min-mtime", std::to_string(config.days) + " days ago"}, true);
            }
        } else if (config.pacman) output << "Pacman не обнаружен; backend apt запланирован, кеш apt не меняется.\n";
        if (config.coredumps) tree("/var/lib/systemd/coredump");
        if (config.journal) {
            output << "Journal: только архивные журналы; активные файлы не ротируются принудительно.\n";
            external({"journalctl", "--vacuum-time=" + std::to_string(config.days) + "d"}, false);
            if (!apply) external({"journalctl", "--disk-usage"}, true);
        }
    } else {
        const auto cache = user_cache_path();
        if (config.thumbnails) tree(cache / "thumbnails");
        if (config.pip) tree(cache / "pip");
        if (config.mesa_shader) {
            output << "После удаления shader cache возможны компиляция шейдеров и статтеры.\n";
            tree(cache / "mesa_shader_cache");
            tree(cache / "mesa_shader_cache_db");
        }
        if (config.npm) {
            const char* home = std::getenv("HOME");
            if (!home || !fs::path(home).is_absolute()) throw std::runtime_error("Для npm нужен абсолютный HOME");
            tree(fs::path(home) / ".npm/_cacache");
        }
    }
    output << "Кеши могут быть созданы повторно. Undo очистки отсутствует; приложения могут заново загружать/генерировать данные.\n";
    report.text = output.str();
    return report;
}
} // namespace

CleanStats clean_tree(const fs::path& path, int days, bool apply) {
    CleanStats stats;
    if (days < 1 || days > 3650) throw std::runtime_error("Неверный возраст кеша");
    if (!path.is_absolute() || path == "/") throw std::runtime_error("Требуется конкретный абсолютный каталог кеша");
    int current = open("/", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (current < 0) throw std::runtime_error("Нельзя открыть корневой каталог");
    for (const auto& part : path.relative_path()) {
        if (part == "..") { close(current); throw std::runtime_error(".. в пути кеша запрещён"); }
        if (part == "." || part.empty()) continue;
        const int next = openat(current, part.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        const int failure = errno;
        close(current);
        if (next < 0) {
            if (failure != ENOENT) error(stats, path.string() + ": отказ обхода (симлинк/права): " + std::strerror(failure));
            return stats;
        }
        current = next;
    }
    Fd root(current);
    struct stat status{};
    if (fstat(root.value, &status) != 0) { error(stats, std::strerror(errno)); return stats; }
    const std::time_t cutoff = std::time(nullptr) - static_cast<std::time_t>(days) * 24 * 60 * 60;
    visit(root.value, status.st_dev, cutoff, apply, stats, 0);
    return stats;
}

CleanupReport clean(const Config& config, bool system, bool apply, const Runner& runner) {
    (void)parse_config(serialize_config(config));
    if (apply && system && geteuid() != 0) throw std::runtime_error("Для системной очистки нужны права root");
    if (!system && geteuid() == 0) throw std::runtime_error("Очистку пользователя запускайте без sudo; root очищает только --system");
    // A preview creates no directories or lock files.
    if (!apply) return perform_clean(config, system, false, runner);
    CleanLock lock(system);
    return perform_clean(config, system, true, runner);
}
} // namespace hnight
