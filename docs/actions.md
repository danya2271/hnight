# Каталог действий 0.1.0

`low`, `medium`, `high` оценивают возможную величину эффекта. Изменение может
дать выигрыш или ухудшение в зависимости от задачи; подробности показываются
командой `hnight show ID` и в TUI. Измерение текущей памяти cgroup — наблюдение,
а не гарантированная будущая экономия. Работу контейнеров/VM надо оценивать отдельно.

| ID | Короткое описание | Производительность | ОЗУ | Диск | UX / последствия |
| --- | --- | --- | --- | --- | --- |
| `disable-cups` | Печать, включая socket/path | low | low: экономия демона | low | high: печать недоступна |
| `disable-avahi` | mDNS / DNS-SD | low | low: экономия | low | medium: нет *.local и автообнаружения |
| `disable-bluetooth` | Bluetooth | low | low: экономия | low | high: периферия отключается |
| `disable-modemmanager` | Мобильные модемы | low | low: экономия | low | medium: нет управления модемами |
| `disable-docker` | Docker + socket + containerd | medium: зависит от нагрузки | medium: экономия | low: образы сохраняются | high: контейнеры останавливаются, общий containerd недоступен |
| `disable-libvirt` | Монолитные/модульные libvirt units и сокеты | low | medium: экономия демонов | low: VM-диски сохраняются | high: управление VM недоступно; VM не обязательно остановлены |
| `disable-xrdp` | RDP-сервер и session manager | low | low: экономия | low | high: возможна потеря сеанса |
| `disable-sshd` | SSH server service/socket | low | low: экономия | low | high: потеря удалённого доступа |
| `disable-zerotier` | Виртуальная сеть ZeroTier | low | low: экономия | low | high: маршруты исчезают |
| `disable-geoclue` | Геолокация GeoClue | low | low: экономия | low | medium: приложения теряют геолокацию |
| `disable-packagekit` | Пакетный backend GUI | low | medium: экономия при активном backend | low | high: управление пакетами из GUI может сломаться |
| `disable-nic-tuning` | Убрать автоприменение extreme ethtool | medium: возможное снижение IRQ/CPU после reboot | low | low | medium: текущие ethtool-параметры сохраняются до перезагрузки |
| `enable-irqbalance` | Распределять IRQ между CPU | medium: возможный выигрыш | low: дополнительный демон | low | medium: конфликт с CPU pinning/isolation |
| `enable-logrotate` | Штатная ротация по существующим правилам | low: фоновая нагрузка | low | medium: ограничение роста | medium: сокращается история логов |
| `enable-fstrim` | Штатный периодический TRIM | medium: потенциальная поддержка скорости SSD | low | low: место в df не меняется | low: фоновый I/O, только при поддержке SSD/FS |
| `tcp-bbr` | BBR для новых TCP-соединений | medium: зависит от сети | low | low | medium: не ускоряет UDP автоматически |
| `tcp-mtu-probing` | PMTU black hole detection | low: помогает при проблемном PMTU | low | low | low: меняются проблемные TCP-маршруты |
| `tcp-fastopen` | TFO client/server при поддержке приложения | low: возможно сокращение RTT | low | low | medium: возможна несовместимость сетей |
| `manual-hardware` | Справка по ASPM/undervolt/OC/MSR | high: эффект и нестабильность | low | high: возможные I/O-сбои | high: требуется отдельная проверка оборудования |

Сетевые sysctl применяются независимо, без рестарта NetworkManager и без `sysctl --system`.
BBR требует наличия `bbr` в `net.ipv4.tcp_available_congestion_control`; модули
автоматически не подгружаются. Новая дисциплина очереди существующим NIC не навязывается.

Не предлагается отключать NetworkManager/dhcpcd, systemd-timesyncd, dbus, polkit,
udev, logind, display manager, охлаждение и аппаратные защитные службы.
Выгода от них без знания сценария использования не установлена.
