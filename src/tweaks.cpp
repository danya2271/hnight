#include "hnight/core.hpp"

#include <algorithm>
#include <cerrno>
#include <cctype>
#include <cstdlib>
#include <fcntl.h>
#include <glob.h>
#include <fnmatch.h>
#include <iomanip>
#include <sstream>
#include <stdexcept>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

namespace hnight {
namespace {
std::string checked(const Engine& engine, const Command& command) {
    const auto result = engine.runner(command);
    if (result.code != 0) throw std::runtime_error(command_text(command) + "\n" + result.output);
    return trim(result.output);
}

std::vector<std::string> split(const std::string& key) {
    std::vector<std::string> result;
    std::istringstream stream(key);
    std::string item;
    while (std::getline(stream, item, '|')) result.push_back(item);
    return result;
}

std::string environment(const char* name) {
    const auto* value = std::getenv(name);
    return value ? value : "";
}

bool has_token(std::string list, const std::string& value) {
    std::replace(list.begin(), list.end(), '[', ' ');
    std::replace(list.begin(), list.end(), ']', ' ');
    std::istringstream input(list);
    std::string word;
    while (input >> word) if (word == value) return true;
    return false;
}

std::string active_value(const std::string& value) {
    const auto begin = value.find('['), end = value.find(']');
    return begin != std::string::npos && end > begin ? value.substr(begin + 1, end - begin - 1) : trim(value);
}

std::map<std::string, std::string> targets(const Action& action, const Engine& engine) {
    if (action.kind != Kind::Sysfs) return action.settings;
    std::map<std::string, std::string> result;
    for (const auto& [pattern, value] : action.settings) {
        if (!pattern.starts_with("/sys/") || pattern.find("..") != std::string::npos)
            throw std::runtime_error("Недопустимый sysfs selector");
        const auto mapped = engine.sysfs_root / pattern.substr(5);
        glob_t matches{};
        const int code = glob(mapped.c_str(), GLOB_NOSORT, nullptr, &matches);
        if (code != 0 && code != GLOB_NOMATCH) { globfree(&matches); throw std::runtime_error("Ошибка поиска sysfs"); }
        for (std::size_t i = 0; i < matches.gl_pathc; ++i) {
            const fs::path path = matches.gl_pathv[i];
            if (!action.block_device_type.empty()) {
                const auto disk = path.parent_path().parent_path();
                const auto name = disk.filename().string();
                const bool sd = name.starts_with("sd") && name.size() > 2 &&
                    std::all_of(name.begin() + 2, name.end(), [](unsigned char c) { return c >= 'a' && c <= 'z'; });
                const bool nvme = name.starts_with("nvme") && name.find('n', 4) != std::string::npos;
                if ((!sd && !nvme) || fs::exists(disk / "partition") || !fs::exists(disk / "device")) continue;
                const auto rotation = path.parent_path() / "rotational";
                if (!fs::exists(rotation)) continue;
                const auto expected = action.block_device_type == "hdd" ? "1" : "0";
                if (trim(read_text(rotation)) != expected) continue;
                if (!fs::exists(disk / "ro") || trim(read_text(disk / "ro")) != "0") continue;
                const auto canonical = fs::canonical(disk);
                bool excluded = false;
                for (const auto& part : canonical)
                    if (part == "virtual" || part.string().starts_with("usb")) excluded = true;
                if (excluded) continue;
            }
            if (action.id == "usb-autosuspend" || action.id == "usb-no-autosuspend") {
                const auto device = path.parent_path().parent_path();
                if (!fs::exists(device / "idVendor")) continue; // Skip interfaces and virtual entries.
                bool skip = false;
                // Exclude hubs and every HID/storage interface, including composite devices.
                std::error_code error;
                for (const auto& child : fs::directory_iterator(device, error)) {
                    const auto interface_class = child.path() / "bInterfaceClass";
                    if (fs::exists(interface_class)) {
                        const auto type = trim(read_text(interface_class));
                        if (type == "03" || type == "08" || type == "09") skip = true;
                    }
                }
                if (fs::exists(device / "bDeviceClass")) {
                    const auto type = trim(read_text(device / "bDeviceClass"));
                    if (type == "03" || type == "08" || type == "09") skip = true;
                }
                if (skip) continue;
            }
            result.emplace(path.string(), value);
        }
        globfree(&matches);
    }
    if (result.empty()) throw std::runtime_error("Подходящие параметры оборудования не найдены.");
    for (const auto& [name, value] : result) {
        const fs::path path = name;
        const auto file = path.filename().string();
        fs::path choices;
        if (file == "scaling_governor") choices = path.parent_path() / "scaling_available_governors";
        else if (file == "energy_performance_preference") choices = path.parent_path() / "energy_performance_available_preferences";
        else if (file == "scheduler" || file == "policy" || file == "enabled" || file == "defrag") choices = path;
        if (!choices.empty() && !has_token(read_text(choices), value))
            throw std::runtime_error("Не поддерживается " + value + ": " + path.string());
        (void)read_text(path);
    }
    return result;
}

std::string get_value(const Action& action, const Engine& engine, const std::string& key) {
    if (action.kind == Kind::Sysfs) return active_value(read_text(key));
    const auto fields = split(key);
    if (action.kind == Kind::GSettings && fields.size() == 2)
        return checked(engine, {"gsettings", "get", fields[0], fields[1]});
    if (action.kind == Kind::KConfig && fields.size() == 3)
        return checked(engine, {"kreadconfig6", "--file", fields[0], "--group", fields[1], "--key", fields[2], "--default", "__HNIGHT_UNSET__"});
    if (action.kind == Kind::Hyprland) {
        const auto result = checked(engine, {"hyprctl", "getoption", key});
        const auto colon = result.find(':');
        const auto type = result.substr(0, colon);
        if (colon == std::string::npos || (type != "int" && type != "float" && type != "bool"))
            throw std::runtime_error("Hyprland: неизвестный формат параметра " + key);
        return trim(result.substr(colon + 1, result.find('\n') - colon - 1));
    }
    throw std::runtime_error("Некорректное описание параметра " + key);
}

void set_value(const Action& action, const Engine& engine, const std::string& key, const std::string& value) {
    if (action.kind == Kind::Sysfs) {
        const int fd = open(key.c_str(), O_WRONLY | O_CLOEXEC);
        if (fd < 0) throw std::runtime_error("Не удалось открыть параметр: " + key);
        const std::string text = value + '\n';
        const auto count = write(fd, text.data(), text.size());
        close(fd);
        if (count < 0 || static_cast<std::size_t>(count) != text.size()) throw std::runtime_error("Ошибка записи sysfs: " + key);
        // Regular files in isolated tests need truncation; sysfs does not support it.
        if (engine.sysfs_root != "/sys") fs::resize_file(key, text.size());
        if (get_value(action, engine, key) != value) throw std::runtime_error("Ядро не сохранило значение: " + key);
        return;
    }
    const auto fields = split(key);
    if (action.kind == Kind::GSettings && fields.size() == 2)
        (void)checked(engine, {"gsettings", "set", fields[0], fields[1], value});
    else if (action.kind == Kind::KConfig && fields.size() == 3) {
        Command command{"kwriteconfig6", "--file", fields[0], "--group", fields[1], "--key", fields[2]};
        if (value == "__HNIGHT_UNSET__") command.push_back("--delete");
        else command.push_back(value);
        (void)checked(engine, command);
    } else if (action.kind == Kind::Hyprland) {
        const auto output = checked(engine, {"hyprctl", "keyword", key, value});
        if (output != "ok") throw std::runtime_error("Hyprland отклонил параметр: " + output);
    } else throw std::runtime_error("Некорректное описание параметра " + key);
}

struct Lock {
    int fd = -1;
    explicit Lock(const fs::path& directory) {
        if (fs::create_directories(directory)) fs::permissions(directory, fs::perms::owner_all);
        struct stat status{};
        if (lstat(directory.c_str(), &status) != 0 || !S_ISDIR(status.st_mode) ||
            status.st_uid != geteuid() || (status.st_mode & 0022) != 0)
            throw std::runtime_error("Небезопасный каталог состояния: " + directory.string());
        fd = open((directory / ".lock").c_str(), O_CREAT | O_RDWR | O_CLOEXEC | O_NOFOLLOW, 0600);
        if (fd < 0) throw std::runtime_error("Нельзя открыть блокировку");
        if (flock(fd, LOCK_EX | LOCK_NB) != 0) { close(fd); fd = -1; throw std::runtime_error("Другая операция hnight уже выполняется"); }
    }
    ~Lock() { if (fd >= 0) close(fd); }
};

void permission(const Action& action, const Engine& engine) {
    if (!engine.require_root) return; // Tests use isolated paths and an injected runner.
    if (action.user_scope && geteuid() == 0) throw std::runtime_error("Desktop-настройки запускайте без sudo, от владельца сеанса.");
    if (!action.user_scope && geteuid() != 0) throw std::runtime_error("Системная настройка требует sudo hnight.");
}

std::string reload_kde(const Engine& engine) {
    const auto result = engine.runner({"qdbus6", "org.kde.KWin", "/KWin", "reconfigure"});
    return result.code == 0 ? "\nKWin перечитал настройки.\n" : "\nКонфиг сохранён; для применения эффекта выйдите и войдите в KDE.\n";
}
} // namespace

fs::path user_state_path() {
    const auto state = environment("XDG_STATE_HOME");
    if (!state.empty() && fs::path(state).is_absolute()) return fs::path(state) / "hnight";
    const auto home = environment("HOME");
    if (!home.empty() && fs::path(home).is_absolute()) return fs::path(home) / ".local/state/hnight";
    throw std::runtime_error("Не определён абсолютный HOME/XDG_STATE_HOME");
}

Engine engine_for(const Action& action) {
    Engine result;
    if (action.user_scope) result.state_dir = user_state_path();
    return result;
}

Runner user_runner(const Runner& runner) {
    return [runner](Command command) {
        if (!command.empty() && command[0] == "systemctl") command.insert(command.begin() + 1, "--user");
        return runner(command);
    };
}

bool extended_kind(Kind kind) {
    return kind == Kind::Sysfs || kind == Kind::GSettings || kind == Kind::KConfig ||
           kind == Kind::Hyprland || kind == Kind::DisableUserUnits;
}

std::string tweak_unavailable(const Action& action, const Engine& engine) {
    if (action.user_scope && geteuid() == 0 && engine.require_root) return "Настройка пользователя: запустите hnight без sudo.";
    if (action.kind == Kind::Sysctl) {
        if ((action.id == "vm-zram" || action.id == "vm-zram-cluster") && read_text("/proc/swaps").find("/dev/zram") == std::string::npos)
            return "Не обнаружен активный zram swap.";
        if (action.id == "vm-disk-swap" && read_text("/proc/swaps").find("/dev/zram") != std::string::npos)
            return "Этот профиль не подходит для активного zram.";
        if (action.id == "tcp-bbr") {
            const auto algorithms = engine.runner({"sysctl", "-n", "net.ipv4.tcp_available_congestion_control"});
            if (algorithms.code != 0 || !has_token(algorithms.output, "bbr")) return "BBR ещё не доступен в ядре.";
        }
        for (const auto& [key, value] : action.settings) {
            (void)value;
            if (engine.runner({"sysctl", "-n", key}).code != 0) return "Параметр ядра недоступен: " + key;
        }
        return {};
    }
    if (!extended_kind(action.kind)) return {};
    try {
        if (action.user_scope && engine.require_root) {
            auto desktop = environment("XDG_CURRENT_DESKTOP");
            std::transform(desktop.begin(), desktop.end(), desktop.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (action.kind == Kind::Hyprland && environment("HYPRLAND_INSTANCE_SIGNATURE").empty()) return "Нужен активный сеанс Hyprland.";
            if (action.kind == Kind::KConfig && desktop.find("kde") == std::string::npos) return "Нужен сеанс KDE Plasma 6.";
            if (action.kind == Kind::GSettings && desktop.find("gnome") == std::string::npos) return "Нужен активный сеанс GNOME.";
        }
        if (action.kind == Kind::DisableUserUnits) {
            const auto units = inspect_units(action.units, user_runner(engine.runner));
            for (const auto& [name, unit] : units) { (void)name; if (unit.load == "loaded") return {}; }
            return "Пользовательские службы не установлены.";
        }
        for (const auto& [key, value] : targets(action, engine)) {
            (void)value;
            (void)get_value(action, engine, key);
            if (action.kind == Kind::GSettings) {
                const auto fields = split(key);
                if (checked(engine, {"gsettings", "writable", fields[0], fields[1]}) != "true")
                    return "Параметр GNOME заблокирован политикой.";
            }
        }
    } catch (const std::exception& error) { return error.what(); }
    return {};
}

std::string tweak_details(const Action& action, const Engine& engine) {
    const auto reason = tweak_unavailable(action, engine);
    if (!reason.empty()) return "Недоступно: " + reason + '\n';
    if (action.kind == Kind::DisableUserUnits) {
        auto copy = action; copy.kind = Kind::DisableUnits;
        return availability(copy, user_runner(engine.runner));
    }
    std::string result;
    for (const auto& [key, value] : targets(action, engine))
        result += key + ": " + get_value(action, engine, key) + " → " + value + '\n';
    if (action.kind == Kind::Sysfs) result += action.persistent ?
        "Срок действия: постоянно; hnight-tweaks.service повторяет настройку при загрузке. Другие менеджеры могут её переопределить.\n" :
        "Срок действия: до перезагрузки или изменения другим менеджером питания.\n";
    if (action.kind == Kind::Hyprland) result += "Срок действия: текущий сеанс, до hyprctl reload. Файлы Hyprland не переписываются.\n";
    return result;
}

std::string apply_tweak(const Action& action, const Engine& engine) {
    permission(action, engine);
    if (action.kind == Kind::DisableUserUnits) {
        auto copy = action; copy.kind = Kind::DisableUnits;
        auto inner = engine; inner.require_root = false; inner.runner = user_runner(engine.runner);
        return inner.apply(copy);
    }
    const auto reason = tweak_unavailable(action, engine);
    if (!reason.empty()) throw std::runtime_error(reason);
    Lock lock(engine.state_dir);
    const auto state = engine.state_dir / (action.id + ".state");
    const auto boot = action.kind == Kind::Sysfs ? trim(read_text(engine.boot_id_path)) : "";
    bool replace_snapshot = false;
    if (engine.boot_replay) {
        check_persistent(action, engine);
        if (!fs::exists(persistent_path(action, engine))) return "Профиль уже удалён: " + action.id + '\n';
    }
    if (fs::exists(state) || fs::is_symlink(state)) {
        if (!engine.boot_replay || !action.persistent || fs::is_symlink(state))
            throw std::runtime_error("Сначала выполните откат " + action.id);
        const auto saved = saved_action(action, engine);
        if (saved.parameters != action.parameters)
            throw std::runtime_error("Постоянный профиль изменён; сначала выполните откат");
        std::istringstream previous(read_text(state));
        std::string format, id, lifetime;
        int kind = -1;
        previous >> format >> std::quoted(id) >> kind >> std::quoted(lifetime);
        if (format != "hnight-tweak-1" || kind != static_cast<int>(Kind::Sysfs))
            throw std::runtime_error("Неверный снимок аппаратной настройки");
        if (lifetime == boot) return "Уже применено в текущей загрузке: " + action.id + '\n';
        replace_snapshot = true; // Replace atomically only after all preflight checks.
    }
    if (!action.conflict_group.empty()) {
        for (const auto& other : catalog())
            if (other.id != action.id && other.conflict_group == action.conflict_group && fs::exists(engine.state_dir / (other.id + ".state")))
                throw std::runtime_error("Сначала откатите конфликтующий профиль: " + other.id);
    }
    const auto desired = targets(action, engine);
    std::map<std::string, std::string> before;
    std::ostringstream data;
    const auto lifetime = action.kind == Kind::Hyprland ? environment("HYPRLAND_INSTANCE_SIGNATURE") :
        action.kind == Kind::Sysfs ? boot : "";
    data << "hnight-tweak-1 " << std::quoted(action.id) << ' ' << static_cast<int>(action.kind)
         << ' ' << std::quoted(lifetime) << '\n';
    for (const auto& [name, value] : action.parameters)
        data << std::quoted("parameter") << ' ' << std::quoted(name) << ' ' << std::quoted(value) << '\n';
    for (const auto& [key, value] : desired) {
        before[key] = get_value(action, engine, key);
        data << std::quoted(key) << ' ' << std::quoted(before[key]) << ' ' << std::quoted(value) << '\n';
    }
    data << "end\n";
    const auto text = data.str();
    const auto snapshot_target = replace_snapshot ? fs::path(state.string() + ".new") : state;
    const int fd = open(snapshot_target.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) throw std::runtime_error("Не удалось создать снимок");
    const auto written = write(fd, text.data(), text.size());
    const bool ok = written >= 0 && static_cast<std::size_t>(written) == text.size() && fsync(fd) == 0;
    close(fd);
    if (!ok) { fs::remove(snapshot_target); throw std::runtime_error("Ошибка сохранения снимка"); }
    if (replace_snapshot) {
        std::error_code error;
        fs::rename(snapshot_target, state, error);
        if (error) {
            fs::remove(snapshot_target);
            throw std::runtime_error("Не удалось заменить снимок текущей загрузки: " + error.message());
        }
    }
    std::vector<std::string> attempted;
    bool recipe_created = false;
    try {
        if (action.persistent && !engine.boot_replay) {
            save_persistent(action, engine);
            recipe_created = true;
            (void)checked(engine, {"systemctl", "enable", "hnight-tweaks.service"});
        }
        for (const auto& [key, value] : desired) { attempted.push_back(key); set_value(action, engine, key, value); }
    } catch (const std::exception& failure) {
        const std::string original = failure.what();
        try {
            for (auto it = attempted.rbegin(); it != attempted.rend(); ++it) set_value(action, engine, *it, before.at(*it));
            if (recipe_created) remove_persistent(action, engine);
            fs::remove(state);
        } catch (const std::exception& rollback) {
            throw std::runtime_error(original + "\nОшибка отката: " + rollback.what() + "\nСнимок сохранён для undo.");
        }
        throw std::runtime_error(original + "\nИсходные значения восстановлены.");
    }
    return "Применено: " + action.title + (action.kind == Kind::KConfig ? reload_kde(engine) : "\n") +
        (action.kind == Kind::Sysfs ? (action.persistent ?
            "Постоянно: hnight-tweaks.service повторит настройку при загрузке. Другие менеджеры могут переопределить её.\n" :
            "До перезагрузки; другие менеджеры питания могут переопределить профиль.\n") : "");
}

std::string undo_tweak(const Action& action, const Engine& engine) {
    permission(action, engine);
    if (action.kind == Kind::DisableUserUnits) {
        auto copy = action; copy.kind = Kind::DisableUnits;
        auto inner = engine; inner.require_root = false; inner.runner = user_runner(engine.runner);
        return inner.undo(copy);
    }
    Lock lock(engine.state_dir);
    const auto state = engine.state_dir / (action.id + ".state");
    struct stat metadata{};
    if (lstat(state.c_str(), &metadata) != 0) {
        if (errno != ENOENT || action.kind != Kind::Sysfs || !action.persistent)
            throw std::runtime_error("Нет безопасного снимка для " + action.id);
        check_persistent(action, engine);
        const auto recipe = persistent_path(action, engine);
        if (!fs::exists(recipe)) throw std::runtime_error("Нет безопасного снимка для " + action.id);
        remove_persistent(action, engine);
        return "Постоянный рецепт удалён: runtime-снимка нет, поэтому значения оборудования не менялись.\n";
    }
    if (!S_ISREG(metadata.st_mode) || metadata.st_uid != geteuid() || (metadata.st_mode & 0022) != 0)
        throw std::runtime_error("Нет безопасного снимка для " + action.id);
    std::istringstream input(read_text(state));
    std::string format, id, session, key, old, desired;
    int kind = -1;
    input >> format >> std::quoted(id) >> kind >> std::quoted(session);
    if (format != "hnight-tweak-1" || id != action.id || kind != static_cast<int>(action.kind)) throw std::runtime_error("Неверный снимок настройки");
    std::map<std::string, std::pair<std::string, std::string>> values;
    bool complete = false;
    while (input >> std::quoted(key)) {
        if (key == "end") { complete = true; break; }
        if (!(input >> std::quoted(old) >> std::quoted(desired))) throw std::runtime_error("Обрезанный снимок");
        if (key == "parameter") {
            if (!action.parameters.contains(old) || action.parameters.at(old) != desired)
                throw std::runtime_error("Неверный параметр в снимке");
            continue;
        }
        if (action.kind == Kind::Sysfs) {
            const auto relative = fs::path(key).lexically_relative(engine.sysfs_root);
            if (relative.empty() || relative.is_absolute() || relative.string().starts_with("..")) throw std::runtime_error("Снимок ссылается вне sysfs");
            bool allowed = false;
            for (const auto& [pattern, target] : action.settings) {
                const auto mapped = (engine.sysfs_root / pattern.substr(5)).string();
                if (target == desired && fnmatch(mapped.c_str(), key.c_str(), FNM_PATHNAME) == 0) allowed = true;
            }
            if (!allowed) throw std::runtime_error("Посторонний sysfs-параметр в снимке");
        } else if (!action.settings.contains(key) || action.settings.at(key) != desired)
            throw std::runtime_error("Посторонний ключ или целевое значение в снимке");
        if (!values.emplace(key, std::pair{old, desired}).second) throw std::runtime_error("Повтор ключа в снимке");
    }
    input >> std::ws;
    if (!complete || !input.eof() || values.empty()) throw std::runtime_error("Пустой или обрезанный снимок");
    if (action.kind == Kind::Hyprland && session != environment("HYPRLAND_INSTANCE_SIGNATURE")) {
        fs::remove(state);
        return "Прежний сеанс Hyprland завершён. Удалён его runtime-снимок; текущий сеанс не менялся.\n";
    }
    if (action.kind == Kind::Sysfs && session != trim(read_text(engine.boot_id_path))) {
        remove_persistent(action, engine);
        fs::remove(state);
        return "Система уже перезагружена. Удалён снимок runtime-настроек предыдущей загрузки; оборудование не менялось.\n";
    }
    if (action.kind == Kind::Sysfs) check_persistent(action, engine);
    // Check every persistent desktop key before mutating any of them.
    if (action.kind == Kind::GSettings || action.kind == Kind::KConfig) {
        for (const auto& [name, pair] : values) {
            const auto current = get_value(action, engine, name);
            if (current != pair.second && current != pair.first)
                throw std::runtime_error("Параметр изменён извне: " + name + ". Проверьте его перед откатом.");
        }
    }
    for (const auto& [name, pair] : values) {
        if (action.kind == Kind::Sysfs && !fs::exists(name))
            throw std::runtime_error("Устройство отсутствует: " + name + ". Подключите его для полного отката.");
        set_value(action, engine, name, pair.first);
    }
    remove_persistent(action, engine);
    fs::remove(state);
    return "Восстановлено: " + action.title + (action.kind == Kind::KConfig ? reload_kde(engine) : "\n");
}
} // namespace hnight
