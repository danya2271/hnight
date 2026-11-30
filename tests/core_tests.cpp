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
        if (command[1] == "show") {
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
                       << "\nFragmentPath=" << unit.fragment << "\nMemoryCurrent=" << unit.memory << "\n\n";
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
            else if (command[1] == "start") unit.active = "active";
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
} // namespace

int main() {
    try {
        configuration();
        cleanup();
        sysctl_rollback();
        service_rollback();
        catalog_and_runner();
        hardware_and_desktop_rollback();
        batch_execution();
        writeback_restore();
        resource_limits();
        block_device_selection();
        usb_runtime_profiles();
        additional_desktop_settings();
        std::cout << "PASS: " << assertions << " assertions (configuration, safe cleanup, transactional rollback, process execution)\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "FAIL after " << assertions << " assertions: " << error.what() << '\n';
        return 1;
    }
}
