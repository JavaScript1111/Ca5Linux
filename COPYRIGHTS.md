# Key5Linux — Copyrights, Licenses, and Upstream Attribution

**Key5Linux** is an independent operating system distribution built upon **Arch Linux** and the **Linux® Kernel**, featuring a custom desktop environment and application suite modeled after ObsinOS.

All upstream copyrights, licenses, and author attributions of **Linux** and **Arch Linux** remain intact and in full force.

---

## 1. Linux® Kernel Copyrights and License

- **Copyright**: Copyright © 1991–2026 Linus Torvalds and the Linux Kernel contributors.
- **License**: `SPDX-License-Identifier: GPL-2.0 WITH Linux-syscall-note` (GNU General Public License version 2 only, with the explicit Linux syscall exception, plus component-specific licenses documented in the kernel tree).
- **Preserved Repository Files**:
  - [`COPYING`](COPYING) — Linux Kernel license declaration
  - [`CREDITS`](CREDITS) — Partial list of contributors to the Linux Kernel
  - [`LICENSES/`](LICENSES/) — Full SPDX license and exception texts (`LICENSES/preferred/GPL-2.0`, `LICENSES/exceptions/Linux-syscall-note`, and others)
  - [`MAINTAINERS`](MAINTAINERS) — Linux Kernel subsystem maintainers
  - [`README`](README) — Upstream Linux Kernel overview and documentation index
- **Trademark Notice**: Linux® is the registered trademark of Linus Torvalds in the U.S. and other countries.

---

## 2. Arch Linux™ Copyrights and License

- **Copyright**:
  - Copyright © 2002–2007 Judd Vinet <jvinet@zeroflux.org>
  - Copyright © 2007–2020 Aaron Griffin <aaron@archlinux.org>
  - Copyright © 2020–2026 Levente Polyák <anthraxx@archlinux.org> and the Arch Linux Development Team / Contributors.
- **`archiso` Build Tooling & Live Profile Base**:
  - Copyright © 2006–2026 Arch Linux Contributors (`SPDX-License-Identifier: GPL-3.0-or-later`).
- **System Packages**:
  - All packages installed from the official Arch Linux repositories (`core`, `extra`) into the **Key5Linux** live and installed images retain their original upstream copyrights and open-source licenses under `/usr/share/licenses/` inside the image.
- **Trademark & Derivative Notice**:
  - Arch Linux™ and the Arch Linux logo are recognized trademarks of Arch Linux.
  - **Key5Linux** is an independent custom derivative built on Arch Linux and is not officially endorsed by or affiliated with the Arch Linux project.

---

## 3. Key5Linux Desktop & Build Suite

- **OS Name**: `Key5Linux`
- **Desktop Interface (`key5linux/desktop/`)**: Native Arch Linux desktop environment and built-in applications (`Files`, `Notepad`, `Terminal`, `Calculator`, `Snake`, `C Compiler`, `Settings`, `Browser`) built with Python 3 + SDL2 (`pygame`) + Pillow (without LVGL), faithfully reproducing the ObsinOS Fluent desktop workflow on Arch Linux.
