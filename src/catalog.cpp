#include "hnight/core.hpp"

#include <algorithm>
#include <sstream>
#include <stdexcept>

namespace hnight {
namespace {
Impact low(std::string text) { return {"low", std::move(text)}; }
Impact medium(std::string text) { return {"medium", std::move(text)}; }
Impact high(std::string text) { return {"high", std::move(text)}; }
const std::string scripts = "danya2271/linux-arch-scripts";
Action service(std::string id, std::string title, std::string description,
               std::vector<std::string> units, Impact performance, Impact ram, Impact ux,
               std::string source = "Обнаружение systemd / документация соответствующей службы") {
    return {std::move(id), std::move(title), std::move(description), std::move(performance), std::move(ram),
            low("Почти без изменений; пакеты и данные сохраняются."), std::move(ux), std::move(source),
            Kind::DisableUnits, std::move(units), {}, "Mask предотвращает повторный запуск через socket/D-Bus. Undo восстанавливает предыдущее состояние."};
}
} // namespace

const std::vector<Action>& catalog() {
    static const std::vector<Action> actions = [] {
      std::vector<Action> items{
        service("disable-cups", "Отключение печати (CUPS)", "Остановить печать и автозапуск по socket/path. Подходит системе без принтеров.",
            {"cups.path", "cups.socket", "cups.service"}, low("Меньше фоновых пробуждений; заметно главным образом при печати."),
            low("Освобождается память демона CUPS."), high("Печать, в том числе с других машин, перестанет работать.")),
        service("disable-avahi", "Отключение Avahi / mDNS", "Отключить обнаружение локальных устройств и имён *.local.",
            {"avahi-daemon.socket", "avahi-daemon.service"}, low("Немного меньше multicast-трафика и пробуждений."),
            low("Освобождается память небольшого демона."), medium("Могут исчезнуть сетевые принтеры, устройства и имена *.local.")),
        service("disable-bluetooth", "Отключение Bluetooth", "Отключить Bluetooth, если беспроводная периферия не используется.",
            {"bluetooth.service"}, low("Меньше фоновой активности Bluetooth."), low("Освобождается память bluetoothd."),
            high("Bluetooth-наушники, клавиатуры и другие устройства отключатся.")),
        service("disable-modemmanager", "Отключение мобильных модемов", "Убрать обнаружение мобильных 3G/4G/5G-модемов.",
            {"ModemManager.service"}, low("Меньше опросов модемов и USB."), low("Освобождается память ModemManager."),
            medium("Мобильные модемы и некоторые GNSS-устройства станут недоступны.")),
        service("disable-docker", "Отключение Docker и containerd", "Остановить Docker, socket-активацию и общий runtime containerd.",
            {"docker.socket", "docker.service", "containerd.service"}, medium("Снижается фоновая активность; эффект зависит от контейнеров."),
            medium("Освобождается память демонов и остановленных контейнеров."),
            high("Контейнеры остановятся. containerd может использоваться Kubernetes и другими программами.")),
        service("disable-libvirt", "Отключение управления VM (libvirt)", "Остановить libvirt и связанные сокеты, virtlogd, virtlockd.",
            {"libvirtd-admin.socket", "libvirtd-ro.socket", "libvirtd.socket", "libvirtd.service",
             "virtqemud-admin.socket", "virtqemud-ro.socket", "virtqemud.socket", "virtqemud.service",
             "virtlogd-admin.socket", "virtlogd.socket", "virtlogd.service",
             "virtlockd-admin.socket", "virtlockd.socket", "virtlockd.service"},
            low("Меньше фоновой работы управления виртуализацией."),
            medium("Освобождается память управляющих демонов, но не обязательно работающих VM."),
            high("Управление VM станет недоступно. Сначала вручную завершите важные VM.")),
        service("disable-xrdp", "Отключение удалённого рабочего стола (xrdp)", "Отключить сервер удалённого рабочего стола.",
            {"xrdp.service", "xrdp-sesman.service"}, low("Меньше фоновой работы; существеннее при активных сеансах."),
            low("Освобождается память RDP-демонов."), high("Текущий RDP-сеанс может оборваться; удалённый вход будет закрыт.")),
        service("disable-sshd", "Отключение SSH-сервера", "Остановить входящие SSH-подключения. Локальный SSH-клиент сохраняется.",
            {"sshd.socket", "sshd.service", "ssh.socket", "ssh.service"}, low("Экономия CPU обычно минимальна."),
            low("Небольшая экономия памяти sshd."), high("Можно потерять удалённый доступ. Не применять из SSH-сеанса без резервного доступа.")),
        service("disable-zerotier", "Отключение сети ZeroTier", "Отключить виртуальную сеть ZeroTier.",
            {"zerotier-one.service"}, low("Меньше фонового сетевого обмена."),
            low("Освобождается память демона."), high("Маршруты и удалённые подключения через ZeroTier пропадут.")),
        service("disable-geoclue", "Отключение геолокации (GeoClue)", "Запретить автоматическое определение местоположения через GeoClue.",
            {"geoclue.service"}, low("Меньше фоновых запросов при использовании геолокации."),
            low("Небольшая экономия при активном демоне."), medium("Автоматический часовой пояс, карты и погода могут потерять геолокацию.")),
        service("disable-packagekit", "Отключение фонового PackageKit", "Отключить фоновый пакетный backend графических менеджеров.",
            {"packagekit.service"}, low("Меньше фоновых проверок пакетов."), medium("Память освобождается, если backend был запущен."),
            high("Discover/GNOME Software могут перестать управлять пакетами; pacman продолжит работать.")),
        service("disable-nic-tuning", "Отключение агрессивных настроек сетевой карты", "Отключить автоприменение ethtool-настроек из gaming-скрипта.",
            {"extreme-nic-tune.service"}, medium("Coalescing по умолчанию может снизить число IRQ и нагрузку CPU."),
            low("Заметной экономии памяти не ожидается."),
            medium("Текущие ethtool-настройки не меняются: для возврата драйверных значений перезагрузите систему."),
            scripts + "/linux-gaming-net-tweaks.sh"),
        {"enable-irqbalance", "Распределение IRQ между ядрами (irqbalance)", "При необходимости установить irqbalance и включить постоянную балансировку с учётом CPU/NUMA: интервал 10 с, порог улучшения 25%.",
            medium("Может улучшить сетевую/дисковую нагрузку на многоядерной машине."),
            low("Потребуется немного памяти для irqbalance."), low("При автоустановке пакет и зависимости займут место на диске."),
            medium("Сохраняет запреты CPU/IRQ; ручная affinity без запретов irqbalance может измениться."),
            scripts + "/configure_irqbalance.sh", Kind::EnableUnits, {"irqbalance.service"}, {},
            "Автоустановка: Arch (pacman), Debian/Ubuntu/Mint (apt-get). Отдельный systemd drop-in отключает oneshot/debug; остальные аргументы сохраняются. ВЫКЛ восстанавливает службу и удаляет профиль, оставляя пакет. Универсального максимума производительности нет; сравните реальную нагрузку."},
        {"enable-logrotate", "Ротация логов по расписанию", "Включить штатную ротацию логов по существующим /etc/logrotate.d правилам.",
            low("Фоновая нагрузка по расписанию; прямого ускорения обычно нет."),
            low("Кратковременное потребление памяти при ротации."),
            medium("Может ограничить рост логов, если правила включают rotate/compress."),
            medium("История логов сокращается в соответствии с уже настроенными правилами."),
            scripts + "/logrotate-setup.sh", Kind::EnableUnits, {"logrotate.timer"}, {},
            "Правила приложений и postrotate-команды не создаются автоматически."},
        {"enable-fstrim", "Еженедельный TRIM для SSD", "Включить штатный fstrim.timer для поддерживаемых SSD и файловых систем.",
            medium("Может сохранить скорость записи SSD при длительном использовании."),
            low("Практически без постоянного расхода ОЗУ."), low("Освобождает блоки на устройстве; df не изменится."),
            low("Кратковременная фоновая I/O-нагрузка; эффект зависит от SSD/FS."),
            "systemd fstrim.timer / util-linux", Kind::EnableUnits, {"fstrim.timer"}, {},
            "Проверьте поддержку discard. Немедленный полный TRIM не запускается."},
        {"tcp-bbr", "TCP: congestion control BBR", "Выбрать BBR для новых TCP-соединений, если алгоритм уже доступен в ядре.",
            medium("Возможен выигрыш пропускной способности на TCP-каналах с задержкой."),
            low("Потребление памяти зависит от числа соединений."),
            low("Прямого эффекта нет."), medium("UDP/игровой ping автоматически не ускоряется; результат зависит от сети."),
            scripts + "/linux-vds-net-tweaks.sh", Kind::Sysctl, {},
            {{"net.ipv4.tcp_congestion_control", "bbr"}},
            "Не загружает модули автоматически. Запускайте сравнительные сетевые тесты."},
        {"tcp-mtu-probing", "TCP: восстановление при PMTU black hole", "Включить tcp_mtu_probing=1 для обнаруженных проблем Path MTU.",
            low("Может восстановить TCP-передачу при сломанном PMTU; общего ускорения нет."),
            low("Прямого эффекта нет."), low("Прямого эффекта нет."),
            low("Поведение меняется для проблемных маршрутов."),
            scripts + "/linux-gaming-net-tweaks.sh", Kind::Sysctl, {},
            {{"net.ipv4.tcp_mtu_probing", "1"}}, "Полезно при диагностированной проблеме MTU."},
        {"tcp-fastopen", "TCP Fast Open: клиент и сервер", "Разрешить TCP Fast Open (tcp_fastopen=3); приложения должны поддерживать TFO.",
            low("Может сэкономить RTT при повторных соединениях совместимых приложений."),
            low("Эффект обычно невелик."), low("Прямого эффекта нет."),
            medium("Некоторые сети/middlebox несовместимы; возможны проблемы подключения."),
            scripts + "/linux-gaming-net-tweaks.sh", Kind::Sysctl, {},
            {{"net.ipv4.tcp_fastopen", "3"}}, "Экспериментальное сетевое действие; применяйте отдельно от других настроек."}
      };
      for (auto& item : items) {
          if (item.kind == Kind::Sysctl) item.category = "Сеть";
          if (item.id == "enable-fstrim" || item.id == "enable-logrotate") item.category = "Диски";
      }
      extend_catalog(items);
      extend_more_catalog(items);
      const std::map<std::string, std::vector<std::string>> groups{
          {"Устройства и печать", {"disable-cups", "disable-cups-browsed", "disable-bluetooth",
              "disable-modemmanager", "disable-saned", "disable-colord", "disable-bolt"}},
          {"Сетевые службы", {"disable-avahi", "disable-xrdp", "disable-sshd", "disable-zerotier",
              "disable-samba", "disable-winbind", "disable-nfs-server", "disable-rpcbind"}},
          {"Контейнеры и VM", {"disable-docker", "disable-libvirt"}},
          {"Обновления и пакеты", {"disable-packagekit", "disable-fwupd-refresh",
              "disable-snapd", "disable-flatpak-updates"}},
          {"Загрузка системы", {"disable-nm-wait-online", "disable-networkd-wait-online"}},
          {"Логи и индексация", {"enable-logrotate", "disable-locate-index"}},
          {"CPU", {"enable-irqbalance"}},
          {"Сеть и TCP", {"disable-nic-tuning"}},
          {"GNOME", {"disable-gnome-remote", "disable-localsearch"}},
          {"KDE Plasma", {"disable-kdeconnect"}}
      };
      for (auto& item : items) {
          if (item.id == "usb-autosuspend") item.conflict_group = "usb-runtime-pm";
          if (item.id == "sata-link-power") item.conflict_group = "sata-link-power";
          if (item.id == "io-sata-deadline") item.conflict_group = "sd-io-scheduler";
          if (item.category == "Службы") item.category = "Фоновые службы";
          if (item.category == "Сеть") item.category = "Сеть и TCP";
          if (item.category == "CPU и питание")
              item.category = item.id.starts_with("cpu-") || item.id.starts_with("intel-") ? "CPU" : "Энергосбережение";
          if (item.id.starts_with("gnome-")) item.category = "GNOME";
          if (item.id.starts_with("kde-")) item.category = "KDE Plasma";
          if (item.id.starts_with("hypr-")) item.category = "Hyprland";
          for (const auto& [category, ids] : groups)
              if (std::find(ids.begin(), ids.end(), item.id) != ids.end()) item.category = category;
      }
      return items;
    }();
    return actions;
}

const std::vector<std::string>& action_categories() {
    static const std::vector<std::string> categories{
        "CPU", "Энергосбережение", "Диски", "Память", "Сеть и TCP", "Сетевые службы",
        "Устройства и печать", "Контейнеры и VM", "Фоновые службы", "Обновления и пакеты",
        "Загрузка системы", "Логи и индексация", "GNOME", "KDE Plasma", "Hyprland"
    };
    return categories;
}

const Action& find_action(const std::string& id) {
    for (const auto& action : catalog()) if (action.id == id) return action;
    throw std::runtime_error("Неизвестное действие: " + id);
}

std::string describe(const Action& action) {
    std::ostringstream out;
    out << action.id << " — " << action.title << "\nКатегория: " << action.category
        << " · " << (action.user_scope ? "пользователь, без sudo" : "система, sudo") << '\n' << action.description << '\n';
    for (const auto& [label, impact] : std::vector<std::pair<std::string, Impact>>{
             {"Производительность", action.performance}, {"ОЗУ", action.ram}, {"Диск", action.disk}, {"UX", action.ux}})
        out << label << ": " << impact.level << " — " << impact.description << '\n';
    out << "Последствия: " << action.warning << "\nИсточник: " << action.source << '\n';
    out << parameter_report(action);
    return out.str();
}
} // namespace hnight
