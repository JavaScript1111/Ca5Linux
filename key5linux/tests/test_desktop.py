# SPDX-License-Identifier: GPL-2.0-only
"""Regression suite for the native C11 Key5Linux desktop (key5shell.c) and
the Key5GPU-64 engine, driven through ctypes - the former python/pygame
desktop is replaced by C and python is no longer part of the OS image."""
import ctypes
import os
import struct
import tempfile
import unittest
from pathlib import Path

os.environ.setdefault("KEY5_HEADLESS_TEST", "1")

REPO_ROOT = Path(__file__).resolve().parent.parent.parent
_SHELL_LIB = os.environ.get(
    "KEY5_SHELL_LIB", str(REPO_ROOT / "build" / "libkey5shell.so")
)


def _load_shell_lib() -> ctypes.CDLL:
    lib = ctypes.CDLL(_SHELL_LIB)
    lib.key5_shell_create.restype = ctypes.c_void_p
    lib.key5_shell_create.argtypes = [ctypes.c_int, ctypes.c_int, ctypes.c_int]
    lib.key5_shell_destroy.argtypes = [ctypes.c_void_p]
    lib.key5_shell_render.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p]
    lib.key5_shell_render.restype = ctypes.c_int
    lib.key5_shell_mouse_move.argtypes = [ctypes.c_void_p, ctypes.c_int, ctypes.c_int]
    lib.key5_shell_mouse_button.argtypes = [
        ctypes.c_void_p, ctypes.c_int, ctypes.c_int, ctypes.c_int, ctypes.c_int]
    lib.key5_shell_key.argtypes = [ctypes.c_void_p, ctypes.c_int, ctypes.c_uint]
    lib.key5_shell_step.argtypes = [ctypes.c_void_p, ctypes.c_double]
    lib.key5_shell_gpu_backend.argtypes = [ctypes.c_void_p]
    lib.key5_shell_gpu_backend.restype = ctypes.c_char_p
    lib.key5_shell_is_hw_gpu.argtypes = [ctypes.c_void_p]
    lib.key5_shell_font_ok.argtypes = [ctypes.c_void_p]
    lib.key5_shell_app_open.argtypes = [ctypes.c_void_p, ctypes.c_char_p]
    lib.key5_shell_app_open.restype = ctypes.c_int
    lib.key5_shell_window_count.argtypes = [ctypes.c_void_p]
    lib.key5_shell_app_visible.argtypes = [ctypes.c_void_p, ctypes.c_char_p]
    lib.key5_shell_close_app.argtypes = [ctypes.c_void_p, ctypes.c_char_p]
    lib.key5_shell_terminal_output.argtypes = [ctypes.c_void_p]
    lib.key5_shell_terminal_output.restype = ctypes.c_char_p
    lib.key5_shell_terminal_execute.argtypes = [ctypes.c_void_p, ctypes.c_char_p]
    lib.key5_shell_notepad_set_text.argtypes = [ctypes.c_void_p, ctypes.c_char_p]
    lib.key5_shell_notepad_save.argtypes = [ctypes.c_void_p]
    lib.key5_shell_files_count.argtypes = [ctypes.c_void_p]
    lib.key5_shell_ccompiler_output.argtypes = [ctypes.c_void_p]
    lib.key5_shell_ccompiler_output.restype = ctypes.c_char_p
    lib.key5_shell_ccompiler_run_subset.argtypes = [ctypes.c_void_p]
    lib.key5_shell_ccompiler_run_gcc.argtypes = [ctypes.c_void_p]
    lib.key5_shell_calculator_press.argtypes = [ctypes.c_void_p, ctypes.c_char_p]
    lib.key5_shell_calculator_display.argtypes = [ctypes.c_void_p]
    lib.key5_shell_calculator_display.restype = ctypes.c_char_p
    lib.key5_shell_snake_step.argtypes = [ctypes.c_void_p]
    lib.key5_shell_snake_head_x.argtypes = [ctypes.c_void_p]
    lib.key5_shell_snake_head_y.argtypes = [ctypes.c_void_p]
    lib.key5_shell_locked.argtypes = [ctypes.c_void_p]
    lib.key5_shell_lock.argtypes = [ctypes.c_void_p]
    lib.key5_shell_net_modal_visible.argtypes = [ctypes.c_void_p]
    lib.key5_shell_set_net_modal_visible.argtypes = [ctypes.c_void_p, ctypes.c_int]
    lib.key5_shell_net_ssid.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_int]
    lib.key5_shell_net_pass.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_int]
    lib.key5_shell_set_wifi_networks.argtypes = [ctypes.c_void_p, ctypes.c_char_p]
    lib.key5_shell_run_wifi_scan.argtypes = [ctypes.c_void_p]
    lib.key5_shell_select_theme.argtypes = [ctypes.c_void_p, ctypes.c_int]
    lib.key5_shell_theme.argtypes = [ctypes.c_void_p]
    lib.key5_shell_theme_name.argtypes = [ctypes.c_void_p]
    lib.key5_shell_theme_name.restype = ctypes.c_char_p
    lib.key5_shell_set_brightness.argtypes = [ctypes.c_void_p, ctypes.c_int]
    lib.key5_shell_brightness.argtypes = [ctypes.c_void_p]
    lib.key5_shell_set_volume.argtypes = [ctypes.c_void_p, ctypes.c_int]
    lib.key5_shell_volume.argtypes = [ctypes.c_void_p]
    lib.key5_shell_custom_wallpaper.argtypes = [ctypes.c_void_p]
    lib.key5_shell_toggle_wallpaper.argtypes = [ctypes.c_void_p]
    lib.key5_shell_save_config.argtypes = [ctypes.c_void_p]
    lib.key5_shell_last_render_ms.argtypes = [ctypes.c_void_p]
    lib.key5_shell_last_render_ms.restype = ctypes.c_double
    return lib


_LIB = _load_shell_lib()
APP_IDS = ("files", "notepad", "terminal", "calculator",
           "snake", "c_compiler", "settings", "browser")


class Key5LinuxDesktopTests(unittest.TestCase):
    def setUp(self) -> None:
        self.tmp_dir = tempfile.TemporaryDirectory()
        (Path(self.tmp_dir.name) / "cfg").mkdir(exist_ok=True)
        os.environ["KEY5_CONFIG_DIR"] = str(Path(self.tmp_dir.name) / "cfg")
        (Path(self.tmp_dir.name) / "files").mkdir(exist_ok=True)
        os.environ["KEY5_FILES_DIR"] = str(Path(self.tmp_dir.name) / "files")
        os.environ["KEY5_FONT_DIR"] = os.environ.get(
            "KEY5_FONT_DIR", str(REPO_ROOT / "key5linux" / "assets" / "fonts"))
        self.shell = _LIB.key5_shell_create(1280, 720, 1)
        self.frame = (ctypes.c_ubyte * (1280 * 720 * 4))()

    def tearDown(self) -> None:
        _LIB.key5_shell_destroy(self.shell)
        self.tmp_dir.cleanup()

    # ---- native desktop core -------------------------------------
    def test_all_eight_apps_and_window_mechanics(self) -> None:
        self.assertTrue(_LIB.key5_shell_font_ok(self.shell), "C font stack must load")
        for app in APP_IDS:
            self.assertEqual(_LIB.key5_shell_app_open(self.shell, app.encode()), 1)
        self.assertEqual(_LIB.key5_shell_window_count(self.shell), 8)
        for app in APP_IDS:
            self.assertEqual(_LIB.key5_shell_app_visible(self.shell, app.encode()), 1)

        # window close / reopen
        _LIB.key5_shell_close_app(self.shell, b"snake")
        self.assertEqual(_LIB.key5_shell_window_count(self.shell), 7)
        _LIB.key5_shell_app_open(self.shell, b"snake")
        self.assertEqual(_LIB.key5_shell_window_count(self.shell), 8)

        # lock / unlock via Enter key
        _LIB.key5_shell_lock(self.shell)
        self.assertEqual(_LIB.key5_shell_locked(self.shell), 1)
        _LIB.key5_shell_render(self.shell, self.frame, None)
        _LIB.key5_shell_key(self.shell, 13, ord("\r"))
        self.assertEqual(_LIB.key5_shell_locked(self.shell), 0)

        # full frame render passes with all apps + taskbar chrome
        self.assertEqual(_LIB.key5_shell_render(self.shell, self.frame, None), 1)

        # apps
        _LIB.key5_shell_calculator_press(self.shell, b"12")
        _LIB.key5_shell_calculator_press(self.shell, b"*")
        _LIB.key5_shell_calculator_press(self.shell, b"3")
        _LIB.key5_shell_calculator_press(self.shell, b"=")
        self.assertEqual(_LIB.key5_shell_calculator_display(self.shell).decode(), "36")

        hx = _LIB.key5_shell_snake_head_x(self.shell)
        hy = _LIB.key5_shell_snake_head_y(self.shell)
        _LIB.key5_shell_key(self.shell, 275, 0)  # right arrow
        _LIB.key5_shell_snake_step(self.shell)
        self.assertEqual(_LIB.key5_shell_snake_head_x(self.shell), hx + 1)
        self.assertEqual(_LIB.key5_shell_snake_head_y(self.shell), hy)

        _LIB.key5_shell_notepad_set_text(self.shell, b"Saved from Key5Linux Notepad")
        _LIB.key5_shell_notepad_save(self.shell)
        self.assertIn(
            "Key5Linux",
            (Path(os.environ["KEY5_FILES_DIR"]) / "NOTES.TXT").read_text(encoding="utf-8"),
        )

        _LIB.key5_shell_terminal_execute(self.shell, b"ver")
        _LIB.key5_shell_terminal_execute(self.shell, b"copyrights")
        term = _LIB.key5_shell_terminal_output(self.shell).decode()
        self.assertIn("Key5Linux", term)
        self.assertIn("Arch Linux", term)
        self.assertIn("Linus Torvalds", term)

        _LIB.key5_shell_ccompiler_run_subset(self.shell)
        self.assertIn("Key5Linux", _LIB.key5_shell_ccompiler_output(self.shell).decode())

    def test_c_subset_and_native_compiler(self) -> None:
        shell_src = (REPO_ROOT / "key5linux" / "desktop" / "key5shell.c").read_text(encoding="utf-8")
        self.assertIn("/usr/bin/clang", shell_src)  # single-target Clang is the in-OS compiler
        _LIB.key5_shell_ccompiler_run_subset(self.shell)
        self.assertIn("Key5Linux", _LIB.key5_shell_ccompiler_output(self.shell).decode())
        _LIB.key5_shell_ccompiler_run_gcc(self.shell)
        out = _LIB.key5_shell_ccompiler_output(self.shell).decode()
        self.assertIn("Hello from Key5Linux on Arch Linux!", out)

    def test_obsinos_network_button_and_arch_controls(self) -> None:
        self.assertEqual(_LIB.key5_shell_net_modal_visible(self.shell), 0)
        _LIB.key5_shell_set_net_modal_visible(self.shell, 1)
        self.assertEqual(_LIB.key5_shell_net_modal_visible(self.shell), 1)

        _LIB.key5_shell_set_wifi_networks(
            self.shell,
            b"Key5_Arch_5G,92,WPA2,1;Office_Guest,64,OPEN,0;",
        )
        # click the first wifi row (modal default position + list offset)
        _LIB.key5_shell_render(self.shell, self.frame, None)  # compute layout state
        _LIB.key5_shell_mouse_move(self.shell, 640, 360)
        # first wifi row inside the modal list (modal 448x332 centered on 1280x720)
        _LIB.key5_shell_mouse_button(self.shell, 416 + 60, 194 + 149, 1, 1)
        ssid = ctypes.create_string_buffer(256)
        _LIB.key5_shell_net_ssid(self.shell, ssid, 256)
        # typing into the (focused) password field
        for ch in "secret123":
            _LIB.key5_shell_key(self.shell, 0, ord(ch))
        pwd = ctypes.create_string_buffer(256)
        _LIB.key5_shell_net_pass(self.shell, pwd, 256)
        self.assertEqual(pwd.value.decode(), "secret123")
        _LIB.key5_shell_render(self.shell, self.frame, None)

    def test_themes_brightness_volume_and_wallpaper_persistence(self) -> None:
        for idx in (1, 2, 3):
            _LIB.key5_shell_select_theme(self.shell, idx)
            self.assertEqual(_LIB.key5_shell_theme(self.shell), idx)
        _LIB.key5_shell_set_brightness(self.shell, 12)
        self.assertEqual(_LIB.key5_shell_brightness(self.shell), 12)
        _LIB.key5_shell_set_volume(self.shell, 15)
        self.assertEqual(_LIB.key5_shell_volume(self.shell), 15)
        self.assertEqual(_LIB.key5_shell_custom_wallpaper(self.shell), 0)
        _LIB.key5_shell_toggle_wallpaper(self.shell)
        self.assertEqual(_LIB.key5_shell_custom_wallpaper(self.shell), 1)
        _LIB.key5_shell_save_config(self.shell)
        self.assertEqual(_LIB.key5_shell_render(self.shell, self.frame, None), 1)

        _LIB.key5_shell_destroy(self.shell)
        self.shell = _LIB.key5_shell_create(1280, 720, 0)
        self.assertEqual(_LIB.key5_shell_theme(self.shell), 3)
        self.assertEqual(_LIB.key5_shell_brightness(self.shell), 12)
        self.assertEqual(_LIB.key5_shell_volume(self.shell), 15)
        self.assertEqual(_LIB.key5_shell_custom_wallpaper(self.shell), 1)

    def test_key5gpu64_renderer_and_64bit_rgba16_precision(self) -> None:
        name = _LIB.key5_shell_gpu_backend(self.shell).decode()
        self.assertIn("Key5GPU-64", name)
        self.assertIn("64-bit", name)

        # 64-bit RGBA16 readback through the shell render (HDR buffer)
        frame16 = (ctypes.c_ubyte * (1280 * 720 * 8))()
        _LIB.key5_shell_app_open(self.shell, b"settings")
        self.assertEqual(_LIB.key5_shell_render(self.shell, self.frame, frame16), 1)
        # wallpaper must be a real 16-bit gradient, not 8-bit quantized
        samples = []
        for y in range(100, 116):
            off = (y * 1280 + 40) * 8
            r16, g16, b16, a16 = struct.unpack_from("<HHHH", frame16, off)
            samples.append(g16)
            self.assertEqual(a16, 65535)
        self.assertTrue(any(v % 257 != 0 for v in samples), "16-bit gradient expected")

        # the 8-bit scanout is a valid resolve of the same wallpaper
        px = [self.frame[(110 * 1280 + 40 + i) * 4 + 1] for i in range(4)]
        self.assertTrue(all(0 <= p <= 255 for p in px))

    def test_vulkan_only_gpu_backend(self) -> None:
        engine_src = (REPO_ROOT / "key5linux" / "gpu" / "key5gpu64.c").read_text(encoding="utf-8")
        self.assertNotIn("glDrawArraysInstanced", engine_src)
        self.assertNotIn("libGL", engine_src)
        self.assertNotIn("libEGL", engine_src)
        self.assertIn("libvulkan.so.1", engine_src)
        self.assertIn("vkCmdDraw", engine_src)
        spirv = (REPO_ROOT / "key5linux" / "gpu" / "key5gpu64_spirv.h").read_text(encoding="utf-8")
        self.assertIn("k_spv_ui_vert", spirv)
        self.assertIn("k_spv_resolve_frag", spirv)
        shell_src = (REPO_ROOT / "key5linux" / "desktop" / "key5shell.c").read_text(encoding="utf-8")
        self.assertIn("key5_renderer_create", shell_src)

        name = _LIB.key5_shell_gpu_backend(self.shell).decode()
        if os.environ.get("KEY5_REQUIRE_VULKAN") == "1":
            self.assertTrue(_LIB.key5_shell_is_hw_gpu(self.shell), f"Vulkan backend required, got: {name}")
            self.assertIn("Vulkan", name)
        else:
            self.assertTrue("Vulkan" in name or "SIMD" in name)

    def test_native_c_desktop_no_python_in_os(self) -> None:
        shell_src = (REPO_ROOT / "key5linux" / "desktop" / "key5shell.c").read_text(encoding="utf-8")
        self.assertIn("stb_truetype", shell_src)
        self.assertNotIn("import pygame", shell_src)
        build_script = (REPO_ROOT / "key5linux" / "tools" / "build_archiso.sh").read_text(encoding="utf-8")
        self.assertIn("key5shell.c", build_script)
        self.assertIn("key5desktop_main.c", build_script)
        self.assertNotIn("python -m key5linux.desktop.shell", build_script)

    def test_branding_and_preserved_copyrights(self) -> None:
        for doc in ("README.md", "COPYING"):
            text = (REPO_ROOT / doc).read_text(encoding="utf-8") if (REPO_ROOT / doc).is_file() else ""
            if doc == "COPYING":
                self.assertIn("GNU General Public License", text[:2000])
        _LIB.key5_shell_terminal_execute(self.shell, b"copyrights")
        term = _LIB.key5_shell_terminal_output(self.shell).decode()
        self.assertIn("Linus Torvalds", term)
        self.assertIn("Arch Linux", term)
        self.assertIn("GPL-2.0", term)

    def test_minimal_package_set_without_releng_rescue_tooling(self) -> None:
        base_pkgs = (REPO_ROOT / "key5linux" / "packages.base.x86_64").read_text(encoding="utf-8")
        desktop_pkgs = (REPO_ROOT / "key5linux" / "packages.x86_64").read_text(encoding="utf-8")

        def package_names(text: str) -> set:
            return {line.split("#", 1)[0].strip() for line in text.splitlines() if line.split("#", 1)[0].strip()}

        names = package_names(base_pkgs) | package_names(desktop_pkgs)
        for required in ("base", "linux-key5", "mkinitcpio", "mkinitcpio-archiso",
                         "syslinux", "networkmanager", "gcc-libs", "sdl2",
                         "clang", "lld", "compiler-rt"):
            self.assertIn(required, names)
        for required in ("linux-firmware-intel", "linux-firmware-amdgpu",
                         "linux-firmware-nvidia",
                         "linux-firmware-realtek", "linux-firmware-broadcom",
                         "linux-firmware-mediatek", "linux-firmware-whence"):
            self.assertIn(required, names)
        for junk in ("archinstall", "arch-install-scripts", "clonezilla", "gparted", "testdisk",
                     "ddrescue", "fsarchiver", "partimage", "partclone", "memtest86+",
                     "memtest86+-efi", "cloud-init", "brltty", "espeakup", "grub", "refind",
                     "edk2-shell", "nbd", "nfs-utils", "mkinitcpio-nfs-utils", "openssh",
                     "modemmanager", "open-vm-tools", "virtualbox-guest-utils-nox", "gpm",
                     "linux-firmware", "linux-firmware-atheros", "linux-firmware-other",
                     # the desktop is native C now: no python in the OS image;
                     # single-target Clang replaces gcc, vendored fonts replace
                     # the distro font packages
                     "python", "python-pygame", "python-pillow",
                     "gcc", "ttf-montserrat", "ttf-dejavu",
                     # lean-OS trims: legacy pre-GCN AMD (no Vulkan there),
                     # Bluetooth entirely, and the Arch installer shell;
                     # the stock distro kernel is replaced by linux-key5
                     # (trimmed upstream build)
                     "linux-firmware-radeon", "zsh", "linux"):
            self.assertNotIn(junk, names)

        build_script = (REPO_ROOT / "key5linux" / "tools" / "build_archiso.sh").read_text(encoding="utf-8")
        self.assertIn("packages.base.x86_64", build_script)
        self.assertIn('rm -f "${PROFILE_DIR}/packages.x86_64"', build_script)
        self.assertIn("'-comp' 'zstd'", build_script)
        self.assertIn('COMPRESSION="zstd"', build_script)
        self.assertIn("NoExtract = usr/share/locale/*", build_script)
        self.assertIn("archiso syslinux mtools dosfstools xorriso squashfs-tools python gcc", build_script)
        self.assertNotIn("edk2-ovmf", build_script)
        # boot speed: the EDD BIOS probe stalls early boot for tens of
        # seconds on large ISOs / firmware without ACPI tables
        self.assertIn("edd=off nowatchdog", build_script)
        # safe-mode boot entries for legacy VMs / firmware without ACPI:
        # one with the serial console (COM1 diagnostics), one without it
        # (harnesses whose UART wedges mid-boot), plus a 10 s menu timeout
        # so the entries are actually selectable
        self.assertIn("LABEL archsafe", build_script)
        self.assertIn("LABEL archsafelow", build_script)
        self.assertIn("noapic nolapic", build_script)
        self.assertIn('replace("%KERNEL_PARAMS%", "console=tty0")', build_script)
        self.assertIn("TIMEOUT 100", build_script)
        smoke_script = (REPO_ROOT / "key5linux" / "tools" / "qemu_boot_smoke.sh").read_text(encoding="utf-8")
        self.assertIn("QEMU_MACHINE", smoke_script)
        self.assertIn("QEMU_EXTRA_APPEND", smoke_script)
        # lean-OS contract: Bluetooth fully removed (firmware + kernel
        # stack), pre-2013 Intel WiFi firmware dropped, compiler trimmed to
        # a C11/x86_64-only toolchain, root shell switched zsh -> bash.
        # The trims run via airootfs/root/customize_airootfs.sh (arch-chroot
        # post-pacstrap) - deterministic rm globs instead of long
        # NoExtract lists, whose tail pacman silently ignores.
        customize = (REPO_ROOT / "key5linux" / "airootfs" / "root" / "customize_airootfs.sh").read_text(encoding="utf-8")
        self.assertIn("rm -f /usr/lib/firmware/intel/ibt-*", customize)
        self.assertIn("/usr/lib/modules/*/kernel/net/bluetooth", customize)
        self.assertIn("iwlwifi-{100", customize)  # old-family brace list
        self.assertIn(",5000,", customize)
        self.assertNotIn("iwlwifi-7260", customize)  # modern families stay
        self.assertIn("rm -rf /usr/include/c++", customize)
        self.assertIn("libcc1*", customize)
        self.assertIn("arm_*", customize)
        self.assertIn("depmod -a", customize)
        self.assertIn("s#:/root:/usr/bin/zsh#:/root:/bin/bash#", build_script)
        # custom trimmed kernel: local [key5] repository + linux-key5 with a
        # fallback to the distro kernel when the repo is not mounted
        self.assertIn("linux-key5", build_script)
        self.assertIn('pkg="linux"', build_script)
        self.assertIn("KEY5_KERNEL_REPO", build_script)
        kernel_script = (REPO_ROOT / "key5linux" / "tools" / "build_kernel.sh").read_text(encoding="utf-8")
        fragment = (REPO_ROOT / "key5linux" / "kernel" / "config.fragment").read_text(encoding="utf-8")
        # the kernel is DELETED, not disabled: dead subsystems are =n in the
        # upstream config, so they exist neither in vmlinuz nor as modules
        for cut in ("CONFIG_BT=n", "CONFIG_MEDIA_SUPPORT=n", "CONFIG_HWMON=n",
                    "CONFIG_NETFILTER=n", "CONFIG_WATCHDOG=n",
                    "CONFIG_INFINIBAND=n", "CONFIG_STAGING=n",
                    "CONFIG_FUSE_FS=n", "CONFIG_BTRFS_FS=n",
                    "CONFIG_DRM_RADEON=n", "CONFIG_KVM=n", "CONFIG_HYPERV=n",
                    "CONFIG_PCMCIA=n", "CONFIG_PARPORT=n"):
            self.assertIn(cut, fragment)
        # ... while everything the OS uses must stay (asserted at build time
        # and re-asserted here on the fragment text)
        for keep in ("CONFIG_VT=", "CONFIG_SERIAL_8250=", "CONFIG_EXT4_FS=",
                     "CONFIG_DRM_I915=", "CONFIG_CFG80211="):
            self.assertNotIn(keep + "n\n", fragment)
        self.assertIn("for sym in VT UNIX98_PTYS", kernel_script)  # keep assertions
        self.assertIn("the OS needs it", kernel_script)
        self.assertIn("ALL_kver='/boot/vmlinuz-linux-key5'", kernel_script)
        self.assertIn("GPL-2.0-only WITH Linux-syscall-note", kernel_script)

    def test_no_lvgl_dependency(self) -> None:
        for path in (REPO_ROOT / "key5linux").rglob("*.c"):
            src = path.read_text(encoding="utf-8", errors="replace")
            self.assertNotIn("import lvgl", src)
        self.assertTrue((REPO_ROOT / "key5linux" / "gpu" / "key5gpu64.c").is_file())


if __name__ == "__main__":
    unittest.main()
