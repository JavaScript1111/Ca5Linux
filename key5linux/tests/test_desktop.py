"""Automated regression tests for Key5Linux desktop, apps, branding, and preserved copyrights."""

from __future__ import annotations

import os
from pathlib import Path
import shutil
import struct
import tempfile
import unittest

os.environ.setdefault("SDL_VIDEODRIVER", "dummy")
os.environ.setdefault("SDL_AUDIODRIVER", "dummy")
os.environ.setdefault("KEY5_HEADLESS_TEST", "1")

import pygame

from key5linux.desktop import OS_NAME
from key5linux.desktop.apps import CalculatorApp, CCompilerApp, FilesApp, NotepadApp, SnakeApp, TerminalApp
from key5linux.desktop.c_subset import c_subset_compile, gcc_compile_and_run
from key5linux.desktop.gpu64 import GpuCanvas64
from key5linux.desktop.shell import Key5DesktopShell
from key5linux.desktop.system_bridge import WifiNetwork
from key5linux.desktop.theme import PALETTES, THEME_NAMES, USER_APP_SPECS


REPO_ROOT = Path(__file__).resolve().parents[2]


class Key5LinuxDesktopTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        pygame.init()
        cls.screen = pygame.display.set_mode((1280, 720))

    @classmethod
    def tearDownClass(cls) -> None:
        pygame.quit()

    def setUp(self) -> None:
        self.tmp_dir = Path(tempfile.mkdtemp(prefix="key5_test_"))
        os.environ["KEY5_CONFIG_DIR"] = str(self.tmp_dir / "cfg")
        os.environ["KEY5_FILES_DIR"] = str(self.tmp_dir / "files")
        self.shell = Key5DesktopShell(1280, 720, offscreen=True)

    def tearDown(self) -> None:
        shutil.rmtree(self.tmp_dir, ignore_errors=True)

    def test_branding_and_preserved_copyrights(self) -> None:
        self.assertEqual(OS_NAME, "Key5Linux")
        os_rel = (REPO_ROOT / "key5linux/airootfs/usr/share/key5linux/distro/os-release").read_text(encoding="utf-8")
        self.assertIn('NAME="Key5Linux"', os_rel)
        self.assertIn('PRETTY_NAME="Key5Linux"', os_rel)
        self.assertIn("ID_LIKE=arch", os_rel)
        lsb_rel = (REPO_ROOT / "key5linux/airootfs/usr/share/key5linux/distro/lsb-release").read_text(encoding="utf-8")
        self.assertIn('DISTRIB_ID="Key5Linux"', lsb_rel)
        self.assertFalse((REPO_ROOT / "key5linux/airootfs/usr/lib/os-release").exists())
        self.assertFalse((REPO_ROOT / "key5linux/airootfs/etc/lsb-release").exists())

        branding_hook = (REPO_ROOT / "key5linux/airootfs/etc/pacman.d/hooks/99-key5linux-branding.hook").read_text(encoding="utf-8")
        self.assertIn("Target = filesystem", branding_hook)
        self.assertIn("Target = lsb-release", branding_hook)
        self.assertIn("When = PostTransaction", branding_hook)

        hostname = (REPO_ROOT / "key5linux/airootfs/etc/hostname").read_text(encoding="utf-8").strip()
        self.assertEqual(hostname, "Key5Linux")

        # Verify Linux & Arch Linux copyright/license files remain intact
        self.assertTrue((REPO_ROOT / "COPYING").is_file())
        self.assertTrue((REPO_ROOT / "CREDITS").is_file())
        self.assertTrue((REPO_ROOT / "LICENSES/preferred/GPL-2.0").is_file())
        copyrights_doc = (REPO_ROOT / "COPYRIGHTS.md").read_text(encoding="utf-8")
        self.assertIn("Linus Torvalds", copyrights_doc)
        self.assertIn("Arch Linux", copyrights_doc)
        self.assertIn("GPL-2.0", copyrights_doc)

    def test_minimal_package_set_without_releng_rescue_tooling(self) -> None:
        base_pkgs = (REPO_ROOT / "key5linux/packages.base.x86_64").read_text(encoding="utf-8")
        desktop_pkgs = (REPO_ROOT / "key5linux/packages.x86_64").read_text(encoding="utf-8")

        def package_names(text: str) -> set:
            return {line.split("#", 1)[0].strip() for line in text.splitlines() if line.split("#", 1)[0].strip()}

        names = package_names(base_pkgs) | package_names(desktop_pkgs)
        # Essential boot/runtime packages stay present
        for required in ("base", "linux", "mkinitcpio", "mkinitcpio-archiso",
                         "syslinux", "zsh", "networkmanager", "gcc"):
            self.assertIn(required, names)
        # Curated firmware subset (explicit subpackages, no meta package)
        for required in ("linux-firmware-intel", "linux-firmware-amdgpu",
                         "linux-firmware-radeon", "linux-firmware-nvidia",
                         "linux-firmware-realtek", "linux-firmware-broadcom",
                         "linux-firmware-mediatek", "linux-firmware-whence"):
            self.assertIn(required, names)
        # Upstream releng rescue/installer tooling must not be shipped
        for junk in ("archinstall", "arch-install-scripts", "clonezilla", "gparted", "testdisk",
                     "ddrescue", "fsarchiver", "partimage", "partclone", "memtest86+",
                     "memtest86+-efi", "cloud-init", "brltty", "espeakup", "grub", "refind",
                     "edk2-shell", "nbd", "nfs-utils", "mkinitcpio-nfs-utils", "openssh",
                     "modemmanager", "open-vm-tools", "virtualbox-guest-utils-nox", "gpm",
                     # the firmware meta package would re-pull atheros + other
                     "linux-firmware",
                     # trimmed firmware subpackages (legacy Atheros WiFi, misc NPU/Mali)
                     "linux-firmware-atheros", "linux-firmware-other"):
            self.assertNotIn(junk, names)

        build_script = (REPO_ROOT / "key5linux/tools/build_archiso.sh").read_text(encoding="utf-8")
        self.assertIn("packages.base.x86_64", build_script)
        self.assertIn('rm -f "${PROFILE_DIR}/packages.x86_64"', build_script)
        # releng live-install helpers are stripped from the profile overlay
        self.assertIn(".automated_script.sh", build_script)
        self.assertIn("choose-mirror", build_script)
        self.assertIn("livecd-sound", build_script)
        # initramfs carries only local ISO boot hooks, no PXE/netboot hooks
        self.assertIn(
            "HOOKS=(base udev microcode modconf memdisk archiso archiso_loop_mnt block filesystems keyboard)",
            build_script,
        )
        # ISO size trim: locales limited to en/ru/kk, no man/doc, no python tests
        self.assertIn("NoExtract = usr/share/locale/*", build_script)
        self.assertIn("!usr/share/locale/en*", build_script)
        self.assertIn("!usr/share/locale/ru*", build_script)
        self.assertIn("!usr/share/locale/kk*", build_script)
        self.assertIn("usr/share/man/*", build_script)
        self.assertIn("usr/lib/python3*/test/*", build_script)
        # licenses are never trimmed
        self.assertNotIn("usr/share/licenses", build_script.split("NoExtract")[1].splitlines()[0])
        # fast compression: zstd for squashfs and initramfs instead of xz
        self.assertIn("'-comp' 'zstd'", build_script)
        self.assertIn('COMPRESSION="zstd"', build_script)
        self.assertNotIn("COMPRESSION=\"xz\"", build_script)
        # host build tooling trimmed to what the two used bootmodes need
        self.assertIn("archiso syslinux mtools dosfstools xorriso squashfs-tools python gcc", build_script)
        self.assertNotIn("edk2-ovmf", build_script)
        # boot menu entries for stripped tools are removed
        self.assertIn("03-archiso-memtest86+", build_script)
        self.assertIn("archiso_pxe.cfg", build_script)

    def test_vulkan_only_gpu_backend(self) -> None:
        engine_src = (REPO_ROOT / "key5linux/gpu/key5gpu64.c").read_text(encoding="utf-8")
        # The OpenGL backend is removed entirely; Vulkan is the only GPU path
        self.assertNotIn("glDrawArraysInstanced", engine_src)
        self.assertNotIn("libGL", engine_src)
        self.assertNotIn("libEGL", engine_src)
        self.assertIn("libvulkan.so.1", engine_src)
        self.assertIn("vkCmdDraw", engine_src)

        # SPIR-V shaders are committed and all GLSL sources exist
        spirv = (REPO_ROOT / "key5linux/gpu/key5gpu64_spirv.h").read_text(encoding="utf-8")
        self.assertIn("k_spv_ui_vert", spirv)
        self.assertIn("k_spv_resolve_frag", spirv)
        for shader in ("bg.vert", "bg.frag", "ui.vert", "ui.frag", "resolve.frag"):
            self.assertTrue((REPO_ROOT / "key5linux/gpu/shaders" / shader).is_file())

        # Runtime backend contract: Vulkan hardware path or SIMD fallback
        canvas = GpuCanvas64(width=64, height=48, try_hw=True)
        try:
            name = canvas.backend_name
            if canvas.is_hw_gpu:
                self.assertIn("Vulkan", name)
            else:
                self.assertIn("SIMD", name)
            canvas.begin_frame()
            canvas.draw_box64(pygame.Rect(4, 4, 32, 24), top64=(3000, 30000, 60000, 65535), radius=2.0)
            out8, out16 = canvas.finish_frame(need_scanout_rgba8=True, need_hdr_rgba16=True)
            self.assertIsNotNone(out8)
            self.assertIsNotNone(out16)
            if os.environ.get("KEY5_REQUIRE_VULKAN") == "1":
                self.assertTrue(canvas.is_hw_gpu, f"Vulkan backend required, got: {name}")
        finally:
            canvas.close()

    def test_no_lvgl_dependency(self) -> None:
        for py_file in (REPO_ROOT / "key5linux/desktop").glob("*.py"):
            src = py_file.read_text(encoding="utf-8")
            self.assertNotIn("import lvgl", src)

    def test_themes_brightness_volume_and_wallpaper_persistence(self) -> None:
        self.assertEqual(len(PALETTES), 4)
        self.assertEqual(THEME_NAMES, ("Dark", "Green", "Amber", "Mono"))
        for idx in range(4):
            self.shell.select_theme(idx)
            self.assertEqual(self.shell.config.theme, idx)
        self.shell.set_brightness(12)
        self.shell.set_volume(15)
        self.assertTrue(self.shell.wallpaper.toggle_wallpaper(self.shell.palette.accent))

        reloaded = Key5DesktopShell(1280, 720, offscreen=True)
        self.assertEqual(reloaded.config.theme, 3)
        self.assertEqual(reloaded.config.brightness, 12)
        self.assertEqual(reloaded.config.volume, 15)
        self.assertTrue(reloaded.config.custom_wallpaper)

    def test_c_subset_and_gcc_compiler(self) -> None:
        src = (
            "#include <stdio.h>\n"
            "int main(void) {\n"
            "    int a = 6;\n"
            "    int b = 7;\n"
            '    printf("ans=%d\\n", a * b);\n'
            "    return 0;\n"
            "}\n"
        )
        ok, code, out = c_subset_compile(src)
        self.assertTrue(ok)
        self.assertEqual(code, 0)
        self.assertEqual(out, "ans=42\n")

        if shutil.which("gcc"):
            g_ok, g_code, g_out = gcc_compile_and_run(src)
            self.assertTrue(g_ok)
            self.assertEqual(g_code, 0)
            self.assertIn("ans=42", g_out)

    def test_all_eight_apps_and_window_mechanics(self) -> None:
        self.assertEqual(len(USER_APP_SPECS), 8)
        for app_id, *_ in USER_APP_SPECS:
            self.shell.open_app(app_id)
            self.assertIn(app_id, self.shell.windows)
            self.assertFalse(self.shell.windows[app_id].minimized)

        # Fullscreen and '+' restore pill
        self.shell.toggle_fullscreen_app("snake")
        self.assertEqual(self.shell.fullscreen_app, "snake")
        self.assertTrue(self.shell.windows["snake"].maximized)
        plus_center = self.shell._fullscreen_restore_rect().center
        self.shell.handle_event(pygame.event.Event(pygame.MOUSEBUTTONDOWN, pos=plus_center, button=1))
        self.assertIsNone(self.shell.fullscreen_app)
        self.assertFalse(self.shell.windows["snake"].maximized)

        # Calculator arithmetic
        calc = self.shell.app_views["calculator"]
        assert isinstance(calc, CalculatorApp)
        for k in ("1", "2", "+", "3", "0", "="):
            calc.press(k)
        self.assertEqual(calc.display, "42")

        # Files root access gate
        files = self.shell.app_views["files"]
        assert isinstance(files, FilesApp)
        files._on_new()
        self.assertFalse(self.shell.files_root_granted)
        self.assertTrue(files.editor.disabled)

        self.shell._on_root_toggle(True)
        files._on_new()
        self.assertFalse(files.editor.disabled)
        files.name_input.set_text("HELLO.TXT")
        files.editor.set_text("Key5Linux file content")
        files._on_save()
        self.assertTrue((Path(os.environ["KEY5_FILES_DIR"]) / "HELLO.TXT").is_file())

        # Notepad save
        notepad = self.shell.app_views["notepad"]
        assert isinstance(notepad, NotepadApp)
        notepad.textarea.set_text("Saved from Key5Linux Notepad")
        notepad._save()
        self.assertIn("Key5Linux", (Path(os.environ["KEY5_FILES_DIR"]) / "NOTES.TXT").read_text(encoding="utf-8"))

        # Terminal ver & copyrights
        term = self.shell.app_views["terminal"]
        assert isinstance(term, TerminalApp)
        term.execute_command("ver")
        term.execute_command("copyrights")
        self.assertIn("Key5Linux", term.output.text)
        self.assertIn("Arch Linux", term.output.text)
        self.assertIn("Linus Torvalds", term.output.text)

        # Snake step
        snake = self.shell.app_views["snake"]
        assert isinstance(snake, SnakeApp)
        head_before = snake.cells[0]
        snake.last_step -= 1.0
        snake.tick(snake.last_step + 1.0)
        self.assertNotEqual(snake.cells[0], head_before)

        # C Compiler view
        comp = self.shell.app_views["c_compiler"]
        assert isinstance(comp, CCompilerApp)
        comp.run_subset()
        self.assertIn("Key5Linux", comp.output.text)

        # Lock / unlock & full render pass across Start Menu, Control Center, and Modals
        self.shell.start_menu_open = True
        self.shell.cc_open = True
        self.shell.net_modal.visible = True
        self.shell.root_modal.visible = True
        self.shell.render(self.screen, draw_custom_cursor=True)

        self.shell.lock()
        self.assertTrue(self.shell.locked)
        self.shell.render(self.screen, draw_custom_cursor=True)
        self.shell.handle_event(pygame.event.Event(pygame.KEYDOWN, key=pygame.K_RETURN, unicode="\r"))
        self.assertFalse(self.shell.locked)

    def test_obsinos_network_button_and_arch_controls(self) -> None:
        self.assertFalse(self.shell.net_modal.visible)
        net_btn_center = self.shell._tray_net_rect().center
        self.shell.handle_event(pygame.event.Event(pygame.MOUSEBUTTONDOWN, pos=net_btn_center, button=1))
        self.assertTrue(self.shell.net_modal.visible)

        # Populate scanned Arch Wi-Fi list and click the first row
        self.shell.wifi_networks = [
            WifiNetwork(ssid="Key5_Arch_5G", signal=92, security="WPA2", in_use=True),
            WifiNetwork(ssid="Office_Guest", signal=64, security="OPEN", in_use=False),
        ]
        first_row = (self.shell.net_modal.rect.x + 50, self.shell.net_modal.rect.y + 146)
        self.shell.handle_event(pygame.event.Event(pygame.MOUSEBUTTONDOWN, pos=first_row, button=1))
        self.assertEqual(self.shell.net_ssid_input.text, "Key5_Arch_5G")
        self.assertTrue(self.shell.net_pass_input.focused)

        # Type WPA2 password into masked input
        for ch in "secret123":
            self.shell.handle_event(pygame.event.Event(pygame.KEYDOWN, key=ord(ch), unicode=ch))
        self.assertEqual(self.shell.net_pass_input.text, "secret123")
        self.assertTrue(self.shell.net_pass_input.password)
        self.shell.render(self.screen, draw_custom_cursor=True)

    def test_key5gpu64_renderer_and_64bit_rgba16_precision(self) -> None:
        self.assertIn("Key5GPU-64", self.shell.gpu_canvas.backend_name)
        self.assertIn("64-bit", self.shell.gpu_canvas.backend_name)

        # Verify true 16-bit-per-channel (0..65535) sub-8-bit precision in native C11 tile buffer
        self.shell.gpu_canvas.begin_frame()
        # Draw a smooth 64-bit gradient box from r16=1000 to r16=3000 across 100 vertical rows
        self.shell.gpu_canvas.draw_box64(
            pygame.Rect(10, 10, 80, 100),
            top64=(1000, 20000, 40000, 65535),
            bot64=(3000, 20000, 40000, 65535),
            radius=0.0,
        )
        _, out16 = self.shell.gpu_canvas.finish_frame(need_scanout_rgba8=False, need_hdr_rgba16=True)
        self.assertIsNotNone(out16)
        assert out16 is not None
        self.assertEqual(len(out16), 1280 * 720 * 8)

        # Sample rows y=20..30 at x=40: values must step smoothly in 16-bit (not quantized to multiples of 257!)
        r16_samples = []
        for y in range(20, 35):
            off = (y * 1280 + 40) * 8
            r16, g16, b16, a16 = struct.unpack_from("<HHHH", out16, off)
            r16_samples.append(r16)
            self.assertEqual(g16, 20000)
            self.assertEqual(b16, 40000)
            self.assertEqual(a16, 65535)
        self.assertEqual(r16_samples, sorted(r16_samples))
        self.assertTrue(any(v % 257 != 0 for v in r16_samples))

        # Verify Terminal 'gpu' command reports Key5GPU-64 and 64-bit color
        self.shell.open_app("terminal")
        term = self.shell.app_views["terminal"]
        assert isinstance(term, TerminalApp)
        term.execute_command("gpu")
        self.assertIn("Key5GPU-64", term.output.text)
        self.assertIn("64-bit", term.output.text)

        # Verify standards-compliant 64-bit PNG (16-bit/channel RGBA, color_type=6) export
        png64_path = self.tmp_dir / "desktop64.png"
        self.shell.save_screenshot64(str(png64_path), draw_custom_cursor=True)
        hdr = png64_path.read_bytes()[:33]
        self.assertEqual(hdr[:8], b"\x89PNG\r\n\x1a\n")
        w, h, bit_depth, color_type, *_ = struct.unpack(">IIBBBBB", hdr[16:29])
        self.assertEqual((w, h, bit_depth, color_type), (1280, 720, 16, 6))


if __name__ == "__main__":
    unittest.main()
