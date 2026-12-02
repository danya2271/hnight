#include "hnight/core.hpp"

#include <cctype>
#include <sstream>
#include <stdexcept>

namespace hnight {
namespace {
// systemd's quoted words are data, never shell commands.
std::vector<std::string> words(const std::string& text) {
    std::vector<std::string> result;
    std::string word;
    char quote = 0;
    bool started = false;
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (c == '\\') {
            if (++i == text.size()) throw std::runtime_error("Обрезанное экранирование в настройках irqbalance");
            const char escaped = text[i];
            if (escaped == 'n') word += '\n';
            else if (escaped == 't') word += '\t';
            else if (escaped == 'r') word += '\r';
            else if (escaped == 's') word += ' ';
            else if (escaped == '\\' || escaped == '"' || escaped == '\'' || escaped == '$') word += escaped;
            else throw std::runtime_error("Неподдерживаемое экранирование в настройках irqbalance; проверьте unit вручную");
            started = true;
        } else if (quote) {
            if (c == quote) quote = 0;
            else word += c;
        } else if (c == '"' || c == '\'') { quote = c; started = true; }
        else if (std::isspace(static_cast<unsigned char>(c))) {
            if (started) { result.push_back(word); word.clear(); started = false; }
        } else { word += c; started = true; }
    }
    if (quote) throw std::runtime_error("Незакрытая кавычка в настройках irqbalance");
    if (started) result.push_back(word);
    return result;
}

void assignment(std::map<std::string, std::string>& env, const std::string& item) {
    const auto equal = item.find('=');
    if (equal != std::string::npos) env[item.substr(0, equal)] = item.substr(equal + 1);
}

void environment_file(std::map<std::string, std::string>& env, const fs::path& path, bool optional) {
    if (optional && !fs::exists(path)) return;
    std::istringstream input(read_text(path));
    std::string line, logical;
    while (std::getline(input, line)) {
        logical += line;
        std::size_t slashes = 0;
        for (auto i = logical.size(); i > 0 && logical[i - 1] == '\\'; --i) ++slashes;
        if (slashes % 2) { logical.pop_back(); continue; }
        const auto entry = trim(logical);
        logical.clear();
        if (entry.empty() || entry.front() == '#' || entry.front() == ';') continue;
        const auto equal = entry.find('=');
        if (equal == std::string::npos) continue;
        const auto key = trim(entry.substr(0, equal));
        if (key != "IRQBALANCE_ARGS") continue;
        const auto value = trim(entry.substr(equal + 1));
        // Preserve unquoted internal whitespace; remove only the outer quoting.
        if (!value.empty() && (value.front() == '"' || value.front() == '\'')) {
            const auto parsed = words(value);
            if (parsed.size() != 1) throw std::runtime_error("Не удалось прочитать IRQBALANCE_ARGS в " + path.string());
            env[key] = parsed.front();
        } else env[key] = value;
    }
    if (!logical.empty()) throw std::runtime_error("Обрезанный environment-файл irqbalance: " + path.string());
}

std::string systemd_word(const std::string& word) {
    std::string result = "\"";
    for (const unsigned char c : word) {
        if (c < 32 || c == 127) throw std::runtime_error("Управляющий символ в аргументах irqbalance");
        if (c == '\\' || c == '"') result += '\\';
        if (c == '%') result += '%'; // Do not interpret systemd specifiers.
        result += static_cast<char>(c);
    }
    return result + '"';
}
} // namespace

Command irqbalance_install_command(const fs::path& os_release) {
    const auto family = distribution_family(os_release);
    if (family == "arch") return {"pacman", "-S", "--needed", "--noconfirm", "irqbalance"};
    if (family == "debian")
        return {"env", "DEBIAN_FRONTEND=noninteractive", "apt-get", "-y", "--no-install-recommends",
                "-o", "Dpkg::Options::=--force-confold", "install", "irqbalance"};
    throw std::runtime_error("Автоустановка irqbalance поддерживается на Arch и Debian/Ubuntu/Mint. Установите пакет вручную.");
}

std::string irqbalance_profile(const Engine& engine, const Action& action) {
    const auto queried = engine.runner({"systemctl", "show", "--no-pager",
        "--property=ExecStart,Environment,EnvironmentFiles,UnsetEnvironment", "irqbalance.service"});
    if (queried.code != 0) throw std::runtime_error("Не удалось прочитать настройки irqbalance: " + queried.output);
    std::map<std::string, std::string> properties, env;
    std::istringstream input(queried.output);
    std::string line;
    while (std::getline(input, line)) {
        const auto equal = line.find('=');
        if (equal != std::string::npos) properties[line.substr(0, equal)] = line.substr(equal + 1);
    }
    for (const auto& item : words(properties["Environment"])) assignment(env, item);
    // systemctl show serializes files as: /absolute/path (ignore_errors=yes).
    const auto files = properties["EnvironmentFiles"];
    std::size_t offset = 0;
    while (offset < files.size()) {
        const auto marker = files.find(" (ignore_errors=", offset);
        const auto end = files.find(')', marker == std::string::npos ? offset : marker);
        if (marker == std::string::npos || end == std::string::npos)
            throw std::runtime_error("Неизвестный формат EnvironmentFiles irqbalance");
        const auto path = trim(files.substr(offset, marker - offset));
        if (!fs::path(path).is_absolute() || path.find_first_of("\\%*?[]") != std::string::npos)
            throw std::runtime_error("Нестандартный путь EnvironmentFiles irqbalance: " + path);
        const auto flag = files.substr(marker, end - marker);
        if (flag != " (ignore_errors=yes" && flag != " (ignore_errors=no")
            throw std::runtime_error("Неизвестный формат EnvironmentFiles irqbalance");
        environment_file(env, path, flag == " (ignore_errors=yes");
        offset = end + 1;
        while (offset < files.size() && files[offset] == ' ') ++offset;
    }
    // ExecStart variable expansion precedes UnsetEnvironment in systemd.
    const auto exec = properties["ExecStart"];
    const auto start = exec.find("argv[]=");
    const auto end = exec.find(" ;", start);
    if (start == std::string::npos || end == std::string::npos || exec.find("argv[]=", start + 1) != std::string::npos)
        throw std::runtime_error("Нестандартный ExecStart irqbalance; проверьте unit вручную");
    const auto original = words(exec.substr(start + 7, end - start - 7));
    if (original.empty() || (original.front() != "/usr/bin/irqbalance" && original.front() != "/usr/sbin/irqbalance"))
        throw std::runtime_error("Нестандартная команда запуска irqbalance; проверьте unit вручную");
    std::vector<std::string> args;
    for (std::size_t i = 1; i < original.size(); ++i) {
        if (original[i] == "$IRQBALANCE_ARGS" || original[i] == "${IRQBALANCE_ARGS}") {
            const auto expanded = words(env["IRQBALANCE_ARGS"]);
            args.insert(args.end(), expanded.begin(), expanded.end());
        } else {
            if (original[i].find('$') != std::string::npos)
                throw std::runtime_error("Неподдерживаемая переменная в ExecStart irqbalance");
            args.push_back(original[i]);
        }
    }
    std::vector<std::string> preserved;
    for (std::size_t i = 0; i < args.size(); ++i) {
        const auto& arg = args[i];
        if (arg == "--oneshot" || arg == "-o" || arg == "--debug" || arg == "-d") continue;
        if (arg == "--interval" || arg == "-t" || arg == "--migrateval" || arg == "-e") {
            if (++i == args.size()) throw std::runtime_error("Пропущено значение аргумента irqbalance");
            if (args[i].empty() || args[i].find_first_not_of("0123456789") != std::string::npos)
                throw std::runtime_error("Неверное числовое значение irqbalance: " + arg + " " + args[i]);
            continue;
        }
        if (arg.starts_with("--interval=") || arg.starts_with("--migrateval=") ||
            (arg.starts_with("-t") && !arg.starts_with("--")) ||
            (arg.starts_with("-e") && !arg.starts_with("--"))) continue;
        if (arg == "--foreground" || arg == "-f" || arg == "--journal" || arg == "-j") {
            preserved.push_back(arg);
            continue;
        }
        // Accept only complete options: getopt_long accepts "--one" as "--oneshot".
        bool recognized = false;
        for (const auto& [long_name, short_name] : std::vector<std::pair<std::string, std::string>>{
                 {"--banirq", "-i"}, {"--banmod", "-m"}, {"--deepestcache", "-c"},
                 {"--policyscript", "-l"}, {"--powerthresh", "-p"}, {"--pid", "-s"}}) {
            if (arg == long_name || arg == short_name) {
                preserved.push_back(arg);
                if (++i == args.size()) throw std::runtime_error("Пропущено значение аргумента irqbalance: " + arg);
                preserved.push_back(args[i]);
                recognized = true;
                break;
            }
            if (arg.starts_with(long_name + "=") || (arg.starts_with(short_name) && !arg.starts_with("--"))) {
                preserved.push_back(arg);
                recognized = true;
                break;
            }
        }
        if (!recognized) throw std::runtime_error("Нестандартная/сокращённая опция irqbalance; используйте полную форму: " + arg);
    }
    std::string result = "# Managed by hnight: enable-irqbalance\n[Service]\n"
        "Type=exec\nRemainAfterExit=no\n"
        "UnsetEnvironment=IRQBALANCE_ONESHOT IRQBALANCE_DEBUG IRQBALANCE_BANNED_CPUS= IRQBALANCE_BANNED_CPULIST=\n"
        "ExecStart=\nExecStart=:";
    result += original.front();
    for (const auto& arg : preserved) result += " " + systemd_word(arg);
    auto value = [&](const std::string& name, const std::string& fallback) {
        const auto found = action.parameters.find(name);
        return found == action.parameters.end() ? fallback : found->second;
    };
    return result + " --foreground --interval=" + value("interval", "10") + " --migrateval=" + value("migrate", "4") + "\n";
}
} // namespace hnight
