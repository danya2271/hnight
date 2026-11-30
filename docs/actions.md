# Каталог действий 0.2.0

74 конкретных действия. Полное описание, источник, ограничения и текущие значения:
`hnight show ID`. Значения impact показывают величину возможного эффекта;
направление (ускорение, экономия или регрессия) поясняется в описании.

| ID | Название | Производительность | ОЗУ | Диск | UX |
| --- | --- | --- | --- | --- | --- |
| `disable-cups` | Отключение печати (CUPS) | low | low | low | high |
| `disable-avahi` | Отключение Avahi / mDNS | low | low | low | medium |
| `disable-bluetooth` | Отключение Bluetooth | low | low | low | high |
| `disable-modemmanager` | Отключение мобильных модемов | low | low | low | medium |
| `disable-docker` | Отключение Docker и containerd | medium | medium | low | high |
| `disable-libvirt` | Отключение управления VM (libvirt) | low | medium | low | high |
| `disable-xrdp` | Отключение удалённого рабочего стола (xrdp) | low | low | low | high |
| `disable-sshd` | Отключение SSH-сервера | low | low | low | high |
| `disable-zerotier` | Отключение сети ZeroTier | low | low | low | high |
| `disable-geoclue` | Отключение геолокации (GeoClue) | low | low | low | medium |
| `disable-packagekit` | Отключение фонового PackageKit | low | medium | low | high |
| `disable-nic-tuning` | Отключение агрессивных настроек сетевой карты | medium | low | low | medium |
| `enable-irqbalance` | Распределение IRQ между ядрами (irqbalance) | medium | low | low | medium |
| `enable-logrotate` | Ротация логов по расписанию | low | low | medium | medium |
| `enable-fstrim` | Еженедельный TRIM для SSD | medium | low | low | low |
| `tcp-bbr` | TCP: congestion control BBR | medium | low | low | medium |
| `tcp-mtu-probing` | TCP: восстановление при PMTU black hole | low | low | low | low |
| `tcp-fastopen` | TCP Fast Open: клиент и сервер | low | low | low | medium |
| `disable-cups-browsed` | Отключение поиска сетевых принтеров | low | low | low | high |
| `disable-samba` | Отключение файлового сервера Samba | low | low | low | high |
| `disable-winbind` | Отключение Winbind / домена Windows | low | low | low | high |
| `disable-nfs-server` | Отключение NFS-сервера | low | low | low | high |
| `disable-rpcbind` | Отключение rpcbind | low | low | low | high |
| `disable-saned` | Отключение сетевого сканера SANE | low | low | low | high |
| `disable-colord` | Отключение управления цветовыми профилями | low | low | low | high |
| `disable-bolt` | Отключение менеджера Thunderbolt | low | low | low | high |
| `disable-fwupd-refresh` | Отключение фоновой проверки прошивок | low | low | low | high |
| `disable-snapd` | Отключение Snap runtime | low | low | low | high |
| `disable-flatpak-updates` | Отключение системных автообновлений Flatpak | low | low | low | high |
| `disable-nm-wait-online` | Сокращение ожидания NetworkManager при загрузке | low | low | low | high |
| `disable-networkd-wait-online` | Сокращение ожидания networkd при загрузке | low | low | low | high |
| `disable-locate-index` | Отключение индекса locate | low | low | low | high |
| `disable-gnome-remote` | GNOME: отключение удалённого рабочего стола | low | low | low | high |
| `disable-localsearch` | GNOME: отключение индекса файлов | low | low | low | high |
| `disable-kdeconnect` | Отключение KDE Connect | low | low | low | high |
| `cpu-performance` | CPU: governor performance | medium | low | low | medium |
| `cpu-schedutil` | CPU: адаптивный governor schedutil | medium | low | low | medium |
| `cpu-powersave` | CPU: governor powersave | medium | low | low | medium |
| `cpu-epp-performance` | CPU EPP: приоритет производительности | medium | low | low | medium |
| `cpu-epp-balanced` | CPU EPP: баланс производительности и энергии | medium | low | low | medium |
| `cpu-epp-power` | CPU EPP: экономия энергии | medium | low | low | medium |
| `intel-no-turbo` | Intel P-state: отключение Turbo Boost | high | low | low | medium |
| `cpu-no-boost` | CPUFreq: отключение boost | high | low | low | medium |
| `audio-powersave` | Intel HDA: энергосбережение аудиокодека | low | low | low | medium |
| `pcie-powersave` | PCIe ASPM: энергосбережение | low | low | low | medium |
| `pcie-performance` | PCIe ASPM: приоритет задержки | low | low | low | medium |
| `sata-link-power` | SATA: сбалансированное энергосбережение | low | low | low | medium |
| `usb-autosuspend` | USB: autosuspend без HID и накопителей | low | low | low | high |
| `nvme-no-apst` | NVMe: отключение APST для новых устройств | medium | low | low | medium |
| `io-nvme-none` | NVMe: планировщик none | medium | low | low | medium |
| `io-sata-deadline` | SATA: планировщик mq-deadline | medium | low | low | medium |
| `thp-madvise` | THP: большие страницы по запросу приложения | medium | medium | low | medium |
| `thp-defrag-defer` | THP: отложенная дефрагментация | medium | medium | low | low |
| `vm-zram` | zram: swappiness 150 | medium | medium | low | medium |
| `vm-disk-swap` | Дисковый swap: swappiness 10 | medium | medium | low | medium |
| `vm-zram-cluster` | zram: чтение swap по одной странице | medium | medium | low | medium |
| `vm-cache-retention` | Сохранение dentry/inode cache | medium | medium | low | medium |
| `vm-writeback-bounded` | Ограничение грязного кеша: 64/256 MiB | medium | medium | low | medium |
| `vm-map-count` | Лимит memory mappings для игр/IDE | medium | medium | low | medium |
| `vm-zone-reclaim-off` | NUMA: отключение локального zone reclaim | medium | medium | low | medium |
| `tcp-slow-start-idle` | TCP: без slow start после простоя | medium | medium | low | medium |
| `gnome-no-animations` | GNOME: отключение анимаций | medium | low | low | medium |
| `gnome-no-search-online` | GNOME: отключение внешних search providers | medium | low | low | medium |
| `gnome-no-recent` | GNOME: отключение истории недавних файлов | medium | low | low | medium |
| `gnome-no-event-sounds` | GNOME: отключение звуков интерфейса | medium | low | low | medium |
| `kde-no-animations` | KDE: мгновенные анимации KWin | medium | low | low | medium |
| `kde-no-blur` | KDE: отключение blur | medium | low | low | medium |
| `kde-no-background-contrast` | KDE: отключение фонового контраста | medium | low | low | medium |
| `kde-no-baloo` | KDE: отключение индексатора Baloo | medium | low | low | medium |
| `hypr-no-animations` | Hyprland: отключение анимаций | medium | low | low | medium |
| `hypr-no-blur` | Hyprland: отключение blur | medium | low | low | medium |
| `hypr-no-shadows` | Hyprland: отключение теней | medium | low | low | medium |
| `hypr-touchpad-typing` | Hyprland: блокировка тачпада при печати | medium | low | low | medium |
| `hypr-touchpad-tap` | Hyprland: касание тачпада как клик | medium | low | low | medium |

Системные настройки применяются с sudo, настройки desktop — из сеанса владельца без sudo.
Sysfs действует до reboot, Hyprland до reload/завершения сеанса. GSettings/KConfig
сохраняют пользовательский конфиг. Для каждой настройки исходные значения
сохраняются отдельно; подробности сроков действия находятся в README.

Службы сети, системной шины, входа и охлаждения не отключаются общим профилем.
Каждый пункт выбирается явно. Отключение проверок обновлений и сетевых служб
имеет собственные последствия UX, указанные в описании.
