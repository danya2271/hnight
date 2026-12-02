#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace hnight {
namespace fs = std::filesystem;
using Command = std::vector<std::string>;
struct Result {
    int code = 0;
    std::string output;
};
using Runner = std::function<Result(const Command&)>;
Result run_command(const Command& args);
std::string command_text(const Command& args);
std::string trim(std::string value);
std::string read_text(const fs::path& path);
std::string format_bytes(std::uint64_t bytes);
int parse_number(const std::string& text, int minimum, int maximum, const std::string& name);

struct Config {
    int days = 7;
    int keep_versions = 3;
    bool pacman = true;
    bool journal = false;
    bool coredumps = false;
    bool thumbnails = true;
    bool pip = false;
    bool npm = false;
    bool mesa_shader = false;
};
Config parse_config(const std::string& text);
Config load_config(const fs::path& path, bool required);
std::string serialize_config(const Config& config);
void save_config(const fs::path& path, const Config& config);

struct Host {
    std::string name;
    std::string family;
    std::string kernel;
    std::uint64_t memory_total = 0;
    std::uint64_t memory_available = 0;
    unsigned int cpus = 0;
    bool systemd = false;
    bool zram = false;
};
Host inspect_host();
std::string distribution_family(const fs::path& os_release = "/etc/os-release");
std::string host_report(const Host& host);

struct Impact {
    std::string level;
    std::string description;
};
enum class Kind { DisableUnits, EnableUnits, Sysctl, Manual, Sysfs, GSettings, KConfig, Hyprland, DisableUserUnits };
struct Action {
    std::string id;
    std::string title;
    std::string description;
    Impact performance;
    Impact ram;
    Impact disk;
    Impact ux;
    std::string source;
    Kind kind = Kind::Manual;
    std::vector<std::string> units;
    std::map<std::string, std::string> settings;
    std::string warning;
    std::string category = "Службы";
    bool user_scope = false;
    std::string conflict_group = {};
    // Block queue options apply only to whole sd*/nvme* disks of this type.
    std::string block_device_type = {};
    // Resource ceilings can be raised without lowering larger existing values.
    bool minimum_settings = false;
    std::map<std::string, std::string> parameters = {};
    bool persistent = false;
};
struct Parameter {
    std::string name, label, default_value;
    int minimum, maximum;
    std::string unit, explanation;
};
std::vector<Parameter> action_parameters(const Action& action);
Action configure_action(Action action, const std::map<std::string, std::string>& parameters);
std::string parameter_report(const Action& action);
struct Profile {
    std::string id, title, description;
    std::vector<std::string> actions;
};
const std::vector<Profile>& profiles();
const Profile& find_profile(const std::string& id);
const std::vector<Action>& catalog();
const std::vector<std::string>& action_categories();
const Action& find_action(const std::string& id);
std::string describe(const Action& action);

struct Unit {
    std::string id;
    std::string load;
    std::string active;
    std::string enabled;
    std::string fragment;
    std::uint64_t memory = 0;
    std::string triggered_by = {}, triggers = {}, required_by = {}, wanted_by = {}, part_of = {};
};
std::string unit_report(const Unit& unit);
std::map<std::string, Unit> inspect_units(const std::vector<std::string>& names, const Runner& runner);
std::string availability(const Action& action, const Runner& runner);
std::string plan_action(const Action& action, const Runner& runner);
// Paths are fixed in the application. Tests inject an isolated directory and runner.
struct Engine {
    fs::path state_dir = "/var/lib/hnight";
    fs::path sysctl_dir = "/etc/sysctl.d";
    Runner runner = run_command;
    bool require_root = true;
    fs::path sysfs_root = "/sys";
    fs::path os_release = "/etc/os-release";
    fs::path systemd_dir = "/etc/systemd/system";
    fs::path boot_id_path = "/proc/sys/kernel/random/boot_id";
    bool boot_replay = false;
    std::string apply(const Action& action);
    std::string undo(const Action& action);
};
Engine engine_for(const Action& action);
Command irqbalance_install_command(const fs::path& os_release = "/etc/os-release");
std::string irqbalance_profile(const Engine& engine, const Action& action = find_action("enable-irqbalance"));
Action saved_action(const Action& action, const Engine& engine);
std::string persistent_report(const Engine& engine);
Result restore_persistent(const Engine& engine);
fs::path persistent_path(const Action& action, const Engine& engine);
void save_persistent(const Action& action, const Engine& engine);
void check_persistent(const Action& action, const Engine& engine);
void remove_persistent(const Action& action, const Engine& engine);
fs::path user_state_path();
void extend_catalog(std::vector<Action>& actions);
void extend_more_catalog(std::vector<Action>& actions);
bool extended_kind(Kind kind);
std::string tweak_unavailable(const Action& action, const Engine& engine);
std::string tweak_details(const Action& action, const Engine& engine);
std::string apply_tweak(const Action& action, const Engine& engine);
std::string undo_tweak(const Action& action, const Engine& engine);
Runner user_runner(const Runner& runner);

enum class StepStatus { Waiting, Running, Done, Failed, Skipped };
struct BatchStep {
    std::string id;
    bool enable = true;
    StepStatus status = StepStatus::Waiting;
    std::string detail = {};
};
using BatchExecutor = std::function<std::string(const std::string&, bool)>;
void execute_batch(std::vector<BatchStep> steps, const BatchExecutor& execute,
                   const std::function<void(std::size_t, const BatchStep&)>& notify,
                   const std::function<bool()>& stop);

struct CleanStats {
    std::uint64_t files = 0;
    std::uint64_t bytes = 0;
    std::uint64_t skipped = 0;
    std::vector<std::string> errors;
};
CleanStats clean_tree(const fs::path& path, int days, bool apply);
struct CleanupReport {
    bool ok = true;
    std::string text;
};
CleanupReport clean(const Config& config, bool system, bool apply, const Runner& runner = run_command);
fs::path default_config_path();
fs::path user_cache_path();
int tui(Config config, fs::path config_path, BatchExecutor executor = {});
} // namespace hnight
