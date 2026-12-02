#include "hnight/core.hpp"

#include <algorithm>
#include <chrono>
#include <fcntl.h>
#include <fstream>
#include <iostream>
#include <set>
#include <sstream>
#include <stdexcept>
#include <sys/file.h>
#include <unistd.h>

using namespace hnight;
namespace {
int assertions = 0;
void expect(bool condition, const std::string& message) {
    ++assertions;
    if (!condition) throw std::runtime_error(message);
}
template<class F> void rejects(F operation, const std::string& message) {
    bool rejected = false;
    try { operation(); } catch (const std::exception&) { rejected = true; }
    expect(rejected, message);
}
struct Temp {
    fs::path path;
    Temp() {
        std::string pattern = "/tmp/hnight-tests.XXXXXX";
        const auto* created = mkdtemp(pattern.data());
        if (!created) throw std::runtime_error("mkdtemp failed");
        path = created;
    }
    ~Temp() { std::error_code ignored; fs::remove_all(path, ignored); }
};
void put(const fs::path& path, const std::string& value, bool old = false) {
    fs::create_directories(path.parent_path());
    std::ofstream(path) << value;
    if (old) fs::last_write_time(path, fs::file_time_type::clock::now() - std::chrono::hours(24 * 10));
}

struct FakeSystem {
    std::map<std::string, Unit> units;
    std::map<std::string, std::string> settings{{"net.ipv4.tcp_mtu_probing", "0"}};
    std::vector<Command> calls;
    std::string fail_once;
    bool fail_rollback = false;
    std::string irqbalance_properties =
        "ExecStart={ path=/usr/bin/irqbalance ; argv[]=/usr/bin/irqbalance --foreground $IRQBALANCE_ARGS ; ignore_errors=no ; }\n"
        "Environment=\nUnsetEnvironment=\n";
    Result operator()(const Command& command) {
        calls.push_back(command);
        const auto text = command_text(command);
        if (!fail_once.empty() && text.find(fail_once) != std::string::npos) {
            fail_once.clear();
            return {1, "injected failure"};
        }
        if (fail_rollback && command[0] == "systemctl" && command[1] == "unmask") return {1, "rollback failure"};
        if (command[0] == "sysctl") {
            if (command[1] == "-n") {
                if (command[2] == "net.ipv4.tcp_available_congestion_control") return {0, "reno cubic bbr\n"};
                if (!settings.contains(command[2])) return {1, "missing key"};
                return {0, settings.at(command[2]) + "\n"};
            }
            if (command[1] == "-w") {
                const auto equal = command[2].find('=');
                settings[command[2].substr(0, equal)] = command[2].substr(equal + 1);
                return {};
            }
        }
        if (command[0] != "systemctl") throw std::runtime_error("Unexpected command: " + text);
        if (command[1] == "daemon-reload") return {};
        if (command[1] == "show") {
            if (command[3].find("ExecStart,Environment") != std::string::npos)
                return {0, irqbalance_properties};
            std::ostringstream output;
            for (std::size_t i = 2; i < command.size(); ++i) {
                const auto& name = command[i];
                if (name.starts_with('-')) continue;
                if (!units.contains(name)) {
                    output << "Id=" << name << "\nNames=" << name << "\nLoadState=not-found\nActiveState=inactive\n\n";
                    continue;
                }
                const auto& unit = units.at(name);
                output << "Id=" << unit.id << "\nNames=" << name << ' ' << unit.id << "\nLoadState=" << unit.load
                       << "\nActiveState=" << unit.active << "\nUnitFileState=" << unit.enabled
                       << "\nFragmentPath=" << unit.fragment << "\nMemoryCurrent=" << unit.memory
                       << "\nTriggeredBy=" << unit.triggered_by << "\nTriggers=" << unit.triggers
                       << "\nRequiredBy=" << unit.required_by << "\nWantedBy=" << unit.wanted_by
                       << "\nPartOf=" << unit.part_of << "\n\n";
            }
            return {0, output.str()};
        }
        const bool now = std::find(command.begin(), command.end(), "--now") != command.end();
        const bool runtime = std::find(command.begin(), command.end(), "--runtime") != command.end();
        for (std::size_t i = 2; i < command.size(); ++i) {
            const auto& name = command[i];
            if (name.starts_with('-')) continue;
            auto& unit = units.at(name);
            if (command[1] == "disable") { unit.enabled = "disabled"; if (now) unit.active = "inactive"; }
            else if (command[1] == "enable") { unit.enabled = runtime ? "enabled-runtime" : "enabled"; if (now) unit.active = "active"; }
            else if (command[1] == "mask") unit.enabled = runtime ? "masked-runtime" : "masked";
            else if (command[1] == "unmask") { if (unit.enabled.starts_with("masked")) unit.enabled = "disabled"; }
            else if (command[1] == "stop") unit.active = "inactive";
            else if (command[1] == "start" || command[1] == "restart") unit.active = "active";
            else throw std::runtime_error("Unexpected operation: " + text);
        }
        return {};
    }
};
Unit unit(const std::string& name, const std::string& enabled, const std::string& active, bool local = false) {
    return {name, "loaded", active, enabled,
        std::string(local ? "/etc/systemd/system/" : "/usr/lib/systemd/system/") + name, 1024};
}

void configuration() {
    const auto defaults = parse_config("");
    expect(defaults.days == 7 && defaults.keep_versions == 3 && defaults.pacman, "Safe defaults");
    const auto parsed = parse_config("# comment\ndays = 14\nkeep_versions=2\njournal=true # opt-in\n");
    expect(parsed.days == 14 && parsed.keep_versions == 2 && parsed.journal, "Config values and comments");
    expect(parse_config(serialize_config(parsed)).days == 14, "Config round trip");
    for (const std::string value : {"days=0", "days=-1", "days=3651", "days=7x", "days=", "days=99999999999999999",
                                  "keep_versions=0", "journal=yes", "unknown=true", "days=7\ndays=8", "days 7"})
        rejects([&] { (void)parse_config(value); }, "Reject invalid config: " + value);
    Temp temp;
    save_config(temp.path / "nested/config", parsed);
    expect(load_config(temp.path / "nested/config", true).journal, "Atomic save and load");
    rejects([&] { (void)load_config(temp.path / "missing", true); }, "Explicit missing config");
    expect(load_config(temp.path / "missing", false).days == 7, "Optional config default");
}

void cleanup() {
    Temp temp;
    const auto cache = temp.path / "cache";
    put(cache / "old", "old contents", true);
    put(cache / "nested/old", "nested", true);
    put(cache / "fresh", "fresh contents");
    put(cache / "download.part", "partial", true);
    put(cache / "job.lock", "lock", true);
    put(temp.path / "outside/keep", "outside", true);
    fs::create_symlink(temp.path / "outside/keep", cache / "file-link");
    fs::create_directory_symlink(temp.path / "outside", cache / "directory-link");
    put(cache / "hard", "hardlink", true);
    fs::create_hard_link(cache / "hard", temp.path / "outside/hard");
    put(cache / "locked", "in use", true);
    const int held = open((cache / "locked").c_str(), O_RDONLY);
    expect(held >= 0 && flock(held, LOCK_EX | LOCK_NB) == 0, "Acquire simulated application lock");
    const auto preview = clean_tree(cache, 7, false);
    expect(preview.errors.empty() && preview.files == 2 && preview.bytes == 18, "Age-based preview selects only old unlinked files");
    expect(fs::exists(cache / "old"), "Preview does not delete");
    const auto result = clean_tree(cache, 7, true);
    expect(result.errors.empty() && result.files == 2, "Apply removes selected files");
    expect(!fs::exists(cache / "old") && !fs::exists(cache / "nested/old"), "Old files removed");
    for (const auto& name : {"fresh", "download.part", "job.lock", "hard", "locked"})
        expect(fs::exists(cache / name), "Preserve fresh/locked/hardlinked/partial: " + std::string(name));
    expect(fs::exists(temp.path / "outside/keep") && fs::is_symlink(cache / "directory-link"), "No symlink traversal");
    expect(fs::exists(cache / "nested"), "Directories retained");
    expect(!clean_tree(cache / "directory-link", 7, true).errors.empty(), "Reject symlink cache root");
    fs::create_directory_symlink(cache, temp.path / "ancestor");
    expect(!clean_tree(temp.path / "ancestor/nested", 7, true).errors.empty(), "Reject symlink ancestor");
    close(held);
    rejects([&] { (void)clean_tree("/", 7, true); }, "Reject root directory");
    rejects([&] { (void)clean_tree(cache / "../cache", 7, true); }, "Reject parent traversal");
    rejects([&] { (void)clean_tree(cache, 0, true); }, "Reject zero age");
}

Engine engine(Temp& temp, FakeSystem& fake) {
    return {temp.path / "state", temp.path / "sysctl", [&](const Command& command) { return fake(command); }, false};
}

void sysctl_rollback() {
    Temp temp;
    FakeSystem fake;
    auto instance = engine(temp, fake);
    const auto action = find_action("tcp-mtu-probing");
    instance.apply(action);
    expect(fake.settings.at("net.ipv4.tcp_mtu_probing") == "1", "Apply desired sysctl");
    expect(fs::exists(instance.state_dir / "tcp-mtu-probing.state"), "Durable rollback data");
    rejects([&] { instance.apply(action); }, "Repeated apply cannot overwrite original snapshot");
    const auto conf = instance.sysctl_dir / "99-zz-hnight-tcp-mtu-probing.conf";
    const auto original_file = read_text(conf);
    put(conf, "external change");
    rejects([&] { instance.undo(action); }, "Undo refuses externally modified persistent config");
    expect(fake.settings.at("net.ipv4.tcp_mtu_probing") == "1", "Conflict leaves live settings intact");
    put(conf, original_file);
    instance.undo(action);
    expect(fake.settings.at("net.ipv4.tcp_mtu_probing") == "0", "Restore original sysctl");
    expect(!fs::exists(conf) && !fs::exists(instance.state_dir / "tcp-mtu-probing.state"), "Undo removes own files");

    instance.apply(action);
    const auto state = instance.state_dir / "tcp-mtu-probing.state";
    const auto valid_state = read_text(state);
    put(state, valid_state.substr(0, valid_state.size() - 4));
    rejects([&] { instance.undo(action); }, "Truncated snapshots must not cause partial restoration");
    expect(fake.settings.at("net.ipv4.tcp_mtu_probing") == "1", "Truncated snapshot leaves live settings intact");
    put(state, valid_state);
    instance.undo(action);

    fake.fail_once = "'net.ipv4.tcp_mtu_probing=1'";
    rejects([&] { instance.apply(action); }, "Injected sysctl failure is reported");
    expect(fake.settings.at("net.ipv4.tcp_mtu_probing") == "0", "Failed apply rolls back runtime value");
    expect(!fs::exists(conf) && !fs::exists(instance.state_dir / "tcp-mtu-probing.state"), "Successful automatic rollback removes files");
    put(conf, "foreign");
    rejects([&] { instance.apply(action); }, "Foreign persistent config is never overwritten");
    expect(read_text(conf) == "foreign", "Foreign config preserved");
}

void service_rollback() {
    Temp temp;
    FakeSystem fake;
    fake.units["cups.service"] = unit("cups.service", "enabled", "active");
    fake.units["cups.socket"] = unit("cups.socket", "enabled", "active");
    auto instance = engine(temp, fake);
    const auto action = find_action("disable-cups");
    instance.apply(action);
    for (const auto& [name, value] : fake.units)
        expect(value.enabled == "masked" && value.active == "inactive", "Service and socket disabled: " + name);
    instance.undo(action);
    for (const auto& [name, value] : fake.units)
        expect(value.enabled == "enabled" && value.active == "active", "Service and socket restored: " + name);

    fake.fail_once = "'mask' 'cups.socket'";
    rejects([&] { instance.apply(action); }, "Partial service failure reported");
    for (const auto& [name, value] : fake.units)
        expect(value.enabled == "enabled" && value.active == "active", "Partial failure rolls back: " + name);
    expect(!fs::exists(instance.state_dir / "disable-cups.state"), "Successful service rollback removes snapshot");

    fake.fail_once = "'mask' 'cups.socket'";
    fake.fail_rollback = true;
    rejects([&] { instance.apply(action); }, "Rollback failure reported");
    expect(fs::exists(instance.state_dir / "disable-cups.state"), "Failed rollback preserves snapshot for manual retry");
    fake.fail_rollback = false;
    instance.undo(action);

    fake.units["extreme-nic-tune.service"] = unit("extreme-nic-tune.service", "enabled", "inactive", true);
    instance.apply(find_action("disable-nic-tuning"));
    expect(fake.units.at("extreme-nic-tune.service").enabled == "disabled", "Local unit disabled without impossible mask");
    instance.undo(find_action("disable-nic-tuning"));
    expect(fake.units.at("extreme-nic-tune.service").enabled == "enabled", "Local unit enablement restored");
}

void irqbalance_configuration() {
    Temp temp;
    FakeSystem fake;
    auto instance = engine(temp, fake);
    instance.os_release = temp.path / "os-release";
    instance.systemd_dir = temp.path / "etc/systemd/system";
    put(instance.os_release, "ID=cachyos\nID_LIKE='arch'\n");
    const auto action = find_action("enable-irqbalance");
    const auto state = instance.state_dir / "enable-irqbalance.state";
    const auto config = instance.systemd_dir / "irqbalance.service.d/90-hnight.conf";
    int installs = 0;
    bool install_failure = false, install_missing_unit = false, blocked_restart = false;
    instance.runner = [&](const Command& command) -> Result {
        if (command[0] == "pacman" || command[0] == "env") {
            fake.calls.push_back(command);
            ++installs;
            if (install_failure) return {1, "package install failed"};
            if (!install_missing_unit)
                fake.units["irqbalance.service"] = unit("irqbalance.service", "enabled", "active");
            return {};
        }
        if (blocked_restart && command[0] == "systemctl" && command[1] == "restart") {
            fake.calls.push_back(command);
            fake.units.at("irqbalance.service").active = "inactive";
            return {};
        }
        return fake(command);
    };
    expect(irqbalance_install_command(instance.os_release) ==
        Command({"pacman", "-S", "--needed", "--noconfirm", "irqbalance"}), "Arch installs without partial-upgrade -Sy");
    const auto before = fake.calls.size();
    const auto plan = plan_action(action, instance.runner);
    expect(plan.find("interval=10") != std::string::npos && plan.find("migrateval=4") != std::string::npos,
        "Read-only plan explains the automatic profile");
    expect(installs == 0 && !fs::exists(state) && !fs::exists(config), "Plan never installs or writes configuration");
    expect(fake.calls.size() > before, "Read-only plan probes service availability");

    const auto applied = instance.apply(action);
    expect(installs == 1 && applied.find("установлен") != std::string::npos, "Missing irqbalance installed on apply");
    const auto profile = read_text(config);
    expect(profile.find("--interval=10 --migrateval=4") != std::string::npos, "Conservative balancing settings written");
    expect(profile.find("UnsetEnvironment=IRQBALANCE_ONESHOT IRQBALANCE_DEBUG") != std::string::npos,
        "Presence-based oneshot/debug variables explicitly unset");
    expect(profile.find("IRQBALANCE_BANNED_CPULIST=") != std::string::npos &&
        profile.find("Environment=IRQBALANCE_BANNED_CPULIST=") == std::string::npos,
        "Only empty CPU masks removed; automatic CPU isolation remains available");
    expect(fake.units.at("irqbalance.service").enabled == "enabled" &&
        fake.units.at("irqbalance.service").active == "active", "New daemon enabled and running");
    rejects([&] { instance.apply(action); }, "Repeated irqbalance apply preserves snapshot");
    expect(installs == 1, "Repeated apply never reinstalls package");
    put(config, "external edit");
    const auto calls_before_undo = fake.calls.size();
    rejects([&] { instance.undo(action); }, "Externally edited irqbalance drop-in prevents undo");
    expect(fake.calls.size() == calls_before_undo && fs::exists(state), "Conflict checked before any service mutation");
    put(config, profile);
    instance.undo(action);
    expect(!fs::exists(state) && !fs::exists(config), "Undo removes only managed profile and snapshot");
    expect(fake.units.at("irqbalance.service").enabled == "disabled" &&
        fake.units.at("irqbalance.service").active == "inactive", "Auto-start from package installation not retained on undo");
    expect(installs == 1 && fake.units.contains("irqbalance.service"), "Undo keeps installed package");

    const auto environment = temp.path / "irqbalance.env";
    const auto original_environment = "# original configuration\nIRQBALANCE_ONESHOT=\"no\"\n"
        "IRQBALANCE_BANNED_CPULIST=\"6-7\"\n"
        "IRQBALANCE_ARGS=\"--oneshot --debug --interval=1 --migrateval=1 --banirq=43 --banmod=vfio_pci --deepestcache=3\"\n";
    put(environment, original_environment);
    fake.irqbalance_properties += "EnvironmentFiles=" + environment.string() + " (ignore_errors=no)\n";
    fake.units["irqbalance.service"] = unit("irqbalance.service", "enabled-runtime", "active");
    fake.fail_once = "'restart' 'irqbalance.service'";
    rejects([&] { instance.apply(action); }, "Restart failure reported");
    expect(!fs::exists(config) && !fs::exists(state), "Failed existing-service apply rolls back managed files");
    expect(fake.units.at("irqbalance.service").enabled == "enabled-runtime" &&
        fake.units.at("irqbalance.service").active == "active", "Running daemon original state restored on failure");
    instance.apply(action);
    const auto tailored = read_text(config);
    expect(tailored.find("--banirq=43") != std::string::npos && tailored.find("--banmod=vfio_pci") != std::string::npos &&
        tailored.find("--deepestcache=3") != std::string::npos, "Manual IRQ bans and cache policy preserved");
    expect(tailored.find("--oneshot") == std::string::npos && tailored.find("--debug") == std::string::npos &&
        tailored.find("--interval=1 ") == std::string::npos && tailored.find("--migrateval=1 ") == std::string::npos,
        "Only managed runtime and migration arguments replaced");
    expect(read_text(environment) == original_environment, "Distribution configuration never rewritten");
    expect(installs == 1, "Existing service does not invoke package manager");
    instance.undo(action);
    expect(fake.units.at("irqbalance.service").enabled == "enabled-runtime" &&
        fake.units.at("irqbalance.service").active == "active", "Undo restarts previously running daemon with original config");
    const auto saved_properties = fake.irqbalance_properties;
    const auto optional = temp.path / "missing.env";
    fake.irqbalance_properties =
        "ExecStart={ path=/usr/sbin/irqbalance ; argv[]=/usr/sbin/irqbalance -o $IRQBALANCE_ARGS ; ignore_errors=no ; }\n"
        "Environment=\"IRQBALANCE_ARGS=-t 2 -e 2 -i43 --banmod vfio_pci --policyscript='/path/with space/policy'\"\n"
        "EnvironmentFiles=" + optional.string() + " (ignore_errors=yes)\nUnsetEnvironment=\n";
    const auto inline_profile = irqbalance_profile(instance);
    expect(inline_profile.find("-i43") != std::string::npos &&
        inline_profile.find("\"--banmod\" \"vfio_pci\"") != std::string::npos &&
        inline_profile.find("\"--policyscript=/path/with space/policy\"") != std::string::npos,
        "Inline environment, short bans, quoting and optional environment file parsed");
    expect(inline_profile.find("ExecStart=:/usr/sbin/irqbalance") != std::string::npos &&
        inline_profile.find("\"-o\"") == std::string::npos, "Debian executable retained and oneshot removed");
    fake.irqbalance_properties += "UnsetEnvironment=IRQBALANCE_ARGS\n";
    expect(irqbalance_profile(instance).find("-i43") != std::string::npos,
        "ExecStart expansion precedes UnsetEnvironment so manual bans are preserved");
    for (const auto* invalid : {"--one", "-od", "--", "--version", "--banirq", "--interval --banirq=43"}) {
        fake.irqbalance_properties =
            "ExecStart={ path=/usr/bin/irqbalance ; argv[]=/usr/bin/irqbalance $IRQBALANCE_ARGS ; ignore_errors=no ; }\n"
            "Environment=\"IRQBALANCE_ARGS=" + std::string(invalid) + "\"\n";
        rejects([&] { (void)irqbalance_profile(instance); }, "Ambiguous/invalid option rejected before any mutation");
    }
    fake.irqbalance_properties = saved_properties;
    if (fs::exists("/usr/bin/systemd-analyze")) {
        const auto verification = temp.path / "verify";
        put(verification / "irqbalance.service",
            "[Unit]\nDescription=Test irqbalance configuration\n[Service]\nExecStart=/usr/bin/true\n[Install]\nWantedBy=multi-user.target\n");
        auto verified = tailored;
        const auto executable = verified.find("/usr/bin/irqbalance");
        verified.replace(executable, std::string("/usr/bin/irqbalance").size(), "/usr/bin/true");
        put(verification / "irqbalance.service.d/90-hnight.conf", verified);
        const auto result = run_command({"systemd-analyze", "verify", (verification / "irqbalance.service").string()});
        expect(result.code == 0, "Generated irqbalance drop-in accepted by systemd: " + result.output);
    }

    fake.units["irqbalance.service"].enabled = "masked";
    const auto calls_before_masked = fake.calls.size();
    rejects([&] { instance.apply(action); }, "Masked service is not silently unmasked or reinstalled");
    expect(installs == 1 && fake.calls.size() == calls_before_masked + 1 && !fs::exists(state),
        "Masked preflight makes no changes");
    fake.units.clear();
    install_failure = true;
    std::string failure;
    try { instance.apply(action); } catch (const std::exception& error) { failure = error.what(); }
    expect(failure.find("package install failed") != std::string::npos && !fs::exists(config) && !fs::exists(state),
        "Failed install retains original error and leaves no applied marker");
    install_failure = false;
    install_missing_unit = true;
    rejects([&] { instance.apply(action); }, "Successful package command without service is rejected");
    expect(!fs::exists(state) && !fs::exists(config), "No false success when unit missing after installation");
    install_missing_unit = false;
    blocked_restart = true;
    rejects([&] { instance.apply(action); }, "Condition-skipped service is not reported as running");
    expect(fake.units.at("irqbalance.service").active == "inactive" && !fs::exists(state) && !fs::exists(config),
        "Skipped start rolled back to disabled new service");
    blocked_restart = false;
    fake.units.clear();
    put(instance.os_release, "ID=fedora\n");
    const auto before_unknown = installs;
    rejects([&] { instance.apply(action); }, "Unsupported distro receives manual-install guidance");
    expect(installs == before_unknown && !fs::exists(state), "Unknown distro does not invoke any package manager");
    put(instance.os_release, "ID=ubuntu\nID_LIKE=debian\n");
    const auto install = irqbalance_install_command(instance.os_release);
    expect(install == Command({"env", "DEBIAN_FRONTEND=noninteractive", "apt-get", "-y", "--no-install-recommends",
        "-o", "Dpkg::Options::=--force-confold", "install", "irqbalance"}), "Apt installs noninteractively and preserves conffiles");
    instance.apply(action);
    expect(fake.calls.end() != std::find(fake.calls.begin(), fake.calls.end(), install), "Ubuntu backend invoked on missing service");
    instance.undo(action);
    for (const auto* release : {"ID=debian\n", "ID=linuxmint\nID_LIKE='ubuntu debian'\n", "ID=derivative\nID_LIKE=ubuntu\n"}) {
        put(instance.os_release, release);
        expect(irqbalance_install_command(instance.os_release) == install, "Debian/Mint/Ubuntu derivative use apt backend");
    }
    instance.runner = [](const Command&) -> Result { return {1, "systemd bus unavailable"}; };
    rejects([&] { instance.apply(action); }, "Missing systemd bus prevents package installation");
    expect(!fs::exists(state), "Offline apply never writes applied marker");

    instance.runner = [&](const Command& command) -> Result { return fake(command); };
    fake.units["irqbalance.service"] = unit("irqbalance.service", "disabled", "inactive");
    fake.fail_once = "'restart' 'irqbalance.service'";
    fake.fail_rollback = true;
    rejects([&] { instance.apply(action); }, "Rollback failure surfaced");
    expect(fs::exists(state), "Rollback failure retains irqbalance snapshot");
    fake.fail_rollback = false;
    instance.undo(action);
    expect(!fs::exists(state) && fake.units.at("irqbalance.service").active == "inactive", "Undo can retry incomplete rollback");

    put(config, "foreign config");
    rejects([&] { instance.apply(action); }, "Preexisting drop-in is never overwritten");
    expect(read_text(config) == "foreign config" && !fs::exists(state), "Preexisting drop-in preserved");
    fs::remove(config);
    fs::remove_all(config.parent_path());
    fs::create_directories(temp.path / "outside");
    fs::create_directory_symlink(temp.path / "outside", config.parent_path());
    rejects([&] { instance.apply(action); }, "Symlinked drop-in directory rejected");
    expect(!fs::exists(temp.path / "outside/90-hnight.conf") && !fs::exists(state), "No writes through directory symlink");
}

void catalog_and_runner() {
    std::set<std::string> ids;
    const auto& categories = action_categories();
    expect(std::set<std::string>(categories.begin(), categories.end()).size() == categories.size(), "Unique category names");
    for (const auto& action : catalog()) {
        expect(ids.insert(action.id).second, "Unique action ID");
        expect(!action.source.empty() && !action.warning.empty(), "Action source and consequences");
        expect(std::find(categories.begin(), categories.end(), action.category) != categories.end(), "Every action has a selectable category: " + action.id);
        for (const auto& effect : {action.performance, action.ram, action.disk, action.ux})
            expect((effect.level == "low" || effect.level == "medium" || effect.level == "high") &&
                !effect.description.empty(), "Four explained impact levels");
    }
    for (const auto& category : categories)
        expect(std::any_of(catalog().begin(), catalog().end(), [&](const auto& action) { return action.category == category; }),
            "Every category has actions: " + category);
    expect(find_action("hypr-no-blur").category == "Hyprland" &&
        find_action("kde-no-blur").category == "KDE Plasma" &&
        find_action("gnome-no-animations").category == "GNOME", "Desktop environments have separate categories");
    expect(find_action("cpu-performance").category != find_action("usb-autosuspend").category, "CPU and power options are separated");
    expect(run_command({"hnight-command-does-not-exist"}).code == 127, "Missing external dependency has explicit error");
    const auto result = run_command({"printf", "%s", "$(echo unsafe);literal"});
    expect(result.code == 0 && result.output == "$(echo unsafe);literal", "Arguments bypass the shell");
    expect(run_command({"false"}).code == 1, "Child exit status propagated");
    const Runner offline = [](const Command&) -> Result { return {1, "systemd bus unavailable"}; };
    const auto offline_plan = plan_action(find_action("disable-ollama"), offline);
    expect(offline_plan.find("Отключение фонового Ollama") != std::string::npos &&
        offline_plan.find("systemd bus unavailable") != std::string::npos &&
        offline_plan.find("Недоступно:") != std::string::npos, "Offline plan keeps description and explains missing systemd");
}

void hardware_and_desktop_rollback() {
    Temp temp;
    FakeSystem fake;
    auto instance = engine(temp, fake);
    instance.sysfs_root = temp.path / "sys";
    const auto policy = instance.sysfs_root / "devices/system/cpu/cpufreq/policy0";
    put(policy / "scaling_governor", "schedutil\n");
    put(policy / "scaling_available_governors", "schedutil performance powersave\n");
    expect(tweak_unavailable(find_action("cpu-performance"), instance).empty(), "Supported CPU governor detected");
    instance.apply(find_action("cpu-performance"));
    expect(trim(read_text(policy / "scaling_governor")) == "performance", "CPU governor changed");
    rejects([&] { instance.apply(find_action("cpu-schedutil")); }, "Conflicting CPU profiles rejected");
    instance.undo(find_action("cpu-performance"));
    expect(trim(read_text(policy / "scaling_governor")) == "schedutil", "CPU governor restored");
    instance.apply(find_action("cpu-performance"));
    const auto snapshot_path = instance.state_dir / "cpu-performance.state";
    const auto complete = read_text(snapshot_path);
    put(snapshot_path, complete.substr(0, complete.size() - 4));
    rejects([&] { instance.undo(find_action("cpu-performance")); }, "Truncated hardware snapshot rejected");
    expect(trim(read_text(policy / "scaling_governor")) == "performance", "Corrupt snapshot never changes hardware");
    put(snapshot_path, complete);
    const auto boot = trim(read_text("/proc/sys/kernel/random/boot_id"));
    auto previous_boot = complete;
    previous_boot.replace(previous_boot.find(boot), boot.size(), "previous-boot");
    put(snapshot_path, previous_boot);
    instance.undo(find_action("cpu-performance"));
    expect(trim(read_text(policy / "scaling_governor")) == "performance", "Prior boot snapshot never writes into current boot");
    expect(!fs::exists(snapshot_path), "Prior boot runtime snapshot removed");
    put(policy / "scaling_governor", "schedutil\n");
    put(policy / "scaling_available_governors", "schedutil\n");
    rejects([&] { instance.apply(find_action("cpu-performance")); }, "Unsupported governor rejected before mutation");
    expect(!fs::exists(instance.state_dir / "cpu-performance.state"), "Unsupported tweak has no snapshot");
    expect(!tweak_unavailable(find_action("io-nvme-none"), instance).empty(), "Missing hardware hidden");

    std::map<std::string, std::string> desktop{{"enable-animations", "true"}, {"remember-recent-files", "true"}};
    std::string fail_key;
    instance.runner = [&](const Command& command) -> Result {
        if (command[0] != "gsettings") throw std::runtime_error("Unexpected desktop command");
        const auto& key = command.at(3);
        if (command[1] == "writable") return {0, "true"};
        if (command[1] == "get") return {0, desktop.at(key)};
        if (key == fail_key && command.at(4) == "false") { fail_key.clear(); return {1, "injected"}; }
        desktop[key] = command.at(4); return {};
    };
    const auto action = find_action("gnome-no-animations");
    instance.apply(action);
    expect(desktop["enable-animations"] == "false", "GNOME key applied");
    desktop["enable-animations"] = "'external'";
    rejects([&] { instance.undo(action); }, "External desktop edits prevent overwrite");
    desktop["enable-animations"] = "false";
    instance.undo(action);
    expect(desktop["enable-animations"] == "true", "Desktop original restored");
    auto composite = action;
    composite.id = "test-desktop-partial";
    composite.settings["org.gnome.desktop.privacy|remember-recent-files"] = "false";
    fail_key = "remember-recent-files";
    rejects([&] { instance.apply(composite); }, "Partial desktop failure reported");
    expect(desktop["enable-animations"] == "true" && desktop["remember-recent-files"] == "true", "Partial desktop mutation rolled back");
    expect(!fs::exists(instance.state_dir / "test-desktop-partial.state"), "Automatic desktop rollback removes snapshot");

    Command received;
    auto scoped = user_runner([&](const Command& command) -> Result { received = command; return {}; });
    scoped({"systemctl", "stop", "test.service"});
    expect(received == Command({"systemctl", "--user", "stop", "test.service"}), "User service scope propagated");
}

void batch_execution() {
    std::vector<BatchStep> steps{{"one"}, {"two"}, {"three"}};
    std::vector<std::string> executed;
    std::map<std::size_t, StepStatus> final;
    execute_batch(steps, [&](const std::string& id, bool) {
        executed.push_back(id);
        if (id == "two") throw std::runtime_error("step failure");
        return "done";
    }, [&](std::size_t index, const BatchStep& step) { final[index] = step.status; }, [] { return false; });
    expect(executed == std::vector<std::string>({"one", "two", "three"}), "Batch continues after a failed action");
    expect(final[0] == StepStatus::Done && final[1] == StepStatus::Failed && final[2] == StepStatus::Done, "Later success does not erase earlier failure");
    executed.clear();
    execute_batch(steps, [&](const std::string& id, bool) -> std::string {
        executed.push_back(id);
        if (id == "one") throw 42;
        if (id == "two") throw std::runtime_error("second error");
        return "done";
    }, [&](std::size_t index, const BatchStep& step) { final[index] = step.status; }, [] { return false; });
    expect(executed.size() == 3 && final[0] == StepStatus::Failed && final[1] == StepStatus::Failed &&
        final[2] == StepStatus::Done, "Batch continues after both unknown and standard exceptions");
    bool stop = false;
    executed.clear();
    execute_batch(steps, [&](const std::string& id, bool) { executed.push_back(id); stop = true; return "done"; },
        [&](std::size_t index, const BatchStep& step) { final[index] = step.status; }, [&] { return stop; });
    expect(executed.size() == 1 && final[1] == StepStatus::Skipped, "Stop request finishes current action then skips rest");
    stop = false;
    executed.clear();
    execute_batch(steps, [&](const std::string& id, bool) -> std::string {
        executed.push_back(id);
        stop = true;
        throw std::runtime_error("failure while stop was requested");
    }, [&](std::size_t index, const BatchStep& step) { final[index] = step.status; }, [&] { return stop; });
    expect(executed.size() == 1 && final[0] == StepStatus::Failed && final[1] == StepStatus::Skipped &&
        final[2] == StepStatus::Skipped, "Explicit user stop still takes priority after a failure");
}

void writeback_restore() {
    Temp temp;
    FakeSystem fake;
    fake.settings = {{"vm.dirty_background_bytes", "0"}, {"vm.dirty_background_ratio", "3"},
                     {"vm.dirty_bytes", "0"}, {"vm.dirty_ratio", "10"}};
    const auto original = fake.settings;
    auto instance = engine(temp, fake);
    instance.runner = [&](const Command& command) {
        auto result = fake(command);
        if (result.code == 0 && command[0] == "sysctl" && command[1] == "-w") {
            const auto equal = command[2].find('=');
            const auto key = command[2].substr(0, equal);
            const auto counterpart = key.ends_with("_bytes") ? key.substr(0, key.size() - 6) + "_ratio" :
                key.substr(0, key.size() - 6) + "_bytes";
            fake.settings[counterpart] = "0"; // Linux couples bytes/ratio writes.
        }
        return result;
    };
    instance.apply(find_action("vm-writeback-bounded"));
    expect(fake.settings["vm.dirty_bytes"] == "268435456" && fake.settings["vm.dirty_ratio"] == "0", "Writeback bytes applied");
    instance.undo(find_action("vm-writeback-bounded"));
    expect(fake.settings == original, "Writeback undo restores original ratio mode and values");
}

void resource_limits() {
    Temp temp;
    FakeSystem fake;
    fake.settings = {{"fs.inotify.max_user_watches", "1048576"}, {"fs.inotify.max_user_instances", "128"},
                     {"fs.aio-max-nr", "2097152"}};
    const auto original = fake.settings;
    auto instance = engine(temp, fake);
    const auto action = find_action("fs-inotify-ide");
    const auto plan = plan_action(action, instance.runner);
    expect(plan.find("fs.inotify.max_user_watches: 1048576 -> 1048576") != std::string::npos,
        "Preview retains larger existing limits");
    instance.apply(action);
    expect(fake.settings.at("fs.inotify.max_user_watches") == "1048576", "inotify never lowers higher watch limits");
    expect(fake.settings.at("fs.inotify.max_user_instances") == "1024", "inotify raises insufficient instance limits");
    const auto config = instance.sysctl_dir / "99-zz-hnight-fs-inotify-ide.conf";
    expect(read_text(config).find("fs.inotify.max_user_watches = 1048576") != std::string::npos,
        "Persistent configuration matches the actual raised-only limits");
    instance.undo(action);
    expect(fake.settings == original && !fs::exists(config), "Raised-only limits restore originals and remove config");
    instance.apply(find_action("fs-aio-capacity"));
    expect(fake.settings.at("fs.aio-max-nr") == "2097152", "Larger AIO ceiling preserved");
    instance.undo(find_action("fs-aio-capacity"));
    fake.fail_once = "'fs.inotify.max_user_watches=1048576'";
    rejects([&] { instance.apply(action); }, "Partial resource-limit failure reported");
    expect(fake.settings == original, "Partial resource-limit failure restores all original values");
    expect(!fs::exists(config) && !fs::exists(instance.state_dir / "fs-inotify-ide.state"),
        "Resource-limit automatic rollback removes owned files");

    fake.settings["vm.max_map_count"] = "2097152";
    auto map_count = configure_action(find_action("vm-map-count"), {{"maps", "1048576"}});
    instance.apply(map_count);
    expect(fake.settings.at("vm.max_map_count") == "2097152" &&
        read_text(instance.sysctl_dir / "99-zz-hnight-vm-map-count.conf").find("vm.max_map_count = 2097152") != std::string::npos,
        "Map-count floor preserves a higher value in both runtime and persistent config");
    instance.undo(find_action("vm-map-count"));
    expect(fake.settings.at("vm.max_map_count") == "2097152", "Map-count undo preserves the higher original value");
}

void block_device_selection() {
    Temp temp;
    FakeSystem fake;
    auto instance = engine(temp, fake);
    instance.sysfs_root = temp.path / "sys";
    auto disk = [&](const std::string& name, const std::string& rotation, bool physical = true) {
        const auto path = instance.sysfs_root / "block" / name;
        put(path / "queue/rotational", rotation + "\n");
        put(path / "queue/read_ahead_kb", "512\n");
        put(path / "queue/scheduler", "[mq-deadline] none bfq\n");
        put(path / "ro", "0\n");
        if (physical) fs::create_directories(path / "device");
        return path;
    };
    const auto hdd = disk("sda", "1");
    const auto ssd = disk("sdb", "0");
    const auto nvme = disk("nvme0n1", "0");
    const auto loop = disk("loop0", "0", false);
    const auto zram = disk("zram0", "0", false);
    const auto partition = disk("sdc1", "1");
    put(partition / "partition", "1\n");
    const auto virtual_disk = disk("dm-0", "0");
    const auto usb = disk("sdd", "0");
    const auto usb_target = instance.sysfs_root / "devices/usb1/1-1/block/sdd";
    fs::create_directories(usb_target.parent_path());
    fs::rename(usb, usb_target);
    fs::create_directory_symlink(usb_target, usb);
    instance.apply(find_action("io-ssd-readahead"));
    expect(trim(read_text(ssd / "queue/read_ahead_kb")) == "128" &&
        trim(read_text(nvme / "queue/read_ahead_kb")) == "128", "SSD profile changes SATA SSD and NVMe");
    for (const auto& path : {hdd, loop, zram, partition, virtual_disk, usb})
        expect(trim(read_text(path / "queue/read_ahead_kb")) == "512", "SSD profile excludes unrelated disk: " + path.filename().string());
    instance.undo(find_action("io-ssd-readahead"));
    expect(trim(read_text(ssd / "queue/read_ahead_kb")) == "512", "SSD read-ahead original restored");
    instance.apply(find_action("io-hdd-readahead"));
    expect(trim(read_text(hdd / "queue/read_ahead_kb")) == "1024" &&
        trim(read_text(ssd / "queue/read_ahead_kb")) == "512", "HDD read-ahead changes only rotating disks");
    instance.undo(find_action("io-hdd-readahead"));
    expect(trim(read_text(hdd / "queue/read_ahead_kb")) == "512", "HDD read-ahead restored");
    instance.apply(find_action("io-hdd-bfq"));
    expect(trim(read_text(hdd / "queue/scheduler")) == "bfq", "BFQ applies on supported HDD");
    put(hdd / "queue/scheduler", "[bfq] mq-deadline none\n"); // Real sysfs keeps the available list.
    rejects([&] { instance.apply(find_action("io-sata-deadline")); }, "Overlapping scheduler profiles conflict");
    instance.undo(find_action("io-hdd-bfq"));
    expect(trim(read_text(hdd / "queue/scheduler")) == "mq-deadline", "HDD scheduler original restored");
    put(hdd / "queue/scheduler", "[mq-deadline] none\n");
    rejects([&] { instance.apply(find_action("io-hdd-bfq")); }, "Unsupported BFQ refused without module loading");
    expect(find_action("io-hdd-bfq").conflict_group == find_action("io-sata-deadline").conflict_group &&
        !find_action("io-hdd-bfq").conflict_group.empty(), "SATA scheduler profiles share a conflict group");
}

void usb_runtime_profiles() {
    Temp temp;
    FakeSystem fake;
    auto instance = engine(temp, fake);
    instance.sysfs_root = temp.path / "sys";
    auto device = [&](const std::string& name, const std::string& type) {
        const auto path = instance.sysfs_root / "bus/usb/devices" / name;
        put(path / "idVendor", "1234\n");
        put(path / "bDeviceClass", type + "\n");
        put(path / "power/control", "on\n");
        return path;
    };
    const auto camera = device("1-1", "0e");
    const auto composite = device("1-2", "00");
    put(composite / "1-2:1.0/bInterfaceClass", "03\n");
    const auto storage = device("1-3", "08");
    const auto hub = device("usb1", "09");
    instance.apply(find_action("usb-autosuspend"));
    expect(trim(read_text(camera / "power/control")) == "auto", "USB autosuspend enabled for eligible camera");
    for (const auto& path : {composite, storage, hub})
        expect(trim(read_text(path / "power/control")) == "on", "USB excludes HID composite, storage and hubs");
    rejects([&] { instance.apply(find_action("usb-no-autosuspend")); }, "Inverse USB profiles conflict");
    instance.undo(find_action("usb-autosuspend"));
    put(camera / "power/control", "auto\n");
    instance.apply(find_action("usb-no-autosuspend"));
    expect(trim(read_text(camera / "power/control")) == "on", "USB compatibility profile prevents autosuspend");
    instance.undo(find_action("usb-no-autosuspend"));
    expect(trim(read_text(camera / "power/control")) == "auto", "USB compatibility profile restores autosuspend");
    expect(find_action("sata-link-power").conflict_group == find_action("sata-link-performance").conflict_group &&
        !find_action("sata-link-power").conflict_group.empty(), "SATA power profiles share a conflict group");
}

void additional_desktop_settings() {
    Temp temp;
    FakeSystem fake;
    auto instance = engine(temp, fake);
    std::string value = "__HNIGHT_UNSET__";
    bool deleted = false;
    instance.runner = [&](const Command& command) -> Result {
        if (command[0] == "qdbus6") return {127, "not installed"};
        if (command[0] == "kreadconfig6") return {0, value};
        if (command[0] == "kwriteconfig6") {
            deleted = command.back() == "--delete";
            value = deleted ? "__HNIGHT_UNSET__" : command.back();
            return {};
        }
        throw std::runtime_error("Unexpected KConfig command");
    };
    instance.apply(find_action("kde-baloo-basic"));
    expect(value == "true", "Baloo basic indexing written");
    instance.undo(find_action("kde-baloo-basic"));
    expect(deleted && value == "__HNIGHT_UNSET__", "Unset Baloo key restored by deletion");
    std::map<std::string, std::string> hypr{{"misc:animate_manual_resizes", "true"},
        {"misc:animate_mouse_windowdragging", "true"}};
    bool fail = true;
    instance.runner = [&](const Command& command) -> Result {
        if (command[0] != "hyprctl") throw std::runtime_error("Unexpected Hyprland command");
        const auto& key = command.at(2);
        if (command[1] == "getoption") return {0, "bool: " + hypr.at(key) + "\nset: true\n"};
        if (key == "misc:animate_mouse_windowdragging" && command.at(3) == "false" && fail) {
            fail = false; return {1, "injected compositor error"};
        }
        hypr[key] = command.at(3); return {0, "ok"};
    };
    rejects([&] { instance.apply(find_action("hypr-no-drag-animations")); }, "Compound compositor error reported");
    expect(hypr.at("misc:animate_manual_resizes") == "true" && hypr.at("misc:animate_mouse_windowdragging") == "true",
        "Compound compositor failure restores earlier keywords");
    instance.apply(find_action("hypr-no-drag-animations"));
    expect(hypr.at("misc:animate_manual_resizes") == "false" && hypr.at("misc:animate_mouse_windowdragging") == "false",
        "Compound compositor option changes both keywords");
    instance.undo(find_action("hypr-no-drag-animations"));
    expect(hypr.at("misc:animate_manual_resizes") == "true", "Compound compositor undo restores originals");
}

void configurable_parameters_and_profiles() {
    for (const auto& action : catalog()) {
        for (const auto& spec : action_parameters(action)) {
            expect(spec.minimum <= std::stoi(spec.default_value) && spec.maximum >= std::stoi(spec.default_value),
                "Default tunable inside validated range");
            if (action.id == "vm-writeback-bounded" && spec.name == "dirty_mib")
                (void)configure_action(action, {{"background_mib", "1"}, {spec.name, std::to_string(spec.minimum)}});
            else (void)configure_action(action, {{spec.name, std::to_string(spec.minimum)}});
            rejects([&] { (void)configure_action(action, {{spec.name, std::to_string(spec.maximum + 1)}}); },
                "Reject tunable above limit");
            rejects([&] { (void)configure_action(action, {{spec.name, "3;rm -rf /"}}); }, "Reject nonnumeric tunable");
        }
    }
    rejects([&] { (void)configure_action(find_action("enable-irqbalance"), {{"unknown", "1"}}); }, "Reject unknown tunable");
    rejects([&] { (void)configure_action(find_action("vm-writeback-bounded"), {{"background_mib", "256"}, {"dirty_mib", "128"}}); },
        "Validate coupled writeback thresholds");
    auto invalid = find_action("tcp-fastopen");
    invalid.persistent = true;
    rejects([&] { (void)configure_action(invalid, {}); }, "Persistence switch only for sysfs");
    std::set<std::string> profile_ids;
    for (const auto& profile : profiles()) {
        expect(profile_ids.insert(profile.id).second && !profile.actions.empty(), "Unique nonempty profile");
        std::set<std::string> ids, conflicts;
        for (const auto& id : profile.actions) {
            const auto& action = find_action(id);
            expect(ids.insert(id).second, "Profile actions not duplicated");
            expect(action.kind != Kind::DisableUnits && action.kind != Kind::DisableUserUnits,
                "Workload presets never silently disable services");
            expect(action.conflict_group.empty() || conflicts.insert(action.conflict_group).second, "No conflicts inside preset");
        }
    }
    Temp temp;
    FakeSystem fake;
    auto instance = engine(temp, fake);
    fake.settings["vm.vfs_cache_pressure"] = "100";
    instance.apply(configure_action(find_action("vm-cache-retention"), {{"pressure", "75"}}));
    expect(fake.settings.at("vm.vfs_cache_pressure") == "75", "Custom sysctl applied");
    expect(saved_action(find_action("vm-cache-retention"), instance).parameters.at("pressure") == "75", "Sysctl parameters persisted");
    instance.undo(find_action("vm-cache-retention"));
    expect(fake.settings.at("vm.vfs_cache_pressure") == "100", "Undo without --set restores custom sysctl snapshot");

    instance.systemd_dir = temp.path / "systemd";
    fake.units["irqbalance.service"] = unit("irqbalance.service", "disabled", "inactive");
    const auto irq = configure_action(find_action("enable-irqbalance"), {{"interval", "30"}, {"migrate", "2"}});
    instance.apply(irq);
    expect(read_text(instance.systemd_dir / "irqbalance.service.d/90-hnight.conf").find("--interval=30 --migrateval=2") != std::string::npos,
        "Custom irqbalance parameters applied");
    expect(plan_action(irq, instance.runner).find("interval=30") != std::string::npos, "Plan shows selected irqbalance values");
    instance.undo(find_action("enable-irqbalance"));
    expect(fake.units.at("irqbalance.service").active == "inactive", "Custom irqbalance undo restores daemon");

    fake.units["cups.service"] = unit("cups.service", "enabled", "active");
    auto& cups = fake.units.at("cups.service");
    cups.triggered_by = "cups.socket cups.path";
    cups.required_by = "print-client.service";
    cups.wanted_by = "multi-user.target";
    const auto details = availability(find_action("disable-cups"), instance.runner);
    expect(details.find("cups.socket cups.path") != std::string::npos && details.find("print-client.service") != std::string::npos &&
        details.find("1.0 KiB") != std::string::npos, "Service preview includes socket dependencies and current memory");
}

void persistent_hardware_profiles() {
    Temp temp;
    FakeSystem fake;
    fake.units["hnight-tweaks.service"] = unit("hnight-tweaks.service", "disabled", "inactive");
    auto instance = engine(temp, fake);
    instance.sysfs_root = temp.path / "sys";
    instance.boot_id_path = temp.path / "boot-id";
    put(instance.boot_id_path, "boot-one\n");
    const auto policy = instance.sysfs_root / "devices/system/cpu/cpufreq/policy0";
    put(policy / "scaling_governor", "schedutil\n");
    put(policy / "scaling_available_governors", "schedutil performance powersave\n");
    auto action = find_action("cpu-performance");
    action.persistent = true;
    instance.apply(action);
    const auto state = instance.state_dir / "cpu-performance.state";
    const auto recipe = persistent_path(action, instance);
    expect(fs::exists(recipe) && fake.units.at("hnight-tweaks.service").enabled == "enabled", "Persistent action enables boot service");
    expect(persistent_report(instance).find("cpu-performance") != std::string::npos, "Persistent recipes inspectable");
    const auto first_snapshot = read_text(state);
    expect(restore_persistent(instance).code == 0 && read_text(state) == first_snapshot, "Same boot replay preserves original snapshot");
    put(instance.boot_id_path, "boot-two\n");
    put(policy / "scaling_governor", "powersave\n");
    expect(restore_persistent(instance).code == 0 && trim(read_text(policy / "scaling_governor")) == "performance", "Next boot replays settings");
    expect(read_text(state).find("boot-two") != std::string::npos && read_text(state).find("powersave") != std::string::npos,
        "New boot captures new baseline, not original boot values");
    const auto valid = read_text(recipe);
    put(recipe, "hnight-persistent-1 \"cpu-performance\"\nparameter \"unknown\" \"1\"\nend\n");
    rejects([&] { instance.undo(find_action("cpu-performance")); }, "Malformed recipe rejected before undo");
    expect(trim(read_text(policy / "scaling_governor")) == "performance" && fs::exists(state), "Failed preflight preserves running values");
    put(recipe, valid);
    put(instance.state_dir / "persistent/broken.conf", "broken");
    instance.undo(find_action("cpu-performance"));
    expect(trim(read_text(policy / "scaling_governor")) == "powersave" && !fs::exists(recipe), "Undo restores current boot, unaffected by unrelated bad recipe");

    const auto disk = instance.sysfs_root / "block/nvme0n1";
    put(disk / "queue/read_ahead_kb", "128\n");
    put(disk / "queue/rotational", "0\n");
    put(disk / "ro", "0\n");
    fs::create_directories(disk / "device");
    auto read_ahead = configure_action(find_action("io-ssd-readahead"), {{"readahead", "256"}});
    read_ahead.persistent = true;
    instance.apply(read_ahead);
    expect(saved_action(find_action("io-ssd-readahead"), instance).parameters.at("readahead") == "256", "Custom hardware parameter persisted");
    put(instance.boot_id_path, "boot-three\n");
    put(disk / "queue/read_ahead_kb", "1024\n");
    const auto replay = restore_persistent(instance);
    expect(replay.code == 1 && replay.output.find("broken.conf") != std::string::npos &&
        trim(read_text(disk / "queue/read_ahead_kb")) == "256", "Bad recipe does not prevent later valid recipe replay");
    const auto original_recipe = read_text(persistent_path(read_ahead, instance));
    put(persistent_path(read_ahead, instance), "hnight-persistent-1 \"io-ssd-readahead\"\nparameter \"readahead\" \"512\"\nend\n");
    rejects([&] { instance.undo(find_action("io-ssd-readahead")); }, "External recipe change rejects undo");
    expect(trim(read_text(disk / "queue/read_ahead_kb")) == "256", "Recipe conflict detected before runtime mutation");
    put(persistent_path(read_ahead, instance), original_recipe);
    instance.undo(find_action("io-ssd-readahead"));
    expect(trim(read_text(disk / "queue/read_ahead_kb")) == "1024", "Undo custom readahead restores current boot baseline");
    fs::remove(instance.state_dir / "persistent/broken.conf");

    fake.fail_once = "'enable' 'hnight-tweaks.service'";
    rejects([&] { instance.apply(action); }, "Boot service enable failure reported");
    expect(!fs::exists(recipe) && !fs::exists(state), "Enable failure removes pending snapshot and recipe");
    instance.apply(action);
    put(instance.boot_id_path, "boot-four\n");
    put(policy / "scaling_governor", "schedutil\n");
    instance.undo(find_action("cpu-performance"));
    expect(!fs::exists(recipe) && trim(read_text(policy / "scaling_governor")) == "schedutil", "Undo before new boot replay does not restore stale values");

    put(policy / "scaling_governor", "schedutil\n");
    instance.apply(action);
    fs::remove(state); // Simulate a failed boot replay after its runtime snapshot was cleaned up.
    const auto recipe_action = saved_action(find_action("cpu-performance"), instance);
    expect(recipe_action.persistent && fs::exists(recipe), "Persistent recipe remains discoverable without a runtime snapshot");
    expect(instance.undo(find_action("cpu-performance")).find("значения оборудования не менялись") != std::string::npos &&
        !fs::exists(recipe) && trim(read_text(policy / "scaling_governor")) == "performance",
        "Undo without a runtime snapshot removes only the persistent recipe");

    put(policy / "scaling_governor", "schedutil\n");
    fs::permissions(instance.state_dir / "persistent", fs::perms::group_write, fs::perm_options::add);
    rejects([&] { instance.apply(action); }, "Writable recipe directory rejected");
    expect(!fs::exists(recipe) && !fs::exists(state) &&
        trim(read_text(policy / "scaling_governor")) == "schedutil", "Unsafe recipe directory rejected before runtime changes");
    fs::permissions(instance.state_dir / "persistent", fs::perms::owner_all, fs::perm_options::replace);
    instance.apply(action);
    fs::permissions(recipe, fs::perms::others_write, fs::perm_options::add);
    expect(restore_persistent(instance).code == 1, "Writable recipe file rejected on replay");
    rejects([&] { instance.undo(action); }, "Writable recipe file rejected before undo");
    expect(trim(read_text(policy / "scaling_governor")) == "performance", "Unsafe recipe file never permits runtime mutation");
    fs::permissions(recipe, fs::perms::owner_read | fs::perms::owner_write, fs::perm_options::replace);
    instance.undo(action);

    fs::remove_all(instance.state_dir / "persistent");
    fs::create_directories(temp.path / "outside");
    fs::create_directory_symlink(temp.path / "outside", instance.state_dir / "persistent");
    rejects([&] { instance.apply(action); }, "Symlinked recipe directory rejected");
    expect(!fs::exists(temp.path / "outside/cpu-performance.conf"), "Never write persistent recipe through symlink");
}
} // namespace

int main() {
    try {
        configuration();
        cleanup();
        sysctl_rollback();
        service_rollback();
        irqbalance_configuration();
        catalog_and_runner();
        hardware_and_desktop_rollback();
        batch_execution();
        writeback_restore();
        resource_limits();
        block_device_selection();
        usb_runtime_profiles();
        additional_desktop_settings();
        configurable_parameters_and_profiles();
        persistent_hardware_profiles();
        std::cout << "PASS: " << assertions << " assertions (configuration, safe cleanup, transactional rollback, process execution)\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "FAIL after " << assertions << " assertions: " << error.what() << '\n';
        return 1;
    }
}
