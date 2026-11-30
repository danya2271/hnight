# Сторонние компоненты и источники идей

## FTXUI

Используется FTXUI **v7.0.3**, revision `f921fad208912747c17d129a8ef75ec7624b6eec`.
Исходники загружаются с `https://github.com/ArthurSonzogni/FTXUI` и проверяются по SHA-256
`00e1426f5b13d7748af44925768cca3bc4f64aa3b02e4c82567fd85716911a5b`.
Файл загрузки и закреплённые значения: `scripts/fetch-ftxui.sh`.

Лицензия FTXUI:

```
The MIT License

Copyright (c) 2019 Arthur Sonzogni.

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in
all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
THE SOFTWARE.
```

## linux-arch-scripts

Изучен репозиторий [danya2271/linux-arch-scripts](https://github.com/danya2271/linux-arch-scripts),
revision `be36dd461fefd4eb887e7d71ed442b01e0d48c49`. Реализация hnight написана отдельно;
скрипты не встраиваются и не запускаются. Происхождение каждого адаптированного действия
указано в каталоге, TUI и `hnight show ID`.

| Исходный файл | Использование в hnight |
| --- | --- |
| `configure_irqbalance.sh` | Автоустановка irqbalance через pacman/apt-get и отдельный обратимый systemd-профиль: постоянный режим, интервал 10 с, migrateval=4; ручные запреты IRQ/CPU сохраняются |
| `logrotate-setup.sh` | Включение штатного `logrotate.timer`, без пользовательского shell/postrotate |
| `linux-vds-net-tweaks.sh` | Отдельное действие BBR с проверкой доступности в ядре |
| `linux-gaming-net-tweaks.sh` | Отдельные MTU probing, TCP Fast Open, отключение автоприменения `extreme-nic-tune` |
| `setup_powersave_tweaks.sh` | Конкретные CPUFreq/EPP, PCIe ASPM, SATA link power и USB runtime PM с индивидуальным откатом |
| `setup_touchpad.sh` | Hyprland: disable_while_typing и tap-to-click |
| `setup_nvidia_oc.sh`, `brutal_install_dkms.sh` | Разгон/напряжения/MSR требуют конкретных пределов оборудования, универсальные значения не подставляются |
| `agentio.sh` | Установка стороннего ПО остаётся вне каталога оптимизаций |

Автоматически не перенесены глобальное увеличение сетевых буферов/лимитов, изменение
GRUB, напряжений, MSR, разгонных частот, принудительный ASPM и отключение flow control на всех NIC.
Для таких действий нужны профиль оборудования и отдельные измерения.

## Системный toolchain

`-static` включает также библиотеки C/C++ выбранного компилятора. Их лицензии
и требования к распространению берутся из используемого toolchain.
Исходники hnight, Makefile и объектные файлы в `build/` позволяют пересобрать/перелинковать
утилиту с другой сборкой системных библиотек. `make clean && CXX=... ./build.sh`
выбирает другой C++ toolchain; CMake для FTXUI учитывает стандартный `CXX` при первой конфигурации.
