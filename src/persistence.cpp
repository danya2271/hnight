#include "hnight/core.hpp"

#include <fcntl.h>
#include <fnmatch.h>
#include <iomanip>
#include <sstream>
#include <stdexcept>
#include <sys/stat.h>
#include <unistd.h>

namespace hnight {
namespace {
void safe_directory(const fs::path& path, bool create = false) {
    fs::path current;
    for (const auto& part : path) {
        current /= part;
        if (fs::is_symlink(current)) throw std::runtime_error("Каталог профилей заменён ссылкой: " + current.string());
    }
    if (create && fs::create_directories(path)) fs::permissions(path, fs::perms::owner_all);
    if (!fs::exists(path)) return;
    struct stat info{};
    if (lstat(path.c_str(), &info) != 0 || !S_ISDIR(info.st_mode) ||
        info.st_uid != geteuid() || (info.st_mode & 0022))
        throw std::runtime_error("Небезопасный каталог профилей: " + path.string());
}
void safe_file(const fs::path& path) {
    struct stat info{};
    if (lstat(path.c_str(), &info) != 0 || !S_ISREG(info.st_mode) ||
        info.st_uid != geteuid() || (info.st_mode & 0022))
        throw std::runtime_error("Небезопасный файл: " + path.string());
}
Action read_recipe(const fs::path& path) {
    safe_file(path);
    std::istringstream input(read_text(path));
    std::string format, id, type, name, value;
    input >> format >> std::quoted(id);
    if (format != "hnight-persistent-1" || path.filename() != id + ".conf")
        throw std::runtime_error("Неверный постоянный профиль: " + path.string());
    auto action = find_action(id);
    if (action.kind != Kind::Sysfs) throw std::runtime_error("Постоянный профиль должен содержать аппаратное действие");
    std::map<std::string, std::string> parameters;
    bool end = false;
    while (input >> type) {
        if (type == "end") { end = true; break; }
        if (type != "parameter" || !(input >> std::quoted(name) >> std::quoted(value)) ||
            !parameters.emplace(name, value).second) throw std::runtime_error("Повреждён постоянный профиль: " + id);
    }
    input >> std::ws;
    if (!end || !input.eof()) throw std::runtime_error("Обрезанный постоянный профиль: " + id);
    action.persistent = true;
    return configure_action(action, parameters);
}
} // namespace

fs::path persistent_path(const Action& action, const Engine& engine) {
    return engine.state_dir / "persistent" / (action.id + ".conf");
}
void save_persistent(const Action& action, const Engine& engine) {
    const auto path = persistent_path(action, engine);
    safe_directory(path.parent_path(), true);
    std::ostringstream output;
    output << "hnight-persistent-1 " << std::quoted(action.id) << '\n';
    for (const auto& [name, value] : action.parameters) output << "parameter " << std::quoted(name) << ' ' << std::quoted(value) << '\n';
    output << "end\n";
    const auto data = output.str();
    const int fd = open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) throw std::runtime_error("Постоянный профиль уже существует или недоступен: " + path.string());
    const auto count = write(fd, data.data(), data.size());
    const bool ok = count >= 0 && static_cast<std::size_t>(count) == data.size() && fsync(fd) == 0;
    close(fd);
    if (!ok) { fs::remove(path); throw std::runtime_error("Ошибка записи постоянного профиля"); }
}
void check_persistent(const Action& action, const Engine& engine) {
    const auto path = persistent_path(action, engine);
    safe_directory(path.parent_path());
    if (fs::exists(path) || fs::is_symlink(path)) {
        const auto saved = read_recipe(path);
        if (saved.parameters != action.parameters)
            throw std::runtime_error("Постоянный профиль изменён извне: " + path.string());
    }
}
void remove_persistent(const Action& action, const Engine& engine) {
    check_persistent(action, engine);
    const auto path = persistent_path(action, engine);
    if (fs::exists(path)) fs::remove(path);
}

Action saved_action(const Action& action, const Engine& engine) {
    const auto path = engine.state_dir / (action.id + ".state");
    if (!fs::exists(path)) {
        const auto recipe = persistent_path(action, engine);
        if (fs::exists(recipe) || fs::is_symlink(recipe)) return read_recipe(recipe);
        return action;
    }
    safe_file(path);
    std::istringstream input(read_text(path));
    std::string format, id, key, old, desired;
    input >> format >> std::quoted(id);
    if (id != action.id) throw std::runtime_error("Неверное имя действия в снимке");
    if (format == "hnight-tweak-1") {
        int kind = -1;
        if (!(input >> kind >> std::quoted(old)) || kind != static_cast<int>(action.kind))
            throw std::runtime_error("Неверный тип снимка");
    } else if (format != "hnight-state-1") throw std::runtime_error("Неизвестный формат снимка");
    std::map<std::string, std::string> parameters;
    std::map<std::string, std::string> settings;
    bool end = false;
    while (input >> std::quoted(key)) {
        if (key == "end") { end = true; break; }
        if (format == "hnight-state-1" && key == "irqbalance") {
            if (action.id != "enable-irqbalance" || !(input >> std::quoted(old)))
                throw std::runtime_error("Неверный снимок irqbalance");
            continue;
        }
        if (!(input >> std::quoted(old) >> std::quoted(desired))) throw std::runtime_error("Обрезанный снимок");
        if (key == "parameter") {
            if (!parameters.emplace(old, desired).second) throw std::runtime_error("Повтор параметра");
        } else if (format == "hnight-tweak-1") {
            if (!settings.emplace(key, desired).second) throw std::runtime_error("Повтор настройки");
        } else if (key == "unit") {
            if (!(input >> std::quoted(old) >> std::quoted(desired))) throw std::runtime_error("Обрезанный снимок unit");
        } else if (key != "sysctl") throw std::runtime_error("Неизвестная запись снимка");
    }
    input >> std::ws;
    if (!end || !input.eof()) throw std::runtime_error("Обрезанный снимок");
    auto result = configure_action(action, parameters);
    if (format == "hnight-tweak-1") {
        if (settings.empty()) throw std::runtime_error("Пустой снимок аппаратной/desktop-настройки");
        for (const auto& [name, value] : settings) {
            bool allowed = false;
            if (action.kind == Kind::Sysfs) {
                const auto relative = fs::path(name).lexically_relative(engine.sysfs_root);
                if (relative.empty() || relative.is_absolute() || relative.string().starts_with(".."))
                    throw std::runtime_error("Снимок ссылается вне sysfs");
                for (const auto& [pattern, target] : result.settings) {
                    const auto mapped = (engine.sysfs_root / pattern.substr(5)).string();
                    if (value == target && fnmatch(mapped.c_str(), name.c_str(), FNM_PATHNAME) == 0) allowed = true;
                }
            } else allowed = result.settings.contains(name) && result.settings.at(name) == value;
            if (!allowed) throw std::runtime_error("Посторонняя настройка в снимке: " + name);
        }
    }
    result.persistent = fs::exists(persistent_path(action, engine));
    return result;
}

std::string persistent_report(const Engine& engine) {
    if (engine.require_root && geteuid() != 0) throw std::runtime_error("Для просмотра системных постоянных настроек нужен root");
    std::string output = "Постоянные аппаратные настройки:\n";
    std::size_t count = 0;
    const auto directory = engine.state_dir / "persistent";
    safe_directory(directory);
    if (fs::exists(directory)) for (const auto& entry : fs::directory_iterator(directory)) {
        if (entry.path().extension() != ".conf") continue;
        const auto action = read_recipe(entry.path());
        output += action.id + " — " + action.title + '\n' + parameter_report(action);
        ++count;
    }
    return output + (count ? "" : "Нет сохранённых настроек.\n");
}
Result restore_persistent(const Engine& engine) {
    if (engine.require_root && geteuid() != 0) throw std::runtime_error("Для восстановления аппаратных настроек нужен root");
    const auto directory = engine.state_dir / "persistent";
    safe_directory(directory);
    if (!fs::exists(directory)) return {0, "Нет постоянных аппаратных настроек.\n"};
    Result result;
    for (const auto& entry : fs::directory_iterator(directory)) {
        if (entry.path().extension() != ".conf") continue;
        try {
            const auto action = read_recipe(entry.path());
            auto replay = engine;
            replay.boot_replay = true;
            result.output += replay.apply(action);
        } catch (const std::exception& error) {
            result.code = 1;
            result.output += "Ошибка " + entry.path().filename().string() + ": " + error.what() + '\n';
        }
    }
    return result;
}
} // namespace hnight
