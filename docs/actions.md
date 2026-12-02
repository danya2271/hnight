# Каталог действий 0.3.0

98 действий сгруппированы по категориям. В TUI доступны меню
категорий, режим «Все» с заголовками групп и поиск по названию/id.
`hnight show ID` показывает полный impact, источник и ограничения.
Ошибка одного действия не останавливает остальные; пропуск оставшейся очереди
выполняется только по запросу остановки пользователя.

Поддерживаемые параметры задаются в TUI через `e`/«Настроить» или CLI через
`--set KEY=VALUE`. Для sysfs доступен повтор при загрузке; рецепты и baseline
отката хранятся отдельно в `/var/lib/hnight`.


## CPU

| ID | Название | Производительность | ОЗУ | Диск | UX |
| --- | --- | --- | --- | --- | --- |
| `enable-irqbalance` | Распределение IRQ между ядрами (irqbalance) | medium | low | low | medium |
| `cpu-performance` | CPU: governor performance | medium | low | low | medium |
| `cpu-schedutil` | CPU: адаптивный governor schedutil | medium | low | low | medium |
| `cpu-powersave` | CPU: governor powersave | medium | low | low | medium |
| `cpu-epp-performance` | CPU EPP: приоритет производительности | medium | low | low | medium |
| `cpu-epp-balanced` | CPU EPP: баланс производительности и энергии | medium | low | low | medium |
| `cpu-epp-power` | CPU EPP: экономия энергии | medium | low | low | medium |
| `intel-no-turbo` | Intel P-state: отключение Turbo Boost | high | low | low | medium |
| `cpu-no-boost` | CPUFreq: отключение boost | high | low | low | medium |
| `cpu-epp-balanced-power` | CPU EPP: баланс с приоритетом экономии | medium | low | low | medium |

## Энергосбережение

| ID | Название | Производительность | ОЗУ | Диск | UX |
| --- | --- | --- | --- | --- | --- |
| `audio-powersave` | Intel HDA: энергосбережение аудиокодека | low | low | low | medium |
| `pcie-powersave` | PCIe ASPM: энергосбережение | low | low | low | medium |
| `pcie-performance` | PCIe ASPM: приоритет задержки | low | low | low | medium |
| `usb-autosuspend` | USB: autosuspend без HID и накопителей | low | low | low | high |
| `usb-no-autosuspend` | USB: без autosuspend периферии | low | low | low | medium |

## Диски

| ID | Название | Производительность | ОЗУ | Диск | UX |
| --- | --- | --- | --- | --- | --- |
| `enable-fstrim` | Еженедельный TRIM для SSD | medium | low | low | low |
| `sata-link-power` | SATA: сбалансированное энергосбережение | low | low | low | medium |
| `nvme-no-apst` | NVMe: отключение APST для новых устройств | medium | low | low | medium |
| `io-nvme-none` | NVMe: планировщик none | medium | low | low | medium |
| `io-sata-deadline` | SATA: планировщик mq-deadline | medium | low | low | medium |
| `io-ssd-readahead` | SSD: read-ahead 128 KiB | medium | low | low | medium |
| `io-hdd-readahead` | HDD: read-ahead 1024 KiB | medium | medium | low | medium |
| `io-hdd-bfq` | HDD: отзывчивый планировщик BFQ | medium | low | low | medium |
| `sata-link-performance` | SATA: без сна канала | low | low | low | medium |

## Память

| ID | Название | Производительность | ОЗУ | Диск | UX |
| --- | --- | --- | --- | --- | --- |
| `thp-madvise` | THP: большие страницы по запросу приложения | medium | medium | low | medium |
| `thp-defrag-defer` | THP: отложенная дефрагментация | medium | medium | low | low |
| `vm-zram` | zram: swappiness 150 | medium | medium | low | medium |
| `vm-disk-swap` | Дисковый swap: swappiness 10 | medium | medium | low | medium |
| `vm-zram-cluster` | zram: чтение swap по одной странице | medium | medium | low | medium |
| `vm-cache-retention` | Сохранение dentry/inode cache | medium | medium | low | medium |
| `vm-writeback-bounded` | Ограничение грязного кеша: 64/256 MiB | medium | medium | low | medium |
| `vm-map-count` | Лимит memory mappings для игр/IDE | medium | medium | low | medium |
| `vm-zone-reclaim-off` | NUMA: отключение локального zone reclaim | medium | medium | low | medium |
| `fs-inotify-ide` | IDE: больше наблюдателей файлов inotify | low | medium | low | low |
| `fs-aio-capacity` | VM и базы: лимит Linux AIO 1048576 | low | low | low | low |
| `vm-no-proactive-compaction` | Память: без фоновой proactive compaction | medium | medium | low | medium |
| `vm-reclaim-headroom` | Память: больший запас для фонового reclaim | medium | medium | low | medium |

## Сеть и TCP

| ID | Название | Производительность | ОЗУ | Диск | UX |
| --- | --- | --- | --- | --- | --- |
| `disable-nic-tuning` | Отключение агрессивных настроек сетевой карты | medium | low | low | medium |
| `tcp-bbr` | TCP: congestion control BBR | medium | low | low | medium |
| `tcp-mtu-probing` | TCP: восстановление при PMTU black hole | low | low | low | low |
| `tcp-fastopen` | TCP Fast Open: клиент и сервер | low | low | low | medium |
| `tcp-slow-start-idle` | TCP: без slow start после простоя | medium | medium | low | medium |
| `net-ecn` | TCP: ECN с автоматическим fallback | medium | low | low | medium |

## Сетевые службы

| ID | Название | Производительность | ОЗУ | Диск | UX |
| --- | --- | --- | --- | --- | --- |
| `disable-avahi` | Отключение Avahi / mDNS | low | low | low | medium |
| `disable-xrdp` | Отключение удалённого рабочего стола (xrdp) | low | low | low | high |
| `disable-sshd` | Отключение SSH-сервера | low | low | low | high |
| `disable-zerotier` | Отключение сети ZeroTier | low | low | low | high |
| `disable-samba` | Отключение файлового сервера Samba | low | low | low | high |
| `disable-winbind` | Отключение Winbind / домена Windows | low | low | low | high |
| `disable-nfs-server` | Отключение NFS-сервера | low | low | low | high |
| `disable-rpcbind` | Отключение rpcbind | low | low | low | high |
| `disable-transmission` | Отключение Transmission daemon | low | low | low | high |
| `disable-wsdd` | Отключение обнаружения Windows-сетей WSD | low | low | low | high |

## Устройства и печать

| ID | Название | Производительность | ОЗУ | Диск | UX |
| --- | --- | --- | --- | --- | --- |
| `disable-cups` | Отключение печати (CUPS) | low | low | low | high |
| `disable-bluetooth` | Отключение Bluetooth | low | low | low | high |
| `disable-modemmanager` | Отключение мобильных модемов | low | low | low | medium |
| `disable-cups-browsed` | Отключение поиска сетевых принтеров | low | low | low | high |
| `disable-saned` | Отключение сетевого сканера SANE | low | low | low | high |
| `disable-colord` | Отключение управления цветовыми профилями | low | low | low | high |
| `disable-bolt` | Отключение менеджера Thunderbolt | low | low | low | high |

## Контейнеры и VM

| ID | Название | Производительность | ОЗУ | Диск | UX |
| --- | --- | --- | --- | --- | --- |
| `disable-docker` | Отключение Docker и containerd | medium | medium | low | high |
| `disable-libvirt` | Отключение управления VM (libvirt) | low | medium | low | high |

## Фоновые службы

| ID | Название | Производительность | ОЗУ | Диск | UX |
| --- | --- | --- | --- | --- | --- |
| `disable-geoclue` | Отключение геолокации (GeoClue) | low | low | low | medium |
| `disable-ollama` | Отключение фонового Ollama | low | high | low | high |
| `disable-syncthing` | Отключение пользовательского Syncthing | low | medium | low | high |

## Обновления и пакеты

| ID | Название | Производительность | ОЗУ | Диск | UX |
| --- | --- | --- | --- | --- | --- |
| `disable-packagekit` | Отключение фонового PackageKit | low | medium | low | high |
| `disable-fwupd-refresh` | Отключение фоновой проверки прошивок | low | low | low | high |
| `disable-snapd` | Отключение Snap runtime | low | low | low | high |
| `disable-flatpak-updates` | Отключение системных автообновлений Flatpak | low | low | low | high |

## Загрузка системы

| ID | Название | Производительность | ОЗУ | Диск | UX |
| --- | --- | --- | --- | --- | --- |
| `disable-nm-wait-online` | Сокращение ожидания NetworkManager при загрузке | low | low | low | high |
| `disable-networkd-wait-online` | Сокращение ожидания networkd при загрузке | low | low | low | high |

## Логи и индексация

| ID | Название | Производительность | ОЗУ | Диск | UX |
| --- | --- | --- | --- | --- | --- |
| `enable-logrotate` | Ротация логов по расписанию | low | low | medium | medium |
| `disable-locate-index` | Отключение индекса locate | low | low | low | high |

## GNOME

| ID | Название | Производительность | ОЗУ | Диск | UX |
| --- | --- | --- | --- | --- | --- |
| `disable-gnome-remote` | GNOME: отключение удалённого рабочего стола | low | low | low | high |
| `disable-localsearch` | GNOME: отключение индекса файлов | low | low | low | high |
| `gnome-no-animations` | GNOME: отключение анимаций | medium | low | low | medium |
| `gnome-no-search-online` | GNOME: отключение внешних search providers | medium | low | low | medium |
| `gnome-no-recent` | GNOME: отключение истории недавних файлов | medium | low | low | medium |
| `gnome-no-event-sounds` | GNOME: отключение звуков интерфейса | medium | low | low | medium |
| `gnome-no-thumbnailers` | GNOME: без внешних генераторов миниатюр | medium | low | medium | medium |
| `gnome-no-folder-counts` | GNOME Files: без подсчёта элементов папок | medium | low | low | low |
| `gnome-local-recursive-search` | GNOME Files: рекурсивный поиск только локально | medium | low | low | medium |

## KDE Plasma

| ID | Название | Производительность | ОЗУ | Диск | UX |
| --- | --- | --- | --- | --- | --- |
| `disable-kdeconnect` | Отключение KDE Connect | low | low | low | high |
| `kde-no-animations` | KDE: мгновенные анимации KWin | medium | low | low | medium |
| `kde-no-blur` | KDE: отключение blur | medium | low | low | medium |
| `kde-no-background-contrast` | KDE: отключение фонового контраста | medium | low | low | medium |
| `kde-no-baloo` | KDE: отключение индексатора Baloo | medium | low | low | medium |
| `kde-baloo-basic` | KDE Baloo: только базовая индексация | medium | low | medium | medium |
| `disable-kde-rdp` | KDE: отключение KRdp server | low | low | low | high |

## Hyprland

| ID | Название | Производительность | ОЗУ | Диск | UX |
| --- | --- | --- | --- | --- | --- |
| `hypr-no-animations` | Hyprland: отключение анимаций | medium | low | low | medium |
| `hypr-no-blur` | Hyprland: отключение blur | medium | low | low | medium |
| `hypr-no-shadows` | Hyprland: отключение теней | medium | low | low | medium |
| `hypr-touchpad-typing` | Hyprland: блокировка тачпада при печати | medium | low | low | medium |
| `hypr-touchpad-tap` | Hyprland: касание тачпада как клик | medium | low | low | medium |
| `hypr-vfr` | Hyprland: экономия кадров в простое (VFR) | medium | low | low | low |
| `hypr-vrr-fullscreen` | Hyprland: VRR только для fullscreen | low | low | low | medium |
| `hypr-no-drag-animations` | Hyprland: без анимаций перемещения и resize | low | low | low | low |
| `hypr-opaque-windows` | Hyprland: непрозрачные окна | low | low | low | medium |

Системные параметры требуют sudo; desktop-настройки выполняются без sudo в сеансе владельца.
Sysfs действует до reboot, Hyprland — до reload/завершения сеанса.
Полные сроки действия и правила отката описаны в README.
