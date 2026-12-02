#include "hnight/core.hpp"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <iomanip>
#include <limits>
#include <set>
#include <sstream>
#include <stdexcept>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

namespace hnight {
namespace {
struct Lock {
    int fd = -1;
    explicit Lock(const fs::path& directory) {
        if (fs::create_directories(directory)) fs::permissions(directory, fs::perms::owner_all);
        struct stat status{};
        if (lstat(directory.c_str(), &status) != 0 || !S_ISDIR(status.st_mode) ||
            status.st_uid != geteuid() || (status.st_mode & 0022) != 0)
            throw std::runtime_error("Небезопасный каталог состояния: " + directory.string());
        fd = open((directory / ".lock").c_str(), O_CREAT | O_RDWR | O_CLOEXEC | O_NOFOLLOW, 0600);
        if (fd < 0) throw std::runtime_error("Нельзя открыть блокировку состояния");
        if (flock(fd, LOCK_EX | LOCK_NB) != 0) {
            close(fd);
            fd = -1;
            throw std::runtime_error("Другая операция hnight уже выполняется");
        }
    }
    ~Lock() { if (fd >= 0) close(fd); }
    Lock(const Lock&) = delete;
    Lock& operator=(const Lock&) = delete;
};

void root_check(bool required) {
    if (required && geteuid() != 0) throw std::runtime_error("Нужны права root: используйте sudo hnight ... --apply");
}

std::string checked(const Runner& runner, const Command& command) {
    auto result = runner(command);
    if (result.code != 0) throw std::runtime_error(command_text(command) + "\n" + result.output);
    return result.output;
}

std::string sysctl_value(const Runner& runner, const std::string& key) {
    return trim(checked(runner, {"sysctl", "-n", key}));
}

void write_new(const fs::path& path, const std::string& content) {
    const int fd = open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) throw std::runtime_error("Не удалось создать " + path.string() + ": " + std::strerror(errno));
    std::size_t offset = 0;
    while (offset < content.size()) {
        const auto count = write(fd, content.data() + offset, content.size() - offset);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) { close(fd); unlink(path.c_str()); throw std::runtime_error("Ошибка записи " + path.string()); }
        offset += static_cast<std::size_t>(count);
    }
    const int synced = fsync(fd);
    close(fd);
    if (synced != 0) { unlink(path.c_str()); throw std::runtime_error("Ошибка fsync " + path.string()); }
}

struct Snapshot {
    std::map<std::string, Unit> units;
    std::map<std::string, std::string> settings;
    bool irqbalance = false;
    std::string irqbalance_config;
};

std::string encode(const Action& action, const Snapshot& snapshot) {
    std::ostringstream output;
    output << "hnight-state-1 " << std::quoted(action.id) << '\n';
    for (const auto& [name, value] : action.parameters) output << "parameter " << std::quoted(name) << ' ' << std::quoted(value) << '\n';
    for (const auto& [name, unit] : snapshot.units)
        output << "unit " << std::quoted(name) << ' ' << std::quoted(unit.enabled) << ' '
               << std::quoted(unit.active) << ' ' << std::quoted(unit.fragment) << '\n';
    for (const auto& [key, value] : snapshot.settings)
        output << "sysctl " << std::quoted(key) << ' ' << std::quoted(value) << '\n';
    if (snapshot.irqbalance) output << "irqbalance " << std::quoted(snapshot.irqbalance_config) << '\n';
    output << "end\n";
    return output.str();
}

Snapshot decode(const Action& action, const std::string& data) {
    Snapshot snapshot;
    std::istringstream input(data);
    std::string format, id, type, key, value;
    input >> format >> std::quoted(id);
    if (format != "hnight-state-1" || id != action.id) throw std::runtime_error("Повреждён файл состояния");
    bool complete = false;
    while (input >> type) {
        if (type == "end") { complete = true; break; }
        if (type == "irqbalance" && action.id == "enable-irqbalance" && !snapshot.irqbalance) {
            if (!(input >> std::quoted(snapshot.irqbalance_config))) throw std::runtime_error("Обрезанный снимок irqbalance");
            snapshot.irqbalance = true;
            continue;
        }
        if (!(input >> std::quoted(key) >> std::quoted(value))) throw std::runtime_error("Обрезанный снимок");
        if (type == "parameter") {
            if (!action.parameters.contains(key) || action.parameters.at(key) != value) throw std::runtime_error("Неверный параметр снимка");
        } else if (type == "unit") {
            Unit unit;
            unit.id = key;
            unit.enabled = value;
            if (!(input >> std::quoted(unit.active) >> std::quoted(unit.fragment))) throw std::runtime_error("Повреждён снимок unit");
            // Canonical systemd aliases may differ from names in the catalog.
            if (key.empty() || key.find('/') != std::string::npos || key.front() == '-') throw std::runtime_error("Неверное имя unit в снимке");
            snapshot.units.emplace(key, std::move(unit));
        } else if (type == "sysctl" && (action.settings.contains(key) ||
                   (action.id == "vm-writeback-bounded" && (key == "vm.dirty_ratio" || key == "vm.dirty_background_ratio"))))
            snapshot.settings.emplace(key, value);
        else throw std::runtime_error("Неизвестная запись состояния");
    }
    input >> std::ws;
    if (!complete || !input.eof() || (snapshot.units.empty() && snapshot.settings.empty())) throw std::runtime_error("Пустой или повреждённый снимок");
    return snapshot;
}

bool local_unit(const Unit& unit) {
    return unit.fragment.starts_with("/etc/systemd/system/") || unit.fragment.starts_with("/run/systemd/system/");
}

void restore_units(const Snapshot& snapshot, const Runner& runner) {
    // Unmask everything first, then restore enablement and runtime state.
    for (const auto& [name, unit] : snapshot.units) {
        if (!local_unit(unit)) checked(runner, {"systemctl", "unmask", name});
    }
    for (const auto& [name, unit] : snapshot.units) {
        if (unit.enabled == "enabled") checked(runner, {"systemctl", "enable", name});
        else if (unit.enabled == "enabled-runtime") checked(runner, {"systemctl", "enable", "--runtime", name});
        else if (unit.enabled != "static" && unit.enabled != "alias" && unit.enabled != "indirect")
            checked(runner, {"systemctl", "disable", name});
    }
    // Stop all inactive units before starting active ones, so dependencies can start normally.
    for (const auto& [name, unit] : snapshot.units)
        if (unit.active != "active") checked(runner, {"systemctl", "stop", name});
    for (const auto& [name, unit] : snapshot.units)
        if (unit.active == "active") checked(runner, {"systemctl", "start", name});
    for (const auto& [name, unit] : snapshot.units) {
        if (unit.enabled == "masked") checked(runner, {"systemctl", "mask", name});
        else if (unit.enabled == "masked-runtime") checked(runner, {"systemctl", "mask", "--runtime", name});
    }
}

fs::path irqbalance_file(const Engine& engine) {
    return engine.systemd_dir / "irqbalance.service.d/90-hnight.conf";
}

void safe_config_directory(const fs::path& directory) {
    fs::path current;
    for (const auto& part : directory) {
        current /= part;
        if (fs::is_symlink(current)) throw std::runtime_error("Каталог конфигурации заменён ссылкой: " + current.string());
    }
    fs::create_directories(directory);
    struct stat status{};
    if (lstat(directory.c_str(), &status) != 0 || !S_ISDIR(status.st_mode) ||
        status.st_uid != geteuid() || (status.st_mode & 0022) != 0)
        throw std::runtime_error("Небезопасный каталог конфигурации: " + directory.string());
}

void restore_irqbalance(const Snapshot& snapshot, const Engine& engine) {
    const auto config = irqbalance_file(engine);
    safe_config_directory(config.parent_path());
    if (fs::is_symlink(config) || (fs::exists(config) &&
        (!fs::is_regular_file(config) || snapshot.irqbalance_config.empty() || read_text(config) != snapshot.irqbalance_config)))
        throw std::runtime_error("Конфиг irqbalance изменён извне; проверьте вручную: " + config.string());
    const auto current = inspect_units({"irqbalance.service"}, engine.runner);
    const auto found = current.find("irqbalance.service");
    const bool installed = found != current.end() && found->second.load != "not-found";
    // Stop first so an originally active daemon starts with its original config.
    if (installed) checked(engine.runner, {"systemctl", "stop", "irqbalance.service"});
    if (fs::exists(config)) fs::remove(config);
    checked(engine.runner, {"systemctl", "daemon-reload"});
    if (installed) restore_units(snapshot, engine.runner);
}

std::string sysctl_file(const Action& action) {
    std::string result = "# Managed by hnight: " + action.id + "\n";
    for (const auto& [key, value] : action.settings) result += key + " = " + value + '\n';
    return result;
}

Action effective_sysctl(const Action& action, const Snapshot& snapshot) {
    auto result = action;
    if (action.minimum_settings) {
        for (auto& [key, value] : result.settings) {
            const auto& previous = snapshot.settings.at(key);
            if (std::stoull(previous) > std::stoull(value)) value = previous;
        }
    }
    return result;
}

void restore_settings(const Snapshot& snapshot, const Runner& runner) {
    for (const auto& [key, value] : snapshot.settings) {
        if (key == "vm.dirty_bytes" && value == "0" && snapshot.settings.contains("vm.dirty_ratio")) continue;
        if (key == "vm.dirty_background_bytes" && value == "0" && snapshot.settings.contains("vm.dirty_background_ratio")) continue;
        if (key == "vm.dirty_ratio" && snapshot.settings.contains("vm.dirty_bytes") && snapshot.settings.at("vm.dirty_bytes") != "0") continue;
        if (key == "vm.dirty_background_ratio" && snapshot.settings.contains("vm.dirty_background_bytes") && snapshot.settings.at("vm.dirty_background_bytes") != "0") continue;
        checked(runner, {"sysctl", "-w", key + "=" + value});
    }
}
} // namespace

std::map<std::string, Unit> inspect_units(const std::vector<std::string>& names, const Runner& runner) {
    if (names.empty()) return {};
    Command command{"systemctl", "show", "--no-pager",
        "--property=Id,Names,LoadState,ActiveState,UnitFileState,MemoryCurrent,FragmentPath,TriggeredBy,Triggers,RequiredBy,WantedBy,PartOf"};
    command.insert(command.end(), names.begin(), names.end());
    const auto result = runner(command);
    if (result.output.find("LoadState=") == std::string::npos)
        throw std::runtime_error("Не удалось запросить systemd: " + result.output);
    std::map<std::string, Unit> units;
    Unit current;
    std::string aliases;
    auto flush = [&] {
        if (current.id.empty()) return;
        units[current.id] = current;
        std::istringstream list(aliases);
        std::string alias;
        while (list >> alias) units[alias] = current;
        current = {};
        aliases.clear();
    };
    std::istringstream lines(result.output);
    std::string line;
    while (std::getline(lines, line)) {
        if (line.empty()) { flush(); continue; }
        const auto equal = line.find('=');
        if (equal == std::string::npos) continue;
        const auto key = line.substr(0, equal), value = line.substr(equal + 1);
        if (key == "Id") current.id = value;
        else if (key == "Names") aliases = value;
        else if (key == "LoadState") current.load = value;
        else if (key == "ActiveState") current.active = value;
        else if (key == "UnitFileState") current.enabled = value;
        else if (key == "FragmentPath") current.fragment = value;
        else if (key == "TriggeredBy") current.triggered_by = value;
        else if (key == "Triggers") current.triggers = value;
        else if (key == "RequiredBy") current.required_by = value;
        else if (key == "WantedBy") current.wanted_by = value;
        else if (key == "PartOf") current.part_of = value;
        else if (key == "MemoryCurrent" && value != "[not set]") {
            try {
                current.memory = std::stoull(value);
                if (current.memory == std::numeric_limits<std::uint64_t>::max()) current.memory = 0;
            } catch (const std::exception&) { current.memory = 0; }
        }
    }
    flush();
    return units;
}

std::string unit_report(const Unit& unit) {
    std::string output = unit.id + ": " + unit.active + ", " + unit.enabled + '\n';
    output += unit.memory ? "Память cgroup сейчас: " + format_bytes(unit.memory) + " (не гарантированная экономия).\n" :
        "Память cgroup: нет доступного измерения.\n";
    for (const auto& [label, value] : std::vector<std::pair<std::string, std::string>>{
             {"Активируют socket/path/timer", unit.triggered_by}, {"Активирует", unit.triggers},
             {"Требуют службу", unit.required_by}, {"Хотят службу", unit.wanted_by}, {"Часть", unit.part_of}})
        if (!value.empty()) output += label + ": " + value + '\n';
    return output;
}

std::string availability(const Action& action, const Runner& runner) {
    if (extended_kind(action.kind)) {
        auto engine = engine_for(action);
        engine.runner = runner;
        return tweak_details(action, engine);
    }
    if (action.kind == Kind::Manual) return "Справка; автоматическое применение недоступно";
    if (!action.units.empty()) {
        const auto units = inspect_units(action.units, runner);
        std::set<std::string> counted;
        std::string output;
        for (const auto& name : action.units) {
            const auto found = units.find(name);
            if (found == units.end() || found->second.load == "not-found" || !counted.insert(found->second.id).second) continue;
            const auto& unit = found->second;
            output += unit_report(unit);
            if (local_unit(unit)) output += " (локальный unit: disable/stop без mask)";
            output += '\n';
        }
        if (output.empty() && action.id == "enable-irqbalance") {
            try {
                return "irqbalance не установлен. При применении: " + command_text(irqbalance_install_command()) +
                    "\nПосле установки будет создан профиль постоянной балансировки IRQ.\n";
            } catch (const std::exception& error) { return std::string("Недоступно: ") + error.what() + '\n'; }
        }
        return output.empty() ? "Соответствующие units не установлены\n" : output;
    }
    std::string output;
    for (const auto& [key, value] : action.settings) {
        const auto result = runner({"sysctl", "-n", key});
        const auto current = result.code == 0 ? trim(result.output) : "недоступно";
        auto desired = value;
        if (action.minimum_settings && result.code == 0 && std::stoull(current) > std::stoull(value)) desired = current;
        output += key + ": " + current + " -> " + desired + '\n';
    }
    return output;
}

std::string plan_action(const Action& action, const Runner& runner) {
    std::string output = describe(action) + "\nТекущее состояние:\n";
    try { output += availability(action, runner); }
    catch (const std::exception& error) { output += std::string("Недоступно: ") + error.what() + '\n'; }
    if (action.kind == Kind::DisableUnits)
        output += "\nПлан: сохранить состояния units; disable --now; mask vendor-units. Локальные units только disable/stop.\n";
    if (action.id == "enable-irqbalance")
        output += "\nПлан: при отсутствии установить пакет irqbalance (pacman/apt-get); сохранить состояние службы; "
            "создать /etc/systemd/system/irqbalance.service.d/90-hnight.conf; "
            "убрать oneshot/debug, задать interval=" +
            (action.parameters.contains("interval") ? action.parameters.at("interval") : "10") + " и migrateval=" +
            (action.parameters.contains("migrate") ? action.parameters.at("migrate") : "4") + "; сохранить остальные аргументы и запреты CPU/IRQ; "
            "daemon-reload, enable и restart с проверкой active/enabled. ВЫКЛ удалит профиль и восстановит службу; пакет останется.\n";
    else if (action.kind == Kind::EnableUnits)
        output += "\nПлан: сохранить состояния units; enable --now. Маскированные units требуют ручного решения.\n";
    if (action.kind == Kind::Sysctl)
        output += "\nПлан: сохранить текущие значения; создать отдельный /etc/sysctl.d/99-zz-hnight-" + action.id + ".conf; sysctl -w только указанных ключей.\n";
    if (extended_kind(action.kind))
        output += "\nПлан: сохранить каждое исходное значение; изменить только перечисленные параметры. ВЫКЛ восстановит снимок.\n";
    if (action.persistent)
        output += "Сохранить рецепт в /var/lib/hnight/persistent; включить hnight-tweaks.service для повторения при загрузке. "
            "ВЫКЛ удаляет рецепт и восстанавливает значения текущей загрузки.\n";
    return output + "\nЭто предварительный просмотр; изменений нет.\n";
}

std::string Engine::apply(const Action& requested) {
    const auto action = configure_action(requested, requested.parameters);
    if (extended_kind(action.kind)) return apply_tweak(action, *this);
    root_check(require_root);
    if (action.kind == Kind::Manual) throw std::runtime_error("Это справочная запись; автоматического действия нет");
    Lock lock(state_dir);
    if (!action.conflict_group.empty()) {
        for (const auto& other : catalog())
            if (other.id != action.id && other.conflict_group == action.conflict_group && fs::exists(state_dir / (other.id + ".state")))
                throw std::runtime_error("Сначала откатите конфликтующий профиль: " + other.id);
    }
    const auto state = state_dir / (action.id + ".state");
    if (fs::exists(state) || fs::is_symlink(state)) throw std::runtime_error("Действие уже сохранено. Сначала undo " + action.id);
    Snapshot snapshot;
    const bool irqbalance = action.id == "enable-irqbalance";
    bool install_irqbalance = false;
    Command install_command;
    if (irqbalance && (fs::exists(irqbalance_file(*this)) || fs::is_symlink(irqbalance_file(*this))))
        throw std::runtime_error("Конфиг уже существует: " + irqbalance_file(*this).string());
    if (!action.units.empty()) {
        const auto units = inspect_units(action.units, runner);
        const std::set<std::string> supported{"enabled", "enabled-runtime", "disabled", "static", "indirect", "masked", "masked-runtime", "alias"};
        for (const auto& name : action.units) {
            const auto found = units.find(name);
            if (found == units.end() || found->second.load == "not-found") continue;
            const auto& unit = found->second;
            if (unit.load != "loaded" && unit.load != "masked") throw std::runtime_error("Unit не загружен: " + name);
            if (unit.active != "active" && unit.active != "inactive")
                throw std::runtime_error("Unit в переходном/ошибочном состоянии: " + name + "; дождитесь стабильного состояния");
            if (!supported.contains(unit.enabled)) throw std::runtime_error("Неподдерживаемый UnitFileState: " + name + " " + unit.enabled);
            if (action.kind == Kind::EnableUnits && unit.enabled.starts_with("masked")) throw std::runtime_error("Сначала вручную разберитесь с маской: " + name);
            snapshot.units[unit.id] = unit;
        }
        if (snapshot.units.empty()) {
            if (!irqbalance) throw std::runtime_error("Ни один unit действия не установлен");
            install_command = irqbalance_install_command(os_release);
            install_irqbalance = true;
            // Package installation may auto-start the daemon. Undo must leave a new service disabled/stopped.
            snapshot.units["irqbalance.service"] = {"irqbalance.service", "loaded", "inactive", "disabled",
                "/usr/lib/systemd/system/irqbalance.service", 0};
        }
    }
    if (irqbalance) {
        snapshot.irqbalance = true;
        if (!install_irqbalance) snapshot.irqbalance_config = irqbalance_profile(*this, action);
        safe_config_directory(irqbalance_file(*this).parent_path());
    }
    const auto persistent = sysctl_dir / ("99-zz-hnight-" + action.id + ".conf");
    if (!action.settings.empty()) {
        if (fs::exists(persistent) || fs::is_symlink(persistent)) throw std::runtime_error("Конфиг уже существует: " + persistent.string());
        if (action.id == "tcp-bbr") {
            const auto algorithms = checked(runner, {"sysctl", "-n", "net.ipv4.tcp_available_congestion_control"});
            std::istringstream list(algorithms);
            std::string name;
            bool supported = false;
            while (list >> name) if (name == "bbr") supported = true;
            if (!supported) throw std::runtime_error("BBR ещё не доступен в ядре; проверьте модуль tcp_bbr вручную");
        }
        for (const auto& [key, value] : action.settings) {
            (void)value;
            snapshot.settings[key] = sysctl_value(runner, key);
        }
        if (action.id == "vm-writeback-bounded") {
            snapshot.settings["vm.dirty_ratio"] = sysctl_value(runner, "vm.dirty_ratio");
            snapshot.settings["vm.dirty_background_ratio"] = sysctl_value(runner, "vm.dirty_background_ratio");
        }
        const auto reason = tweak_unavailable(action, *this);
        if (!reason.empty()) throw std::runtime_error(reason);
    }
    const auto effective = effective_sysctl(action, snapshot);
    write_new(state, encode(action, snapshot)); // Persist rollback data before the first mutation.
    bool created_config = false;
    try {
        if (install_irqbalance) {
            checked(runner, install_command);
            checked(runner, {"systemctl", "daemon-reload"});
            const auto installed = inspect_units({"irqbalance.service"}, runner);
            const auto found = installed.find("irqbalance.service");
            if (found == installed.end() || found->second.load != "loaded" || found->second.enabled.starts_with("masked"))
                throw std::runtime_error("После установки irqbalance.service не загружен или маскирован");
            snapshot.irqbalance_config = irqbalance_profile(*this, action);
            const auto pending_state = state_dir / (action.id + ".state.new");
            write_new(pending_state, encode(action, snapshot));
            fs::rename(pending_state, state);
        }
        if (irqbalance) {
            write_new(irqbalance_file(*this), snapshot.irqbalance_config);
            checked(runner, {"systemctl", "daemon-reload"});
            checked(runner, {"systemctl", "enable", "irqbalance.service"});
            checked(runner, {"systemctl", "restart", "irqbalance.service"});
            const auto current = inspect_units({"irqbalance.service"}, runner);
            const auto found = current.find("irqbalance.service");
            if (found == current.end() || found->second.active != "active" || found->second.enabled != "enabled")
                throw std::runtime_error("irqbalance не перешёл в active/enabled; проверьте условия unit и journalctl -u irqbalance");
        } else for (const auto& [name, unit] : snapshot.units) {
            if (action.kind == Kind::DisableUnits) {
                if (!unit.enabled.starts_with("masked")) checked(runner, {"systemctl", "disable", "--now", name});
                else checked(runner, {"systemctl", "stop", name});
                if (!local_unit(unit) && !unit.enabled.starts_with("masked")) checked(runner, {"systemctl", "mask", name});
            } else checked(runner, {"systemctl", "enable", "--now", name});
        }
        if (!action.settings.empty()) {
            fs::create_directories(sysctl_dir);
            write_new(persistent, sysctl_file(effective));
            created_config = true;
            for (const auto& [key, value] : effective.settings) checked(runner, {"sysctl", "-w", key + "=" + value});
        }
    } catch (const std::exception& failure) {
        const std::string original = failure.what();
        try {
            if (irqbalance) restore_irqbalance(snapshot, *this);
            else if (!snapshot.units.empty()) restore_units(snapshot, runner);
            restore_settings(snapshot, runner);
            if (created_config) fs::remove(persistent);
            fs::remove(state);
        } catch (const std::exception& rollback) {
            throw std::runtime_error(original + "\nОткат завершился ошибкой: " + rollback.what() +
                                     "\nСнимок сохранён: " + state.string() + "; выполните undo после устранения причины." +
                                     (install_irqbalance ? "\nУстановленные пакеты автоматически не удаляются." : ""));
        }
        throw std::runtime_error(original + "\nИсходное состояние восстановлено." +
                                 (install_irqbalance ? "\nУстановленные пакеты автоматически не удаляются." : ""));
    }
    return "Применено: " + action.id + "\nСнимок: " + state.string() +
        "\nОткат: sudo hnight undo " + action.id + " --apply\n" +
        (irqbalance ? std::string("irqbalance: постоянная балансировка; ") + parameter_report(action) +
            "штатный учёт NUMA/CPU isolation и пользовательские ограничения сохранены.\n" +
            (install_irqbalance ? "Пакет irqbalance установлен; откат не удаляет пакеты.\n" : "") : "");
}

std::string Engine::undo(const Action& requested) {
    const auto action = saved_action(requested, *this);
    if (extended_kind(action.kind)) return undo_tweak(action, *this);
    root_check(require_root);
    Lock lock(state_dir);
    const auto state = state_dir / (action.id + ".state");
    struct stat status{};
    if (lstat(state.c_str(), &status) != 0 || !S_ISREG(status.st_mode) || status.st_uid != geteuid() || (status.st_mode & 0022) != 0)
        throw std::runtime_error("Нет безопасного снимка для " + action.id);
    const auto snapshot = decode(action, read_text(state));
    if (snapshot.irqbalance) {
        restore_irqbalance(snapshot, *this);
        fs::remove(state);
        return "Профиль hnight для irqbalance удалён; исходные настройки запуска и состояние службы восстановлены. "
            "Пакет irqbalance оставлен установленным.\n";
    }
    const auto persistent = sysctl_dir / ("99-zz-hnight-" + action.id + ".conf");
    if (!snapshot.settings.empty()) {
        if (fs::exists(persistent) && read_text(persistent) != sysctl_file(effective_sysctl(action, snapshot)))
            throw std::runtime_error("Конфиг изменён после применения; сначала проверьте вручную: " + persistent.string());
        if (fs::is_symlink(persistent)) throw std::runtime_error("Конфиг заменён симлинком; требуется ручная проверка");
        restore_settings(snapshot, runner);
        if (fs::exists(persistent)) fs::remove(persistent);
    }
    if (!snapshot.units.empty()) restore_units(snapshot, runner);
    fs::remove(state);
    return "Исходное состояние восстановлено: " + action.id +
        "\nОткат возвращает настройки и состояния служб; завершённые сеансы/задачи автоматически не восстанавливаются.\n";
}
} // namespace hnight
