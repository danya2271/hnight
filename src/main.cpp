#include "hnight/core.hpp"

#include <iostream>
#include <stdexcept>
#include <unistd.h>

namespace {
void help() {
    std::cout <<
        "hnight " HNIGHT_VERSION " — Arch Linux system optimizer (C++ / FTXUI, static)\n\n"
        "Usage:\n"
        "  hnight [tui] [--config PATH]\n"
        "  hnight audit                     Read-only host and service inspection\n"
        "  hnight list                      Actions and four impact levels\n"
        "  hnight show ID | plan ID          Description and live preview\n"
        "  hnight apply ID [--apply]         Preview; --apply changes the system\n"
        "  hnight undo ID [--apply]          Restore saved configuration/service state\n"
        "  hnight profiles | profile ID     List workload profiles / preview their actions\n"
        "  hnight persistent                Show hardware settings reapplied at boot\n"
        "  hnight restore-tweaks --apply    Reapply saved hardware settings (boot service)\n"
        "  hnight clean [--system|--user] [--days N] [--keep N] [--apply]\n"
        "  hnight service status|enable|disable [--apply]\n"
        "  hnight --version | --help\n\n"
        "Options:\n"
        "  --config PATH    Strict key=value configuration (explicit file must exist)\n"
        "  --dry-run        Explicit preview, incompatible with --apply\n"
        "  --set KEY=VALUE   Override a tunable parameter (repeatable)\n"
        "  --persistent     Reapply this sysfs action at boot; default is runtime only\n"
        "  --days N         Age in days: 1..3650, default 7\n"
        "  --keep N         Pacman package versions to keep: 1..100, default 3\n\n"
        "Mutations require --apply or a TUI confirmation. Run system changes as root.\n"
        "Desktop changes require the owning session, without sudo.\n"
        "User cache cleanup must be run without sudo. Cache deletion has no undo.\n";
}

std::string service(const std::string& operation, bool apply) {
    using namespace hnight;
    if (operation == "status") {
        const auto result = run_command({"systemctl", "show", "--no-pager",
            "--property=Id,LoadState,ActiveState,UnitFileState", "hnight.service", "hnight-clean.timer"});
        if (result.code != 0) throw std::runtime_error(result.output);
        return result.output;
    }
    Command command;
    if (operation == "enable") command = {"systemctl", "enable", "--now", "hnight.service"};
    else if (operation == "disable") command = {"systemctl", "disable", "--now", "hnight-clean.timer", "hnight.service"};
    else throw std::runtime_error("service: ожидается status, enable или disable");
    std::string output = command_text(command) + "\n";
    if (operation == "enable")
        output += "Очистка сейчас и при загрузке, настройки /etc/hnight/hnight.conf. Удаление старого кеша необратимо.\n";
    if (!apply) return output + "Предварительный просмотр; для выполнения добавьте --apply.\n";
    if (geteuid() != 0) throw std::runtime_error("Для управления службой нужны права root");
    if (operation == "enable") (void)load_config("/etc/hnight/hnight.conf", true);
    const auto result = run_command(command);
    if (result.code != 0) throw std::runtime_error(output + result.output);
    return output + result.output;
}
} // namespace

int main(int argc, char** argv) {
    using namespace hnight;
    try {
        std::vector<std::string> positional;
        bool apply = false, dry = false, system = geteuid() == 0, scope_seen = false, explicit_config = false;
        bool persistent = false;
        std::map<std::string, std::string> parameters;
        int days = 0, keep = 0;
        fs::path config_path = default_config_path();
        for (int i = 1; i < argc; ++i) {
            const std::string arg = argv[i];
            auto next = [&]() -> std::string {
                if (++i >= argc) throw std::runtime_error("Не хватает значения для " + arg);
                return argv[i];
            };
            if (arg == "--help" || arg == "-h") { help(); return 0; }
            if (arg == "--version" || arg == "-v") { std::cout << "hnight " HNIGHT_VERSION "\n"; return 0; }
            if (arg == "--apply") apply = true;
            else if (arg == "--persistent") persistent = true;
            else if (arg == "--set") {
                const auto setting = next();
                const auto equal = setting.find('=');
                if (equal == std::string::npos || !parameters.emplace(setting.substr(0, equal), setting.substr(equal + 1)).second)
                    throw std::runtime_error("--set: ожидается уникальный KEY=VALUE");
            }
            else if (arg == "--dry-run") dry = true;
            else if (arg == "--config") { config_path = next(); explicit_config = true; }
            else if (arg == "--days") days = parse_number(next(), 1, 3650, "days");
            else if (arg == "--keep") keep = parse_number(next(), 1, 100, "keep");
            else if (arg == "--system" || arg == "--user") {
                if (scope_seen) throw std::runtime_error("Укажите только один scope: --system или --user");
                scope_seen = true;
                system = arg == "--system";
            } else if (arg.starts_with('-')) throw std::runtime_error("Неизвестная опция: " + arg);
            else positional.push_back(arg);
        }
        if (apply && dry) throw std::runtime_error("--apply и --dry-run несовместимы");
        const std::string command = positional.empty() ? "tui" : positional[0];
        const std::size_t expected = command == "show" || command == "plan" || command == "apply" ||
            command == "undo" || command == "service" || command == "profile" ? 2 : positional.empty() ? 0 : 1;
        if (positional.size() != expected) throw std::runtime_error("Неверное число аргументов; см. hnight --help");
        if ((days || keep || scope_seen) && command != "clean") throw std::runtime_error("--days/--keep/--system/--user применимы только к clean");
        if (explicit_config && command != "clean" && command != "tui")
            throw std::runtime_error("--config применим только к clean и tui; служба всегда читает /etc/hnight/hnight.conf");
        if ((persistent || !parameters.empty()) && command != "apply" && command != "plan" && command != "show")
            throw std::runtime_error("--set/--persistent применимы только к apply/plan/show");
        if (apply && command != "clean" && command != "apply" && command != "undo" && command != "service" && command != "restore-tweaks")
            throw std::runtime_error("--apply неприменим к этой команде");
        if (command == "persistent") { std::cout << persistent_report(Engine{}); return 0; }
        if (command == "restore-tweaks") {
            if (!apply) { std::cout << persistent_report(Engine{}) << "Предварительный просмотр; добавьте --apply.\n"; return 0; }
            const auto result = restore_persistent(Engine{});
            std::cout << result.output;
            return result.code;
        }
        if (command == "profiles") {
            for (const auto& profile : profiles()) std::cout << profile.id << " — " << profile.title << '\n' << profile.description << '\n';
            return 0;
        }
        if (command == "profile") {
            const auto& profile = find_profile(positional[1]);
            std::cout << profile.title << '\n' << profile.description << "\nПрофиль — редактируемая подборка; примените его в TUI (p).\n";
            for (const auto& id : profile.actions) {
                const auto& action = find_action(id);
                std::cout << '\n' << describe(action);
                try { std::cout << availability(action, run_command); }
                catch (const std::exception& error) { std::cout << "Недоступно: " << error.what() << '\n'; }
            }
            return 0;
        }
        if (command == "list") {
            std::cout << "ID | Категория | Производительность | ОЗУ | Диск | UX | Действие\n";
            for (const auto& category : action_categories())
                for (const auto& action : catalog())
                    if (action.category == category)
                        std::cout << action.id << " | " << action.category << " | " << action.performance.level << " | " << action.ram.level
                            << " | " << action.disk.level << " | " << action.ux.level << " | " << action.title << '\n';
            return 0;
        }
        if (command == "audit") {
            std::cout << host_report(inspect_host()) << "\nСлужбы из каталога:\n";
            std::vector<std::string> names;
            for (const auto& action : catalog()) if (!action.user_scope) names.insert(names.end(), action.units.begin(), action.units.end());
            const auto units = inspect_units(names, run_command);
            for (const auto& [name, unit] : units) {
                if (name != unit.id || unit.load == "not-found") continue;
                std::cout << name << ": " << unit.active << ", " << unit.enabled;
                if (unit.memory) std::cout << ", RAM cgroup " << format_bytes(unit.memory);
                std::cout << '\n';
            }
            return 0;
        }
        if (command == "show" || command == "plan" || command == "apply" || command == "undo") {
            auto action = find_action(positional[1]);
            action.persistent = persistent;
            action = configure_action(action, parameters);
            if (command == "undo") {
                if (apply) std::cout << engine_for(action).undo(action);
                else std::cout << "План отката: " << action.id << "\nСнимок " << engine_for(action).state_dir.string() << '/' << action.id
                    << ".state; восстановление прежних значений и состояний units.\nДля выполнения добавьте --apply.\n";
            } else if (command == "apply" && apply) std::cout << engine_for(action).apply(action);
            else std::cout << plan_action(action, run_command);
            return 0;
        }
        if (command == "service") { std::cout << service(positional[1], apply); return 0; }
        if (command != "clean" && command != "tui") throw std::runtime_error("Неизвестная команда: " + command);
        auto config = load_config(config_path, explicit_config);
        if (days) config.days = days;
        if (keep) config.keep_versions = keep;
        if (command == "clean") {
            const auto result = clean(config, system, apply);
            std::cout << result.text;
            return result.ok ? 0 : 1;
        }
        if (!isatty(STDIN_FILENO) || !isatty(STDOUT_FILENO))
            throw std::runtime_error("TUI требует терминал. Используйте hnight audit, list или --help");
        return tui(config, config_path);
    } catch (const std::exception& error) {
        std::cerr << "hnight: " << error.what() << '\n';
        return 1;
    }
}
