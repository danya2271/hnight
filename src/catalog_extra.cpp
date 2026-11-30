#include "hnight/core.hpp"
#include <array>

namespace hnight {
namespace {
Impact low(std::string description) { return {"low", std::move(description)}; }
Impact medium(std::string description) { return {"medium", std::move(description)}; }
Impact high(std::string description) { return {"high", std::move(description)}; }
Action tweak(std::string id, std::string title, std::string description, Kind kind,
             std::map<std::string, std::string> settings, std::string category, std::string source,
             Impact performance, Impact ram, Impact disk, Impact ux, std::string warning,
             bool user = false, std::string conflict = {}) {
    return {std::move(id), std::move(title), std::move(description), std::move(performance), std::move(ram),
        std::move(disk), std::move(ux), std::move(source), kind, {}, std::move(settings), std::move(warning),
        std::move(category), user, std::move(conflict)};
}
} // namespace

void extend_catalog(std::vector<Action>& actions) {
    const std::string kernel = "https://docs.kernel.org";
    const std::string power = "danya2271/linux-arch-scripts/setup_powersave_tweaks.sh; " + kernel + "/admin-guide/pm/cpufreq.html";
    auto service = [&](std::string id, std::string title, std::vector<std::string> units,
                       std::string description, std::string consequence, bool user = false) {
        actions.push_back({std::move(id), std::move(title), std::move(description),
            low("Снижается фоновая активность; выигрыш зависит от использования службы."),
            low("Освобождается память демона, если он работал."),
            low("Пакеты и данные остаются на диске."), high(std::move(consequence)),
            "Документация установленной службы / systemd", user ? Kind::DisableUserUnits : Kind::DisableUnits,
            std::move(units), {}, "Отключаются связанные сокеты и автозапуск. ВЫКЛ восстанавливает снимок; завершённые задачи не воссоздаются.",
            user ? "Рабочий стол" : "Службы", user, {}});
    };
    service("disable-cups-browsed", "Отключение поиска сетевых принтеров", {"cups-browsed.service"},
        "Отключить автоматическое создание очередей удалённых принтеров.", "Автообнаружение принтеров исчезнет; ручные очереди CUPS сохраняются.");
    service("disable-samba", "Отключение файлового сервера Samba", {"smb.service", "nmb.service", "smbd.service", "nmbd.service"},
        "Остановить раздачу файлов по SMB и NetBIOS.", "Сетевые SMB-шары и активные подключения к ним станут недоступны.");
    service("disable-winbind", "Отключение Winbind / домена Windows", {"winbind.service"},
        "Остановить интеграцию пользователей и групп с доменом Windows.", "Может сломаться доменная аутентификация и доступ к файлам.");
    service("disable-nfs-server", "Отключение NFS-сервера", {"nfs-server.service", "nfsv4-server.service", "nfs-mountd.service"},
        "Остановить раздачу каталогов по NFS.", "Удалённые клиенты потеряют доступ к NFS; сначала завершите их операции.");
    service("disable-rpcbind", "Отключение rpcbind", {"rpcbind.socket", "rpcbind.service"},
        "Остановить RPC port mapper на машине без старых RPC/NFS-служб.", "Могут перестать работать NFSv3 и другие RPC-сервисы.");
    service("disable-saned", "Отключение сетевого сканера SANE", {"saned.socket", "saned.service"},
        "Остановить публикацию сканера в сети.", "Сканирование с других машин станет недоступно.");
    service("disable-colord", "Отключение управления цветовыми профилями", {"colord.service"},
        "Отключить фоновую службу профилей ICC.", "Автоматическая цветокоррекция дисплея/печати может измениться.");
    service("disable-bolt", "Отключение менеджера Thunderbolt", {"bolt.service"},
        "Остановить авторизацию устройств Thunderbolt.", "Новые док-станции/устройства Thunderbolt могут не подключаться.");
    service("disable-fwupd-refresh", "Отключение фоновой проверки прошивок", {"fwupd-refresh.timer", "fwupd-refresh.service"},
        "Убрать автоматическое обновление метаданных fwupd, сохранив ручной fwupdmgr.", "Обновления прошивок потребуется проверять вручную, включая исправления безопасности.");
    service("disable-snapd", "Отключение Snap runtime", {"snapd.socket", "snapd.service", "snapd.seeded.service"},
        "Остановить snapd на системе без нужных Snap-приложений.", "Snap-приложения и их обновления станут недоступны.");
    service("disable-flatpak-updates", "Отключение системных автообновлений Flatpak", {"flatpak-system-update.timer", "flatpak-system-update.service"},
        "Остановить расписание обновлений Flatpak, если соответствующие units установлены.", "Потребуется вручную выполнять flatpak update; исправления безопасности не поступят автоматически.");
    service("disable-nm-wait-online", "Сокращение ожидания NetworkManager при загрузке", {"NetworkManager-wait-online.service"},
        "Убрать ожидание network-online.target от NetworkManager.", "Сетевые mount и службы, требующие сеть при загрузке, могут стартовать слишком рано.");
    service("disable-networkd-wait-online", "Сокращение ожидания networkd при загрузке", {"systemd-networkd-wait-online.service"},
        "Убрать ожидание готовности сети systemd-networkd, сохранив сам networkd.", "Может нарушить запуск сетевых mount/служб; не применять без проверки зависимостей.");
    service("disable-locate-index", "Отключение индекса locate", {"plocate-updatedb.timer", "plocate-updatedb.service", "updatedb.timer", "updatedb.service"},
        "Остановить периодический обход диска для plocate/mlocate.", "Поиск locate будет использовать устаревшую базу; ручной updatedb остаётся доступен.");
    service("disable-gnome-remote", "GNOME: отключение удалённого рабочего стола", {"gnome-remote-desktop.service"},
        "Отключить пользовательский сервер GNOME Remote Desktop.", "Удалённый доступ к этому сеансу станет недоступен.", true);
    service("disable-localsearch", "GNOME: отключение индекса файлов", {"localsearch-3.service", "tracker-miner-fs-3.service"},
        "Остановить пользовательскую фоновую индексацию файлов.", "Поиск по содержимому и некоторые результаты GNOME Search исчезнут.", true);
    service("disable-kdeconnect", "Отключение KDE Connect", {"kdeconnect.service", "app-org.kde.kdeconnect.daemon.service"},
        "Остановить интеграцию с телефоном, если daemon управляется systemd.", "Обмен файлами, уведомлениями и буфером с телефоном прекратится.", true);

    auto cpu = [&](std::string id, std::string title, std::string value, std::string group, std::string file, std::string warning) {
        actions.push_back(tweak(std::move(id), std::move(title), "Задать " + file + "=" + value + " для всех доступных CPUFreq policies.",
            Kind::Sysfs, {{"/sys/devices/system/cpu/cpufreq/policy*/" + file, value}}, "CPU и питание", power,
            medium("Может изменить задержки и скорость; эффект зависит от CPU, драйвера и охлаждения."),
            low("Заметного изменения памяти не ожидается."), low("Прямого эффекта нет."),
            medium("Меняются энергопотребление, нагрев и шум."), std::move(warning), false, std::move(group)));
    };
    cpu("cpu-performance", "CPU: governor performance", "performance", "cpu-governor", "scaling_governor",
        "Выше частота и расход энергии. TLP, power-profiles-daemon и cpupower могут переопределить настройку. До перезагрузки.");
    cpu("cpu-schedutil", "CPU: адаптивный governor schedutil", "schedutil", "cpu-governor", "scaling_governor",
        "Только если schedutil доступен драйверу. Не эквивалент intel_pstate powersave. До перезагрузки.");
    cpu("cpu-powersave", "CPU: governor powersave", "powersave", "cpu-governor", "scaling_governor",
        "Для acpi-cpufreq может зафиксировать минимальную частоту и сильно замедлить задачи. Поведение зависит от драйвера.");
    cpu("cpu-epp-performance", "CPU EPP: приоритет производительности", "performance", "cpu-epp", "energy_performance_preference",
        "Для поддерживаемых Intel/AMD P-state. Больше энергопотребление. До перезагрузки.");
    cpu("cpu-epp-balanced", "CPU EPP: баланс производительности и энергии", "balance_performance", "cpu-epp", "energy_performance_preference",
        "Для поддерживаемых Intel/AMD P-state. Может переопределяться менеджером питания.");
    cpu("cpu-epp-power", "CPU EPP: экономия энергии", "power", "cpu-epp", "energy_performance_preference",
        "Может заметно снизить отзывчивость и производительность под нагрузкой.");
    actions.push_back(tweak("intel-no-turbo", "Intel P-state: отключение Turbo Boost", "Установить intel_pstate/no_turbo=1, если драйвер предоставляет этот интерфейс.",
        Kind::Sysfs, {{"/sys/devices/system/cpu/intel_pstate/no_turbo", "1"}}, "CPU и питание", power,
        high("Может значительно снизить пиковую скорость ради температуры и расхода энергии."),
        low("Память не меняется."), low("Данные не меняются."), medium("Меньше нагрев/шум, задачи могут выполняться дольше."),
        "Не изменяет напряжение и тепловые лимиты. До перезагрузки."));
    actions.push_back(tweak("cpu-no-boost", "CPUFreq: отключение boost", "Установить cpufreq/boost=0, если драйвер предоставляет общий boost switch.",
        Kind::Sysfs, {{"/sys/devices/system/cpu/cpufreq/boost", "0"}}, "CPU и питание", power,
        high("Снижает пиковую производительность при активном boost."),
        low("Память не меняется."), low("Данные не меняются."), medium("Меньше нагрев/шум; эффект зависит от драйвера."),
        "Альтернатива intel_pstate no_turbo для поддерживаемых драйверов. До перезагрузки."));
    actions.push_back(tweak("audio-powersave", "Intel HDA: энергосбережение аудиокодека", "Установить snd_hda_intel.power_save=1 секунду.",
        Kind::Sysfs, {{"/sys/module/snd_hda_intel/parameters/power_save", "1"}}, "CPU и питание",
        kernel + "/sound/designs/powersave.html",
        low("Экономия энергии в простое, не ускорение аудио."), low("Память не меняется."), low("Прямого эффекта нет."),
        medium("Возможны щелчки и задержка при начале воспроизведения."),
        "Только для snd_hda_intel, не USB-аудио. При щелчках выполните откат. До перезагрузки."));

    actions.push_back(tweak("pcie-powersave", "PCIe ASPM: энергосбережение", "Выбрать штатную политику powersave без принудительного ASPM force и без изменения GRUB.",
        Kind::Sysfs, {{"/sys/module/pcie_aspm/parameters/policy", "powersave"}}, "CPU и питание", power,
        low("Возможна дополнительная задержка выхода PCIe из сна."), low("Прямого эффекта нет."), low("Прямого эффекта нет."),
        medium("Снижает потребление при поддержке устройств; возможны проблемы отдельных драйверов."),
        "Только существующая политика ядра. При сбоях выполните откат. До перезагрузки.", false, "pcie-aspm"));
    actions.push_back(tweak("pcie-performance", "PCIe ASPM: приоритет задержки", "Выбрать штатную политику performance, уменьшающую энергосбережение PCIe.",
        Kind::Sysfs, {{"/sys/module/pcie_aspm/parameters/policy", "performance"}}, "CPU и питание", power,
        low("Может уменьшить задержку пробуждения устройств."), low("Прямого эффекта нет."), low("Прямого эффекта нет."),
        medium("Увеличивает потребление и нагрев; универсального прироста нет."),
        "Не добавляет pcie_aspm=off в загрузчик. До перезагрузки.", false, "pcie-aspm"));
    actions.push_back(tweak("sata-link-power", "SATA: сбалансированное энергосбережение", "Задать med_power_with_dipm для SATA host links.",
        Kind::Sysfs, {{"/sys/class/scsi_host/host*/link_power_management_policy", "med_power_with_dipm"}}, "Диски", power,
        low("Возможна задержка при пробуждении накопителя."), low("Прямого эффекта нет."), low("Экономия энергии, а не места."),
        medium("Старые контроллеры/SSD могут давать ошибки link reset."),
        "Не применяется к NVMe. Требует проверки стабильности дисковой нагрузки. До перезагрузки."));
    actions.push_back(tweak("usb-autosuspend", "USB: autosuspend без HID и накопителей", "Разрешить runtime autosuspend подходящих USB-устройств; хабы, HID и storage-интерфейсы исключаются.",
        Kind::Sysfs, {{"/sys/bus/usb/devices/*/power/control", "auto"}}, "CPU и питание", kernel + "/driver-api/usb/power-management.html",
        low("Возможны задержки пробуждения USB."), low("Прямого эффекта нет."), low("Прямого эффекта нет."),
        high("Некоторые камеры/аудиоустройства несовместимы с autosuspend."),
        "Не заменяет powertop --auto-tune для всех устройств. При проблемах выполните откат. До отключения устройства/перезагрузки."));
    actions.push_back(tweak("nvme-no-apst", "NVMe: отключение APST для новых устройств", "Задать nvme_core.default_ps_max_latency_us=0 для будущей инициализации NVMe.",
        Kind::Sysfs, {{"/sys/module/nvme_core/parameters/default_ps_max_latency_us", "0"}}, "Диски",
        power + "; драйвер Linux nvme_core",
        medium("Может устранить задержки/зависания несовместимого APST; текущий NVMe не перенастраивается."),
        low("Прямого эффекта нет."), low("Прямого эффекта на место нет."),
        medium("Выше энергопотребление; эффект только после следующей инициализации устройства в этой загрузке."),
        "Существующие контроллеры не сбрасываются. Безопасное переподключение NVMe выполняйте отдельно; параметр не переживает reboot."));
    for (const auto& [id, title, pattern, value] : std::vector<std::array<std::string, 4>>{
             {"io-nvme-none", "NVMe: планировщик none", "/sys/block/nvme*/queue/scheduler", "none"},
             {"io-sata-deadline", "SATA: планировщик mq-deadline", "/sys/block/sd*/queue/scheduler", "mq-deadline"}}) {
        actions.push_back(tweak(id, title, "Переключить I/O scheduler только там, где драйвер сообщает его поддержку.",
            Kind::Sysfs, {{pattern, value}}, "Диски", kernel + "/block/switching-sched.html",
            medium("Поведение под смешанной нагрузкой зависит от SSD/HDD и глубины очереди."),
            low("Небольшая разница в накладных расходах очередей."), low("Размер данных не меняется."),
            medium("Возможны изменение отзывчивости и регрессии отдельных нагрузок."),
            "До перезагрузки. udev и менеджеры дисков могут переопределить параметр."));
    }
    actions.push_back(tweak("thp-madvise", "THP: большие страницы по запросу приложения", "Задать transparent_hugepage/enabled=madvise.",
        Kind::Sysfs, {{"/sys/kernel/mm/transparent_hugepage/enabled", "madvise"}}, "Память", kernel + "/admin-guide/mm/transhuge.html",
        medium("Может уменьшить непредсказуемые паузы; VM/базы могут потерять преимущества always."),
        medium("Меняется использование huge pages и фрагментация."), low("Прямого эффекта нет."),
        medium("Проверяйте реальные приложения, базы и VM."), "До перезагрузки. Не отключает mTHP-политики отдельных размеров."));
    actions.push_back(tweak("thp-defrag-defer", "THP: отложенная дефрагментация", "Задать transparent_hugepage/defrag=defer+madvise.",
        Kind::Sysfs, {{"/sys/kernel/mm/transparent_hugepage/defrag", "defer+madvise"}}, "Память", kernel + "/admin-guide/mm/transhuge.html",
        medium("Может уменьшить прямую compaction в чувствительных к задержке задачах."),
        medium("Выделение huge pages может стать менее агрессивным."), low("Прямого эффекта нет."),
        low("Результат зависит от памяти и нагрузки."), "Только при поддержке значения ядром. До перезагрузки."));

    auto sysctl = [&](std::string id, std::string title, std::string description,
                      std::map<std::string, std::string> settings, std::string category,
                      std::string warning, std::string conflict = {}) {
        actions.push_back(tweak(std::move(id), std::move(title), std::move(description), Kind::Sysctl, std::move(settings),
            std::move(category), kernel + "/admin-guide/sysctl/vm.html",
            medium("Эффект зависит от нагрузки; сравнивайте задержки и throughput до/после."),
            medium("Может изменить распределение памяти и давление на кеши."),
            low("Данные не удаляются; характер I/O может измениться."),
            medium("Возможны регрессии; включайте отдельными переключателями."), std::move(warning), false, std::move(conflict)));
    };
    sysctl("vm-zram", "zram: swappiness 150", "Предпочитать сжатый swap при относительной дешевизне zram.", {{"vm.swappiness", "150"}},
        "Память", "Только при активном zram. Выше нагрузка CPU на сжатие; не универсальный выбор.", "vm-swappiness");
    sysctl("vm-disk-swap", "Дисковый swap: swappiness 10", "Реже отправлять anonymous pages в дисковый swap.", {{"vm.swappiness", "10"}},
        "Память", "Недоступно при активном zram. Может усилить давление на файловый кеш/вызвать OOM раньше.", "vm-swappiness");
    sysctl("vm-zram-cluster", "zram: чтение swap по одной странице", "Установить vm.page-cluster=0 для уменьшения ненужного swap read-ahead.", {{"vm.page-cluster", "0"}},
        "Память", "Только при активном zram. На дисковом swap последовательный I/O может пострадать.");
    sysctl("vm-cache-retention", "Сохранение dentry/inode cache", "Установить vm.vfs_cache_pressure=50.", {{"vm.vfs_cache_pressure", "50"}},
        "Память", "Удерживает больше метаданных в ОЗУ. Может ухудшить работу при нехватке памяти.");
    sysctl("vm-writeback-bounded", "Ограничение грязного кеша: 64/256 MiB", "Ранний background writeback при 64 MiB, предел dirty memory 256 MiB.",
        {{"vm.dirty_background_bytes", "67108864"}, {"vm.dirty_bytes", "268435456"}},
        "Память", "Может сгладить длинные записи, но уменьшить throughput. ВЫКЛ восстанавливает также прежние dirty_ratio.", "vm-writeback");
    sysctl("vm-map-count", "Лимит memory mappings для игр/IDE", "Поднять vm.max_map_count до 1048576 только если текущий лимит ниже.",
        {{"vm.max_map_count", "1048576"}}, "Память", "Устраняет ошибки при исчерпании mappings; само по себе FPS не повышает. Не резервирует весь объём заранее.");
    sysctl("vm-zone-reclaim-off", "NUMA: отключение локального zone reclaim", "Установить vm.zone_reclaim_mode=0 для использования удалённой памяти вместо локального reclaim.",
        {{"vm.zone_reclaim_mode", "0"}}, "Память", "Полезно только для отдельных NUMA-нагрузок; проверьте NUMA-locality.");
    sysctl("tcp-slow-start-idle", "TCP: без slow start после простоя", "Установить tcp_slow_start_after_idle=0 для повторных передач на существующих TCP-соединениях.",
        {{"net.ipv4.tcp_slow_start_after_idle", "0"}}, "Сеть", "Может создавать всплески и очереди на изменившемся канале; не влияет на UDP.");
    actions.back().source = "danya2271/linux-arch-scripts/linux-gaming-net-tweaks.sh; " + kernel + "/networking/ip-sysctl.html";

    const std::string gnome = "https://github.com/GNOME/gsettings-desktop-schemas/tree/master/schemas";
    auto desktop = [&](std::string id, std::string title, std::string description, Kind kind,
                       std::map<std::string, std::string> values, std::string warning, std::string source) {
        actions.push_back(tweak(std::move(id), std::move(title), std::move(description), kind, std::move(values), "Рабочий стол", std::move(source),
            medium("Может снизить фоновую работу или нагрузку compositor; эффект зависит от GPU и сеанса."),
            low("Экономия памяти обычно небольшая."), low("Файлы пользователя не удаляются."),
            medium("Меняет эффекты, поиск или поведение рабочего стола."), std::move(warning), true));
    };
    desktop("gnome-no-animations", "GNOME: отключение анимаций", "org.gnome.desktop.interface enable-animations=false.",
        Kind::GSettings, {{"org.gnome.desktop.interface|enable-animations", "false"}},
        "Переходы станут мгновенными. Изменение сохраняется в пользовательском dconf.", gnome);
    desktop("gnome-no-search-online", "GNOME: отключение внешних search providers", "Отключить внешние поставщики поиска GNOME Shell.",
        Kind::GSettings, {{"org.gnome.desktop.search-providers|disable-external", "true"}},
        "Результаты поиска приложений/служб могут исчезнуть. Локальный запуск приложений остаётся.", gnome);
    desktop("gnome-no-recent", "GNOME: отключение истории недавних файлов", "Отключить запись recently-used файлов через настройки privacy.",
        Kind::GSettings, {{"org.gnome.desktop.privacy|remember-recent-files", "false"}},
        "История недавних файлов не пополняется. Уже существующие данные hnight не удаляет.", gnome);
    desktop("gnome-no-event-sounds", "GNOME: отключение звуков интерфейса", "Отключить звуки системных событий.",
        Kind::GSettings, {{"org.gnome.desktop.sound|event-sounds", "false"}},
        "Звуки уведомлений/событий могут исчезнуть. Экономия ресурсов минимальна.", gnome);
    const std::string kde = "https://github.com/KDE/kwin/blob/master/src/kwin.kcfg";
    desktop("kde-no-animations", "KDE: мгновенные анимации KWin", "Установить AnimationDurationFactor=0 в kdeglobals.",
        Kind::KConfig, {{"kdeglobals|KDE|AnimationDurationFactor", "0"}},
        "Эффекты станут мгновенными; отдельные приложения перечитают параметр после перезапуска.", kde);
    desktop("kde-no-blur", "KDE: отключение blur", "Отключить эффект размытия KWin.",
        Kind::KConfig, {{"kwinrc|Plugins|blurEnabled", "false"}},
        "Прозрачные элементы перестанут размывать фон. Может потребоваться повторный вход в сеанс.", kde);
    desktop("kde-no-background-contrast", "KDE: отключение фонового контраста", "Отключить KWin background contrast.",
        Kind::KConfig, {{"kwinrc|Plugins|contrastEnabled", "false"}},
        "Читаемость прозрачных тем может измениться.", kde);
    desktop("kde-no-baloo", "KDE: отключение индексатора Baloo", "Установить Indexing-Enabled=false в baloofilerc.",
        Kind::KConfig, {{"baloofilerc|Basic Settings|Indexing-Enabled", "false"}},
        "Применяется после перезапуска Baloo/входа в KDE. Поиск содержимого файлов станет недоступен; индекс не удаляется.",
        "https://github.com/KDE/baloo");
    const std::string hypr = "https://github.com/hyprwm/Hyprland";
    desktop("hypr-no-animations", "Hyprland: отключение анимаций", "Установить animations:enabled=false в работающем compositor.",
        Kind::Hyprland, {{"animations:enabled", "false"}}, "Текущий сеанс, до reload. Исходные конфиги не меняются.", hypr);
    desktop("hypr-no-blur", "Hyprland: отключение blur", "Установить decoration:blur:enabled=false.",
        Kind::Hyprland, {{"decoration:blur:enabled", "false"}}, "Меньше GPU-нагрузки; прозрачные окна теряют blur. До reload.", hypr);
    desktop("hypr-no-shadows", "Hyprland: отключение теней", "Установить decoration:shadow:enabled=false при поддержке установленной версии.",
        Kind::Hyprland, {{"decoration:shadow:enabled", "false"}}, "Окна теряют тени; доступность ключа проверяется через hyprctl.", hypr);
    desktop("hypr-touchpad-typing", "Hyprland: блокировка тачпада при печати", "input:touchpad:disable_while_typing=true.",
        Kind::Hyprland, {{"input:touchpad:disable_while_typing", "true"}}, "Предотвращает случайное движение указателя при печати. До reload.", hypr);
    desktop("hypr-touchpad-tap", "Hyprland: касание тачпада как клик", "input:touchpad:tap-to-click=true.",
        Kind::Hyprland, {{"input:touchpad:tap-to-click", "true"}}, "Меняет жесты тачпада; выигрыша CPU не ожидается. До reload.", hypr);
}
} // namespace hnight
