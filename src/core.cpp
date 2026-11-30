#include "hnight/core.hpp"

#include <array>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <cstring>
#include <cstdlib>
#include <fcntl.h>
#include <fstream>
#include <iomanip>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <sstream>
#include <stdexcept>
#include <sys/stat.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>

namespace hnight {
std::string trim(std::string value) {
    const auto start = value.find_first_not_of(" \t\r\n");
    if (start == std::string::npos) return {};
    return value.substr(start, value.find_last_not_of(" \t\r\n") - start + 1);
}

std::string read_text(const fs::path& path) {
    std::ifstream stream(path);
    if (!stream) throw std::runtime_error("Не удалось прочитать " + path.string());
    return {std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
}

std::string format_bytes(std::uint64_t bytes) {
    static constexpr std::array units{"B", "KiB", "MiB", "GiB", "TiB"};
    double value = static_cast<double>(bytes);
    std::size_t index = 0;
    while (value >= 1024.0 && index + 1 < units.size()) { value /= 1024.0; ++index; }
    std::ostringstream out;
    out << std::fixed << std::setprecision(index == 0 ? 0 : 1) << value << ' ' << units[index];
    return out.str();
}

int parse_number(const std::string& text, int minimum, int maximum, const std::string& name) {
    int number = 0;
    auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), number);
    if (error != std::errc{} || end != text.data() + text.size() || number < minimum || number > maximum)
        throw std::runtime_error(name + ": ожидается целое число " + std::to_string(minimum) + ".." + std::to_string(maximum));
    return number;
}

std::string command_text(const Command& args) {
    std::string result;
    for (const auto& arg : args) {
        if (!result.empty()) result += ' ';
        result += '\'';
        for (const char c : arg) result += c == '\'' ? "'\\''" : std::string(1, c);
        result += '\'';
    }
    return result;
}

Result run_command(const Command& args) {
    if (args.empty()) return {1, "Empty command"};
    std::string executable;
    // Never use the caller's PATH for privileged operations.
    for (const std::string prefix : {"/usr/bin/", "/usr/sbin/", "/bin/", "/sbin/"}) {
        const auto path = prefix + args.front();
        if (args.front().find('/') == std::string::npos && access(path.c_str(), X_OK) == 0) {
            executable = path;
            break;
        }
    }
    if (executable.empty()) return {127, "Не установлена команда: " + args.front() + "\n"};
    int descriptors[2];
    if (pipe2(descriptors, O_CLOEXEC) != 0) return {1, std::strerror(errno)};
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_adddup2(&actions, descriptors[1], STDOUT_FILENO);
    posix_spawn_file_actions_adddup2(&actions, descriptors[1], STDERR_FILENO);
    posix_spawn_file_actions_addclose(&actions, descriptors[0]);
    posix_spawn_file_actions_addclose(&actions, descriptors[1]);
    posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
    posix_spawnattr_t attributes;
    posix_spawnattr_init(&attributes);
    posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETPGROUP);
    posix_spawnattr_setpgroup(&attributes, 0);
    std::vector<char*> argv;
    for (const auto& arg : args) argv.push_back(const_cast<char*>(arg.c_str()));
    argv.push_back(nullptr);
    std::vector<std::string> environment{
        std::string("PATH=/usr/sbin:/usr/bin:/sbin:/bin"), std::string("LC_ALL=C"),
        std::string("SYSTEMD_PAGER="), std::string("SYSTEMD_COLORS=0"),
        std::string("SYSTEMD_PAGERSECURE=1"), std::string("TERM=dumb")
    };
    if (geteuid() != 0) {
        for (const char* key : {"HOME", "XDG_CONFIG_HOME", "XDG_RUNTIME_DIR", "DBUS_SESSION_BUS_ADDRESS",
                               "WAYLAND_DISPLAY", "DISPLAY", "HYPRLAND_INSTANCE_SIGNATURE",
                               "XDG_CURRENT_DESKTOP", "KDE_FULL_SESSION", "KDE_SESSION_VERSION"}) {
            if (const auto* value = std::getenv(key)) environment.push_back(std::string(key) + "=" + value);
        }
    }
    std::vector<char*> env;
    for (auto& item : environment) env.push_back(item.data());
    env.push_back(nullptr);
    pid_t pid = 0;
    const int error = posix_spawn(&pid, executable.c_str(), &actions, &attributes, argv.data(), env.data());
    posix_spawn_file_actions_destroy(&actions);
    posix_spawnattr_destroy(&attributes);
    close(descriptors[1]);
    if (error != 0) { close(descriptors[0]); return {1, std::strerror(error)}; }
    fcntl(descriptors[0], F_SETFL, O_NONBLOCK);
    std::string output;
    int status = 0;
    bool exited = false;
    bool eof = false;
    bool timed_out = false;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::minutes(5);
    while (!exited || !eof) {
        if (std::chrono::steady_clock::now() >= deadline) {
            kill(-pid, SIGKILL);
            timed_out = true;
            break;
        }
        pollfd descriptor{descriptors[0], POLLIN, 0};
        poll(&descriptor, 1, 50);
        std::array<char, 4096> buffer{};
        ssize_t count;
        while ((count = read(descriptors[0], buffer.data(), buffer.size())) > 0) {
            if (output.size() < 1024 * 1024) output.append(buffer.data(), static_cast<std::size_t>(count));
        }
        if (count == 0) eof = true;
        else if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) eof = true;
        if (!exited) {
            const auto waited = waitpid(pid, &status, WNOHANG);
            exited = waited == pid || (waited < 0 && errno != EINTR);
        }
    }
    close(descriptors[0]);
    if (!exited) while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
    if (timed_out) return {124, output + "\nКоманда превысила таймаут 5 минут\n"};
    return {WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status), output};
}

Config parse_config(const std::string& text) {
    Config config;
    std::map<std::string, bool*> flags{
        {"pacman", &config.pacman}, {"journal", &config.journal}, {"coredumps", &config.coredumps},
        {"thumbnails", &config.thumbnails}, {"pip", &config.pip}, {"npm", &config.npm},
        {"mesa_shader", &config.mesa_shader}
    };
    std::map<std::string, bool> seen;
    std::istringstream input(text);
    std::string line;
    int number = 0;
    while (std::getline(input, line)) {
        ++number;
        line = trim(line.substr(0, line.find('#')));
        if (line.empty()) continue;
        const auto equal = line.find('=');
        if (equal == std::string::npos) throw std::runtime_error("Конфиг, строка " + std::to_string(number) + ": требуется key=value");
        const auto key = trim(line.substr(0, equal));
        const auto value = trim(line.substr(equal + 1));
        if (seen[key]) throw std::runtime_error("Повтор ключа конфигурации: " + key);
        seen[key] = true;
        if (key == "days") config.days = parse_number(value, 1, 3650, key);
        else if (key == "keep_versions") config.keep_versions = parse_number(value, 1, 100, key);
        else if (flags.contains(key)) {
            if (value != "true" && value != "false") throw std::runtime_error(key + ": ожидается true или false");
            *flags.at(key) = value == "true";
        } else throw std::runtime_error("Неизвестный ключ конфигурации: " + key);
    }
    return config;
}

Config load_config(const fs::path& path, bool required) {
    if (!fs::exists(path)) {
        if (required) throw std::runtime_error("Конфиг не найден: " + path.string());
        return {};
    }
    return parse_config(read_text(path));
}

std::string serialize_config(const Config& config) {
    std::ostringstream out;
    out << "# hnight configuration; see /usr/share/hnight/hnight.conf.example\n"
        << "days=" << config.days << "\nkeep_versions=" << config.keep_versions << std::boolalpha
        << "\npacman=" << config.pacman << "\njournal=" << config.journal << "\ncoredumps=" << config.coredumps
        << "\nthumbnails=" << config.thumbnails << "\npip=" << config.pip << "\nnpm=" << config.npm
        << "\nmesa_shader=" << config.mesa_shader << '\n';
    return out.str();
}

void save_config(const fs::path& path, const Config& config) {
    const auto text = serialize_config(config);
    (void)parse_config(text);
    if (!path.parent_path().empty()) fs::create_directories(path.parent_path());
    // A unique adjacent file and rename avoid partial configuration files.
    std::string name = path.string() + ".XXXXXX";
    const int fd = mkstemp(name.data());
    if (fd < 0) throw std::runtime_error("Не удалось создать конфиг: " + std::string(std::strerror(errno)));
    std::size_t offset = 0;
    while (offset < text.size()) {
        const auto count = write(fd, text.data() + offset, text.size() - offset);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) { close(fd); unlink(name.c_str()); throw std::runtime_error("Ошибка записи конфига"); }
        offset += static_cast<std::size_t>(count);
    }
    if (fsync(fd) != 0) { close(fd); unlink(name.c_str()); throw std::runtime_error("Ошибка fsync конфига"); }
    close(fd);
    if (rename(name.c_str(), path.c_str()) != 0) {
        unlink(name.c_str());
        throw std::runtime_error("Не удалось сохранить конфиг: " + path.string());
    }
}

std::string distribution_family(const fs::path& os_release) {
    std::string id, like;
    std::istringstream release(read_text(os_release));
    std::string line;
    while (std::getline(release, line)) {
        const auto equal = line.find('=');
        if (equal == std::string::npos) continue;
        const auto key = trim(line.substr(0, equal));
        auto value = trim(line.substr(equal + 1));
        if (value.size() >= 2 && (value.front() == '"' || value.front() == '\'') && value.back() == value.front())
            value = value.substr(1, value.size() - 2);
        if (key == "ID") id = value;
        if (key == "ID_LIKE") like = value;
    }
    std::istringstream families(id + " " + like);
    while (families >> line) {
        if (line == "arch") return "arch";
        if (line == "debian" || line == "ubuntu" || line == "linuxmint") return "debian";
    }
    return "unknown";
}

Host inspect_host() {
    Host host;
    host.family = distribution_family();
    host.name = "Linux";
    std::istringstream release(read_text("/etc/os-release"));
    std::string line;
    while (std::getline(release, line)) {
        if (!line.starts_with("PRETTY_NAME=")) continue;
        auto value = trim(line.substr(12));
        if (value.size() >= 2 && (value.front() == '"' || value.front() == '\'') && value.back() == value.front())
            value = value.substr(1, value.size() - 2);
        host.name = value;
    }
    struct utsname system{};
    if (uname(&system) == 0) host.kernel = std::string(system.release) + " " + system.machine;
    host.cpus = std::thread::hardware_concurrency();
    host.systemd = fs::is_directory("/run/systemd/system");
    std::istringstream memory(read_text("/proc/meminfo"));
    while (std::getline(memory, line)) {
        std::istringstream fields(line);
        std::string key;
        std::uint64_t value = 0;
        fields >> key >> value;
        if (key == "MemTotal:") host.memory_total = value * 1024;
        if (key == "MemAvailable:") host.memory_available = value * 1024;
    }
    host.zram = read_text("/proc/swaps").find("/dev/zram") != std::string::npos;
    return host;
}

std::string host_report(const Host& host) {
    std::ostringstream out;
    out << host.name << " [" << host.family << "]\nЯдро: " << host.kernel
        << "\nЛогических CPU: " << host.cpus << "\nОЗУ: " << format_bytes(host.memory_total)
        << ", доступно " << format_bytes(host.memory_available)
        << "\nsystemd: " << (host.systemd ? "да" : "нет") << "\nzram swap: " << (host.zram ? "да" : "нет")
        << "\nvm.swappiness = " << trim(read_text("/proc/sys/vm/swappiness"))
        << "\nvm.vfs_cache_pressure = " << trim(read_text("/proc/sys/vm/vfs_cache_pressure"))
        << "\nОценки impact качественные и зависят от нагрузки; это не результаты бенчмарка.\n";
    if (host.family != "arch") out << "Полная поддержка: Arch/CachyOS/Manjaro. Debian/Ubuntu/Mint: предварительное обнаружение.\n";
    if (host.zram) out << "При zram swappiness >100 может быть оправдан; автоматическое снижение не предлагается.\n";
    return out.str();
}

fs::path user_cache_path() {
    if (const char* xdg = std::getenv("XDG_CACHE_HOME"); xdg && fs::path(xdg).is_absolute()) return xdg;
    if (const char* home = std::getenv("HOME"); home && fs::path(home).is_absolute()) return fs::path(home) / ".cache";
    throw std::runtime_error("Не определён абсолютный HOME/XDG_CACHE_HOME");
}

fs::path default_config_path() {
    if (geteuid() == 0) return "/etc/hnight/hnight.conf";
    if (const char* xdg = std::getenv("XDG_CONFIG_HOME"); xdg && fs::path(xdg).is_absolute()) return fs::path(xdg) / "hnight/hnight.conf";
    if (const char* home = std::getenv("HOME"); home && fs::path(home).is_absolute()) return fs::path(home) / ".config/hnight/hnight.conf";
    throw std::runtime_error("Не определён абсолютный HOME/XDG_CONFIG_HOME");
}
} // namespace hnight
