# Key5Linux (x86_64)

**Key5Linux** — 64-битная операционная система на базе **Arch Linux** и ядра **Linux®**, оснащённая собственной графической оболочкой рабочего стола и набором встроенных приложений в стиле **ObsinOS** (**без использования LVGL**) с нативным движком рендеринга **`Key5GPU-64`** (аппаратное ускорение **Vulkan** + **64-битный цвет `RGBA16`**, 16 бит на канал × 4 канала).

Все оригинальные авторские права и лицензии **Linux** и **Arch Linux** полностью сохранены.

---

## Графический движок `Key5GPU-64` (GPU + 64-битный цвет)

Весь интерфейс рабочего стола и все приложения рендерятся через нативную C11-библиотеку [`key5linux/gpu/key5gpu64.c`](key5linux/gpu/key5gpu64.c) (`libkey5gpu64.so`, компиляция `-O3 -msse4.1 -ftree-vectorize -pthread`), заменяющую медленный CPU-рендеринг `нативным C-рендерером`/`Pillow`:

- **64-битный цвет (`64 bits per pixel`)**: каждый пиксель представлен 4×16-битными каналами (`VK_FORMAT_R16G16B16A16_UNORM` на GPU и `uint16_t[4]` `0..65535` на канал в тайловом буфере), включая 64-битную интерполяцию обоев, вертикальных градиентов, альфа-смешивания и сглаженных SDF-границ, с дизерингом **IGN (Interleaved Gradient Noise)** при выводе на 8-битные мониторы и прямой выгрузкой в честный **64-битный PNG** (`16-bit/channel RGBA`, `--screenshot64`).
- **Аппаратный GPU-конвейер на Arch Linux — Vulkan (единственный GPU-бэкенд)**: динамическая загрузка `libvulkan.so.1` (`vulkan-icd-loader` + драйверы `vulkan-radeon` / `vulkan-intel` / `vulkan-virtio` / `vulkan-swrast` из `mesa`) с рендерингом всего кадра UI за **1 инстансированный вызов `vkCmdDraw`** (SPIR-V SDF Uber-Shader, инстансы читаются напрямую из SSBO) в 64-битную цель `VK_FORMAT_R16G16B16A16_UNORM` с последующим resolve-проходом и IGN-дизерингом в RGBA8. Шейдеры — в [`key5linux/gpu/shaders/`](key5linux/gpu/shaders), прекомпилированный SPIR-V — в [`key5linux/gpu/key5gpu64_spirv.h`](key5linux/gpu/key5gpu64_spirv.h).
- **Многопоточный TBDR SIMD-движок (fallback при отсутствии Vulkan)**: пул потоков `pthread` с тайлами `64×64` в L1-кэше (`32 КБ` на тайл), отсечением перекрытых тайлов (**TBDR Opaque Occlusion Culling**) и пакетной 64-битной заливкой (`uint64_t`) внутренних полос.

---

## Возможности Key5Linux

- **Нативный C11-десктоп без python**: оконный менеджер, панель задач, 8 приложений и модалки —
  один бинарник `key5linux-desktop` (C11 + SDL2 + Key5GPU-64, шрифты stb_truetype в /usr/share/key5linux/assets/fonts).
- **Ядро Linux, урезанное на уровне исходников**: `linux-key5` собирается в CI из upstream-исходников поверх текущего конфигурации Arch с [`key5linux/kernel/config.fragment`](key5linux/kernel/config.fragment) — подсистемы, которых в этой ОС физически нет (Bluetooth, media/V4L2, hwmon, netfilter, RDMA/infiniband, staging, watchdog, KVM/Xen/Hyper-V, избыточные ФС и легаси-SCSI), **вырезаны `=n` полностью**: их нет ни в vmlinuz, ни в виде модулей. Всё, чем ОС пользуется — VT/терминал, serial-консоль, ext4/vfat/iso9660/squashfs/overlay, DRM Intel/AMD/NVIDIA, WiFi-стек, USB/HID, ALSA — гарантируется проверками в `build_kernel.sh`. Ядро кэшируется CI по хэшу конфига: обычные пуши не пересобирают его.
- **Основа Arch Linux (`x86_64`)**: полноценное окружение Arch Linux с `systemd`, `pacman`, `NetworkManager`, `iwd`, `dhcpcd`, подобранным набором прошивок `linux-firmware-*` (Intel/AMD(GCN+)/NVIDIA GPU, Realtek/Broadcom/MediaTek WiFi + современные Intel WiFi; без Atheros, «прочего», легаси-radeon pre-GCN и Bluetooth ради веса) и полным стеком GPU-драйверов (`mesa`, `libglvnd`, `vulkan-icd-loader`, `vulkan-intel`, `vulkan-radeon`, `vulkan-virtio`, `vulkan-swrast`, `xf86-video-*`) и компилятором **Clang + LLD + compiler-rt** (переиспользуют уже входящий в состав mesa `libLLVM`) поверх библиотек `gcc-libs`. Тестовая/аналитическая периферия тулчейна (llc/opt/llvm-инструменты, `c-index-test`, `libclang.so`, llvm-lit с python, perl, cc1/cc1plus из gcc, 32-битные и sanitizer-рантаймы) не распаковывается в rootfs — остаются только `clang`/`clang++`, `ld.lld`, builtins+CRT для `--rtlib=compiler-rt` и x86_64-заголовки (C++-заголовки gcc, `libcc1` и кросс-архитектурные заголовки clang также вырезаны — это C11-ОС); корректность набора каждый билд проверяется chroot-компиляцией реальной программы прямо из собранного rootfs. Из ядра удалены мёртвые для десктопа подсистемы (bluetooth-стек, RDMA/infiniband, isdn, pcmcia, LPT/parport, firewire, staging, speakup, легаси-PATA и ISA-звук, hamradio/can/nfc); root-шелл — `bash` вместо `zsh`. Командная строка ядра во всех загрузочных записях (syslinux/GRUB) дополнена `edd=off nowatchdog` — без EDD-пробинга BIOS, который на больших ISO и прошивках без ACPI подвешивает раннюю загрузку на десятки секунд. В загрузочном меню (10 секунд на выбор) есть две safe-записи с `noapic nolapic` — для ВМ и кастомных харнессов, чья прошивка вообще не отдаёт ACPI-таблицы (ядра таких машин виснут на дефолтной записи сразу после строки MCE): **safe mode (legacy VM / no ACPI)** — с serial-консолью для диагностики, и **safe mode (no serial console)** — совсем без COM1, для харнессов, чья эмуляция UART умирает посреди загрузки (тогда лог молчит, но загрузка видна на экране); CI каждую сборку проверяет загрузку такого «без-ACPI» компьютера (QEMU `pc,acpi=off`) как с дефолтной записью, так и в safe mode (`-O3`/`-flto`/SIMD).
- **Интернет как в Arch Linux через кнопку из ObsinOS**: кнопка сети в правом трее панели задач открывает окно **`Arch Linux Network`** с авто-подключением проводного Ethernet (`Auto DHCP`), сканированием точек доступа (`Scan Wi-Fi` через `nmcli` / `iwctl`), подключением к сетям WPA2/WPA3 и проверкой DNS + TLS HTTPS (`Test Internet`).
- **Рабочий стол полностью в стиле ObsinOS (без LVGL)**:
  - Перемещаемые окна с градиентным заголовком, сворачиванием (`_`), полноэкранным режимом (`[]` с кнопкой `+` сверху по центру для возврата) и плавной анимацией открытия.
  - Меню **Start (`Key5Linux`)** со списком приложений, управлением правами записи `Application root access...`, плитками **Live Tiles**, блокировкой, перезагрузкой и выключением.
  - **Control Center**, системный трей (`Дата/Время`, `BAT`, `SND ON/OFF`, кнопка сети `Ethernet / Wi-Fi`), контекстное меню ПКМ `Desktop shortcuts` и экран блокировки **`Key5Linux Locked`**.
  - 4 цветовые темы из ObsinOS (`Dark`, `Green`, `Amber`, `Mono`), регулировка яркости и громкости, смена и сохранение 64-битных обоев на диск (`~/.config/key5linux`).
- **8 встроенных приложений**:
  1. **Files** — файловый менеджер (`~/Key5Files` + просмотр системных лицензий Linux/Arch) с сессионным переключателем прав на создание/редактирование/удаление.
  2. **Notepad** — текстовый редактор с сохранением `NOTES.TXT`.
  3. **Terminal** — терминал **Key5Linux**, поддерживающий команды `help`, `ver`, `gpu`, `copyrights`, `mem`, `disk`, `dir`, `type`, `save`, `theme`, `lock`, а также любые команды оболочки Arch Linux.
  4. **Calculator** — калькулятор в фирменной палитре.
  5. **Snake** — классическая «Змейка» (`42×25`) с управлением стрелками, `WASD`, кликом по полю и экранным D-pad.
  6. **C Compiler** — встроенный безопасный интерпретатор подмножества C из ObsinOS **плюс** полноценная компиляция и запуск ISO C11 через системный **Clang** (`-O3 -flto`, LLD — фон, без фриза UI).
  7. **Settings** — системная сводка (версия `Key5Linux`, ядро Linux, статус `Key5GPU-64` и `64-bit RGBA16F`, ОЗУ, процессы/потоки, диск, копирайты Linux® и Arch Linux™) и настройки темы, звука, яркости и обоев.
  8. **Browser** — текстово-графический HTTP/HTTPS-браузер с проверкой сертификатов TLS.

---

## Сборка через GitHub Actions (`.github/workflows/build.yml`) и локально

Workflow [`.github/workflows/build.yml`](.github/workflows/build.yml) (адаптированный из `ObsinOS` под Arch Linux) разделён на быструю и полную проверки:

- **`desktop-tests` (~1 минута, параллельно)**: компилирует нативный движок `libkey5gpu64.so` и прогоняет все регрессионные тесты рабочего стола (`make -C key5linux gpu-lib test`).
- **`build-iso` (каждый push, тег `v*` и ручной запуск)**: генерирует 8-битное и **64-битное (`RGBA16`)** превью, собирает загрузочный **`key5linux.iso`** через `mkarchiso` в контейнере `archlinux:latest` (сжатие `zstd` — быстрая сборка и быстрая распаковка при загрузке), проверяет загрузку ISO в `QEMU` (`key5linux/tools/qemu_boot_smoke.sh`) и публикует артефакт **`key5linux-boot-images`** (`key5linux.iso` + превью) — артефакт доступен прямо на каждом push-ране. ISO — гибридный образ: он пишется на флешку напрямую (`dd`/Rufus/Ventoy), отдельный `.img` не нужен.

Устаревшие прогоны одной ветки автоматически отменяются (`concurrency`).

### Локальные команды

```bash
# Сборка libkey5gpu64.so, запуск тестов и генерация 64-битного PNG (16 бит/канал RGBA)
make -C key5linux all

# Сборка загрузочных key5linux.iso и key5linux.img (внутри контейнера Arch Linux)
docker run --rm --privileged -v "$PWD:/workspace" -w /workspace archlinux:latest \
  bash key5linux/tools/build_archiso.sh

# Запуск в QEMU с ускорением VirtIO-GPU
qemu-system-x86_64 -cdrom key5linux.iso -m 2048M -nic user,model=e1000 -vga virtio
```

---

## Авторские права и лицензии (Linux® и Arch Linux™)

Подробная информация приведена в файле [`COPYRIGHTS.md`](COPYRIGHTS.md):

- **Linux® Kernel**: Copyright © 1991–2026 Linus Torvalds и участники разработки ядра Linux (`SPDX-License-Identifier: GPL-2.0 WITH Linux-syscall-note`). Оригинальные файлы ядра сохранены в корне репозитория: [`COPYING`](COPYING), [`CREDITS`](CREDITS), [`LICENSES/`](LICENSES/), [`MAINTAINERS`](MAINTAINERS), [`README`](README). Linux® является зарегистрированным товарным знаком Linus Torvalds.
- **Arch Linux™**: Copyright © 2002–2026 Judd Vinet, Aaron Griffin, Levente Polyák и команда разработчиков Arch Linux (`archiso` — `GPL-3.0-or-later`; системные пакеты распространяются по своим оригинальным открытым лицензиям в `/usr/share/licenses/`).
