#include "hnight/core.hpp"

namespace hnight {
namespace {
Impact low(std::string text) { return {"low", std::move(text)}; }
Impact medium(std::string text) { return {"medium", std::move(text)}; }
Impact high(std::string text) { return {"high", std::move(text)}; }
Action option(std::string id, std::string title, std::string description, Kind kind,
              std::map<std::string, std::string> settings, std::string category,
              std::string source, Impact performance, Impact ram, Impact disk, Impact ux,
              std::string warning, bool user = false) {
    return {std::move(id), std::move(title), std::move(description), std::move(performance),
        std::move(ram), std::move(disk), std::move(ux), std::move(source), kind, {},
        std::move(settings), std::move(warning), std::move(category), user};
}
} // namespace

void extend_more_catalog(std::vector<Action>& actions) {
    const std::string kernel = "https://docs.kernel.org";
    const auto no_ram = [] { return low("Постоянного заметного изменения ОЗУ не ожидается."); };
    const auto no_disk = [] { return low("Объём данных не меняется."); };

    auto limits = option("fs-inotify-ide", "IDE: больше наблюдателей файлов inotify",
        "Поднять fs.inotify.max_user_watches минимум до 524288, max_user_instances до 1024.",
        Kind::Sysctl, {{"fs.inotify.max_user_watches", "524288"}, {"fs.inotify.max_user_instances", "1024"}},
        "Память", "https://man7.org/linux/man-pages/man7/inotify.7.html",
        low("Устраняет ошибки watcher limit у IDE/синхронизации, если лимит исчерпан; FPS не меняется."),
        medium("Память ядра расходуется по мере создания наблюдателей, а не при повышении лимита."),
        no_disk(), low("Приложения смогут следить за большим количеством файлов."),
        "Более высокие действующие лимиты сохраняются. Потребление памяти зависит от приложений.");
    limits.minimum_settings = true;
    actions.push_back(std::move(limits));

    auto aio = option("fs-aio-capacity", "VM и базы: лимит Linux AIO 1048576",
        "Поднять fs.aio-max-nr минимум до 1048576 для приложений с большим числом native AIO requests.",
        Kind::Sysctl, {{"fs.aio-max-nr", "1048576"}}, "Память", kernel + "/admin-guide/sysctl/fs.html",
        low("Может устранить EAGAIN при исчерпании AIO; io_uring этим лимитом не управляется."),
        low("Лимит не выделяет память заранее; активные AIO-контексты потребляют память."),
        no_disk(), low("Обычно не влияет на обычные desktop-приложения."),
        "Нужен при измеренном исчерпании fs.aio-nr. Большее существующее значение не снижается.");
    aio.minimum_settings = true;
    actions.push_back(std::move(aio));

    actions.push_back(option("vm-no-proactive-compaction", "Память: без фоновой proactive compaction",
        "Установить vm.compaction_proactiveness=0, сохранив compaction по запросу ядра.",
        Kind::Sysctl, {{"vm.compaction_proactiveness", "0"}}, "Память", kernel + "/admin-guide/sysctl/vm.html",
        medium("Может уменьшить фоновую работу kcompactd; выделение huge pages может стать медленнее."),
        medium("Память может сильнее фрагментироваться."), no_disk(),
        medium("Нагрузки VM/THP могут получить регрессию; проверяйте задержки приложения."),
        "Не отключает THP и не очищает память. Используйте при наблюдаемой нагрузке compaction."));
    actions.push_back(option("vm-reclaim-headroom", "Память: больший запас для фонового reclaim",
        "Установить vm.watermark_scale_factor=100: расстояние watermark около 1% памяти.",
        Kind::Sysctl, {{"vm.watermark_scale_factor", "100"}}, "Память", kernel + "/admin-guide/sysctl/vm.html",
        medium("Может уменьшить direct reclaim при скачках выделения памяти; kswapd работает раньше."),
        medium("Больше свободного запаса, меньше памяти остаётся под кеши."), no_disk(),
        medium("Возможны более ранние reclaim/swap и дополнительная фоновая работа."),
        "Для нагрузки со всплесками allocstall; на малой ОЗУ результат может ухудшиться."));
    actions.push_back(option("net-ecn", "TCP: ECN с автоматическим fallback",
        "Включить классический ECN для исходящих и входящих TCP-соединений: tcp_ecn=1, tcp_ecn_fallback=1.",
        Kind::Sysctl, {{"net.ipv4.tcp_ecn", "1"}, {"net.ipv4.tcp_ecn_fallback", "1"}},
        "Сеть и TCP", kernel + "/networking/ip-sysctl.html",
        medium("Может уменьшить потери при перегрузке на ECN-совместимом маршруте."),
        no_ram(), no_disk(), medium("Старые middlebox могут вызывать задержки подключения; fallback не устраняет все несовместимости."),
        "Не влияет на UDP. Не гарантирует снижение ping; текущие AccECN-профили будут заменены классическим ECN."));

    auto queue = [&](std::string id, std::string title, std::string field, std::string value,
                     std::string type, std::string description, Impact performance, Impact ram, std::string consequence) {
        auto action = option(std::move(id), std::move(title), std::move(description), Kind::Sysfs,
            {{"/sys/block/*/queue/" + field, value}}, "Диски",
            field == "scheduler" ? kernel + "/block/bfq-iosched.html" :
                "https://github.com/torvalds/linux/blob/master/Documentation/ABI/stable/sysfs-block",
            std::move(performance), std::move(ram), no_disk(), medium(std::move(consequence)),
            "Только целые sd*/nvme* устройства с подходящим rotational; loop, zram, device-mapper, разделы и USB исключаются. До перезагрузки.");
        action.block_device_type = std::move(type);
        actions.push_back(std::move(action));
    };
    queue("io-ssd-readahead", "SSD: read-ahead 128 KiB", "read_ahead_kb", "128", "ssd",
        "Ограничить опережающее чтение до 128 KiB для физических SSD/NVMe, сообщающих rotational=0.",
        medium("Может снизить лишнее чтение при случайном доступе; большие последовательные чтения могут замедлиться."),
        low("Меньше потенциально неиспользуемого page cache."), "Общий параметр устройства меняет поведение всех его файловых систем.");
    queue("io-hdd-readahead", "HDD: read-ahead 1024 KiB", "read_ahead_kb", "1024", "hdd",
        "Увеличить опережающее чтение до 1 MiB только на накопителях rotational=1.",
        medium("Может ускорить последовательное чтение HDD; случайное чтение получает лишний I/O."),
        medium("Опережающее чтение занимает больше page cache."), "Не универсально для БД и VM; проверьте реальный характер нагрузки.");
    queue("io-hdd-bfq", "HDD: отзывчивый планировщик BFQ", "scheduler", "bfq", "hdd",
        "Выбрать BFQ только на вращающихся накопителях, где он уже доступен.",
        medium("Может улучшить отзывчивость при конкурирующем I/O, снизив пиковый throughput."),
        low("Увеличиваются накладные расходы планировщика."), "Модуль не загружается автоматически; серверные нагрузки могут замедлиться.");
    actions.back().conflict_group = "sd-io-scheduler";

    auto epp = option("cpu-epp-balanced-power", "CPU EPP: баланс с приоритетом экономии",
        "Задать energy_performance_preference=balance_power всем поддерживаемым CPUFreq policies.",
        Kind::Sysfs, {{"/sys/devices/system/cpu/cpufreq/policy*/energy_performance_preference", "balance_power"}},
        "CPU", kernel + "/admin-guide/pm/intel_pstate.html",
        medium("Частота поднимается менее агрессивно; скорость и задержки зависят от драйвера."),
        no_ram(), no_disk(), medium("Может уменьшить нагрев и шум ценой отзывчивости."),
        "До перезагрузки. PPD/TLP могут переопределить. Только если драйвер перечисляет balance_power.");
    epp.conflict_group = "cpu-epp";
    actions.push_back(std::move(epp));
    auto sata = option("sata-link-performance", "SATA: без сна канала",
        "Установить link_power_management_policy=max_performance для SATA host links.",
        Kind::Sysfs, {{"/sys/class/scsi_host/host*/link_power_management_policy", "max_performance"}},
        "Диски", kernel + "/driver-api/libata.html",
        low("Может уменьшить задержки пробуждения SATA или помочь при несовместимом ALPM."),
        no_ram(), no_disk(), medium("Выше энергопотребление и нагрев; ускорение не гарантируется."),
        "До перезагрузки. Не касается NVMe и не отключает энергосбережение самого диска.");
    sata.conflict_group = "sata-link-power";
    actions.push_back(std::move(sata));
    auto usb = option("usb-no-autosuspend", "USB: без autosuspend периферии",
        "Установить power/control=on для USB-периферии с теми же исключениями HID/storage/хабов.",
        Kind::Sysfs, {{"/sys/bus/usb/devices/*/power/control", "on"}}, "Энергосбережение",
        kernel + "/driver-api/usb/power-management.html",
        low("Может убрать паузы/обрывы аудио и камер при пробуждении."),
        no_ram(), no_disk(), medium("Повышает энергопотребление в простое."),
        "До переподключения/перезагрузки. Меняется только runtime PM, системный suspend остаётся.");
    usb.conflict_group = "usb-runtime-pm";
    actions.push_back(std::move(usb));

    const std::string gnome = "https://github.com/GNOME/gsettings-desktop-schemas/blob/master/schemas/org.gnome.desktop.thumbnailers.gschema.xml.in";
    actions.push_back(option("gnome-no-thumbnailers", "GNOME: без внешних генераторов миниатюр",
        "org.gnome.desktop.thumbnailers disable-all=true; существующий кеш миниатюр сохраняется.",
        Kind::GSettings, {{"org.gnome.desktop.thumbnailers|disable-all", "true"}}, "GNOME", gnome,
        medium("Меньше работы декодеров при просмотре папок с медиа."), low("Не запускаются внешние thumbnailer-процессы."),
        medium("Меньше новых миниатюр в кеше."), medium("Превью части изображений/видео/документов исчезнет."),
        "Не удаляет файлы и существующие превью; встроенные миниатюры отдельных приложений могут сохраниться.", true));
    const std::string nautilus = "https://github.com/GNOME/nautilus/blob/main/data/org.gnome.nautilus.gschema.xml";
    actions.push_back(option("gnome-no-folder-counts", "GNOME Files: без подсчёта элементов папок",
        "org.gnome.nautilus.preferences show-directory-item-counts='never'.",
        Kind::GSettings, {{"org.gnome.nautilus.preferences|show-directory-item-counts", "'never'"}}, "GNOME", nautilus,
        medium("Меньше обращений к диску/сети для подсчёта файлов."), no_ram(), no_disk(),
        low("Files перестанет показывать число элементов папки."),
        "Только при наличии схемы Nautilus; сохраняется в пользовательском конфиге.", true));
    actions.push_back(option("gnome-local-recursive-search", "GNOME Files: рекурсивный поиск только локально",
        "org.gnome.nautilus.preferences recursive-search='local-only'.",
        Kind::GSettings, {{"org.gnome.nautilus.preferences|recursive-search", "'local-only'"}}, "GNOME", nautilus,
        medium("Избегает рекурсивного обхода удалённых каталогов."), no_ram(), no_disk(),
        medium("Поиск во вложенных папках сетевых ресурсов ограничивается."),
        "Если уже local-only, дополнительного эффекта не будет. Сохраняется между сеансами.", true));
    actions.push_back(option("kde-baloo-basic", "KDE Baloo: только базовая индексация",
        "baloofilerc / General / only basic indexing=true; основной индексатор не включается автоматически.",
        Kind::KConfig, {{"baloofilerc|General|only basic indexing", "true"}}, "KDE Plasma",
        "https://github.com/KDE/baloo/blob/master/src/lib/baloosettings.kcfg",
        medium("Меньше извлечения текстового содержимого и метаданных."),
        low("Может снизить нагрузку процессов индексатора."), medium("Новый индекс может расти медленнее; старые записи не очищаются."),
        medium("Поиск по содержимому файлов станет ограниченным; поиск по именам остаётся при работающем Baloo."),
        "Baloo перечитывает конфиг после перезапуска/входа в KDE. Уже сохранённый индекс не удаляется.", true));

    const std::string hypr = "https://github.com/hyprwm/hyprland-wiki/blob/main/content/configuring/core/config-options.md";
    actions.push_back(option("hypr-vfr", "Hyprland: экономия кадров в простое (VFR)",
        "debug:vfr=true — не перерисовывать неизменившийся экран без необходимости.",
        Kind::Hyprland, {{"debug:vfr", "true"}}, "Hyprland", hypr,
        medium("Меньше compositor/GPU работы на статичном рабочем столе."),
        no_ram(), no_disk(), low("Обычно визуально незаметно; при проблемах драйвера выполните откат."),
        "В большинстве конфигов уже включено. До reload/завершения сеанса.", true));
    actions.push_back(option("hypr-vrr-fullscreen", "Hyprland: VRR только для fullscreen",
        "misc:vrr=2 — Adaptive Sync для полноэкранных приложений на поддерживаемом дисплее.",
        Kind::Hyprland, {{"misc:vrr", "2"}}, "Hyprland", hypr,
        low("Меняет плавность вывода, не повышает FPS приложения."),
        no_ram(), no_disk(), medium("Возможны мерцание VRR и изменение потребления монитора."),
        "Нужен совместимый дисплей/драйвер. Настройка конкретного монитора может иметь приоритет. До reload.", true));
    actions.push_back(option("hypr-no-drag-animations", "Hyprland: без анимаций перемещения и resize",
        "misc:animate_manual_resizes=false и misc:animate_mouse_windowdragging=false.",
        Kind::Hyprland, {{"misc:animate_manual_resizes", "false"}, {"misc:animate_mouse_windowdragging", "false"}},
        "Hyprland", hypr, low("Может уменьшить работу compositor при resize/перетаскивании."),
        no_ram(), no_disk(), low("Изменение размера и перемещение станут без сглаживающих анимаций."),
        "Общие анимации окон сохраняются; если флаги уже false, выигрыша нет. До reload.", true));
    actions.push_back(option("hypr-opaque-windows", "Hyprland: непрозрачные окна",
        "Установить decoration active_opacity/inactive_opacity/fullscreen_opacity=1.0.",
        Kind::Hyprland, {{"decoration:active_opacity", "1.0"}, {"decoration:inactive_opacity", "1.0"}, {"decoration:fullscreen_opacity", "1.0"}},
        "Hyprland", hypr, low("Может уменьшить работу смешивания слоёв; эффект зависит от GPU и окон."),
        no_ram(), no_disk(), medium("Отключает общую прозрачность; отдельные window rules и прозрачность внутри приложения остаются."),
        "До reload. Не навязывает правила конкретным окнам и не меняет их конфиги.", true));

    auto service = [&](std::string id, std::string title, std::string description,
                       std::vector<std::string> units, std::string category, std::string source,
                       Impact ram, std::string consequence, bool user = false) {
        actions.push_back({std::move(id), std::move(title), std::move(description),
            low("Меньше фона только при запущенной службе и реальной активности."),
            std::move(ram), low("Данные, модели и загрузки не удаляются."), high(std::move(consequence)),
            std::move(source), user ? Kind::DisableUserUnits : Kind::DisableUnits, std::move(units), {},
            "ВЫКЛ восстанавливает исходные enabled/active состояния; прерванные задачи автоматически не возобновляются.",
            std::move(category), user});
    };
    service("disable-ollama", "Отключение фонового Ollama", "Остановить локальный сервер LLM, если он установлен как системная служба.",
        {"ollama.service"}, "Фоновые службы", "https://github.com/ollama/ollama",
        high("Может освободить память процесса и загруженных моделей; объём зависит от нагрузки."),
        "API Ollama станет недоступен, генерации будут прерваны.");
    service("disable-transmission", "Отключение Transmission daemon", "Остановить системный torrent-daemon.",
        {"transmission.service", "transmission-daemon.service"}, "Сетевые службы",
        "https://github.com/transmission/transmission", low("Освобождается память torrent-daemon."),
        "Скачивания, раздачи и RPC станут недоступны.");
    service("disable-syncthing", "Отключение пользовательского Syncthing", "Остановить синхронизацию файлов для текущего пользователя.",
        {"syncthing.service"}, "Фоновые службы", "https://docs.syncthing.net/users/autostart.html",
        medium("Освобождается память службы и её текущего сканирования."),
        "Синхронизация с другими устройствами остановится; расхождения будут накапливаться.", true);
    service("disable-kde-rdp", "KDE: отключение KRdp server", "Остановить RDP-сервер текущего сеанса Plasma, если установлен systemd unit.",
        {"app-org.kde.krdpserver.service", "plasma-krdp_server.service"}, "KDE Plasma", "https://github.com/KDE/krdp",
        low("Освобождается память демона при его работе."),
        "Удалённый вход и активный RDP-сеанс могут оборваться.", true);
    service("disable-wsdd", "Отключение обнаружения Windows-сетей WSD", "Остановить wsdd/wsdd2, сохранив сам сервер Samba.",
        {"wsdd.service", "wsdd2.service"}, "Сетевые службы", "https://github.com/christgau/wsdd",
        low("Небольшая экономия памяти WSD-демона."),
        "Машина может исчезнуть из раздела «Сеть» Windows; прямой SMB-доступ по адресу сохраняется.");
}
} // namespace hnight
