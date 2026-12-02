#include "hnight/core.hpp"

#include <sstream>
#include <stdexcept>

namespace hnight {
std::vector<Parameter> action_parameters(const Action& action) {
    const auto& id = action.id;
    if (id == "enable-irqbalance") return {
        {"interval", "Интервал измерения", "10", 1, 3600, "с", "Меньше интервал — быстрее реакция, больше фоновых пробуждений."},
        {"migrate", "Обратный порог миграции", "4", 1, 100, "1/N", "4 означает улучшение баланса минимум на 25%; 2 — на 50%."}};
    if (id == "io-ssd-readahead" || id == "io-hdd-readahead") return {
        {"readahead", "Опережающее чтение", id == "io-ssd-readahead" ? "128" : "1024", 0, 16384, "KiB",
         "Большое значение может помочь последовательному чтению и навредить случайному."}};
    if (id == "fs-inotify-ide") return {
        {"watches", "Лимит наблюдателей", "524288", 8192, 4194304, "шт.", "Лимит повышается; большее текущее значение сохраняется."},
        {"instances", "Лимит экземпляров", "1024", 128, 8192, "шт.", "Активные экземпляры и наблюдатели расходуют память."}};
    if (id == "fs-aio-capacity") return {{"aio", "Лимит AIO", "1048576", 65536, 16777216, "запросов", "Повышение лимита само по себе не выделяет память."}};
    if (id == "vm-writeback-bounded") return {
        {"background_mib", "Фоновая запись", "64", 1, 8192, "MiB", "Порог запуска фоновой записи; должен быть ниже общего."},
        {"dirty_mib", "Порог dirty memory", "256", 2, 16384, "MiB", "Меньше порог — меньше всплески записи, возможна потеря throughput."}};
    if (id == "vm-zram" || id == "vm-disk-swap") return {
        {"swappiness", "Swappiness", id == "vm-zram" ? "150" : "10", 0, 200, "", "Выбор зависит от стоимости swap относительно чтения файлов."}};
    if (id == "vm-cache-retention") return {{"pressure", "VFS cache pressure", "50", 1, 500, "", "Меньше — дольше удерживаются inode/dentry; больше расход RAM."}};
    if (id == "vm-map-count") return {{"maps", "Лимит mappings", "1048576", 65530, 4194304, "шт.", "Не резервирует память; большее исходное значение не снижается."}};
    return {};
}

Action configure_action(Action action, const std::map<std::string, std::string>& parameters) {
    const auto specs = action_parameters(action);
    for (const auto& [name, value] : parameters) {
        bool known = false;
        for (const auto& spec : specs) if (spec.name == name) {
            (void)parse_number(value, spec.minimum, spec.maximum, spec.label);
            known = true;
        }
        if (!known) throw std::runtime_error("Неизвестный параметр " + name + " для " + action.id);
    }
    action.parameters = parameters;
    auto get = [&](const std::string& name) {
        if (parameters.contains(name)) return parameters.at(name);
        for (const auto& spec : specs) if (spec.name == name) return spec.default_value;
        throw std::runtime_error("Неизвестный параметр: " + name);
    };
    auto set = [&](const std::string& key, const std::string& name) { action.settings.at(key) = get(name); };
    if (action.id == "io-ssd-readahead" || action.id == "io-hdd-readahead") set("/sys/block/*/queue/read_ahead_kb", "readahead");
    if (action.id == "fs-inotify-ide") {
        set("fs.inotify.max_user_watches", "watches");
        set("fs.inotify.max_user_instances", "instances");
    }
    if (action.id == "fs-aio-capacity") set("fs.aio-max-nr", "aio");
    if (action.id == "vm-writeback-bounded") {
        const auto background = std::stoull(get("background_mib")), dirty = std::stoull(get("dirty_mib"));
        if (background >= dirty) throw std::runtime_error("Фоновый порог writeback должен быть ниже общего порога dirty memory");
        action.settings.at("vm.dirty_background_bytes") = std::to_string(background * 1048576ULL);
        action.settings.at("vm.dirty_bytes") = std::to_string(dirty * 1048576ULL);
    }
    if (action.id == "vm-zram" || action.id == "vm-disk-swap") set("vm.swappiness", "swappiness");
    if (action.id == "vm-cache-retention") set("vm.vfs_cache_pressure", "pressure");
    if (action.id == "vm-map-count") {
        set("vm.max_map_count", "maps");
        action.minimum_settings = true;
    }
    if (action.persistent && action.kind != Kind::Sysfs)
        throw std::runtime_error("Выбор постоянного режима относится только к аппаратным sysfs-настройкам");
    return action;
}

std::string parameter_report(const Action& action) {
    std::string result;
    for (const auto& spec : action_parameters(action)) {
        const auto found = action.parameters.find(spec.name);
        result += spec.label + ": " + (found == action.parameters.end() ? spec.default_value : found->second) +
            (spec.unit.empty() ? "" : " " + spec.unit) + '\n';
    }
    if (action.kind == Kind::Sysfs)
        result += action.persistent ? "Срок: постоянно, повторять при загрузке.\n" : "Срок: до перезагрузки.\n";
    return result;
}

const std::vector<Profile>& profiles() {
    static const std::vector<Profile> result{
        {"desktop", "Рабочий стол", "Умеренный профиль; настройки рабочего стола выбираются только в сеансе владельца.",
         {"cpu-schedutil", "cpu-epp-balanced", "thp-madvise", "io-ssd-readahead", "gnome-no-animations", "kde-no-animations", "hypr-vfr"}},
        {"laptop", "Ноутбук", "Приоритет экономии энергии; возможны более медленный отклик и пробуждение устройств.",
         {"cpu-schedutil", "cpu-epp-balanced-power", "sata-link-power", "audio-powersave", "hypr-vfr"}},
        {"gaming", "Игры", "Производительность CPU ценой потребления; прирост FPS не гарантируется.",
         {"cpu-performance", "cpu-epp-performance", "vm-map-count", "enable-irqbalance", "hypr-vrr-fullscreen"}},
        {"server", "Сервер", "Балансировка IRQ и обслуживание дисков без отключения SSH и сетевых служб.",
         {"enable-irqbalance", "enable-fstrim", "enable-logrotate", "io-nvme-none", "fs-inotify-ide"}},
        {"virtualization", "Хост виртуальных машин", "Лимиты AIO/inotify и NUMA; libvirt, контейнеры и ручная IRQ affinity сохраняются.",
         {"fs-aio-capacity", "fs-inotify-ide", "vm-zone-reclaim-off", "thp-madvise"}}
    };
    return result;
}
const Profile& find_profile(const std::string& id) {
    for (const auto& profile : profiles()) if (profile.id == id) return profile;
    throw std::runtime_error("Неизвестный профиль: " + id);
}
} // namespace hnight
