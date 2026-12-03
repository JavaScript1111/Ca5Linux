"""Built-in Key5Linux applications faithfully reproducing the ObsinOS app suite on Arch Linux,
rendered natively through the Key5GPU-64 (64-bit RGBA16F / RGBA16) engine."""

from __future__ import annotations

from datetime import datetime
import os
from pathlib import Path
import random
import subprocess
import time
from typing import TYPE_CHECKING, Optional

import pygame

from . import OS_NAME, OS_VERSION
from .c_subset import c_subset_compile, gcc_compile_and_run
from .gpu64 import GpuCanvas64
from .system_bridge import fetch_url_async, get_system_overview, request_power_action
from .theme import (
    THEME_NAMES,
    Palette,
    draw_box,
    draw_circle,
    draw_label,
    ellipsize_text,
    files_workspace_dir,
    get_font,
    load_snake_icon,
    wrap_text,
)
from .widgets import UIButton, UIScrollView, UISlider, UITextInput

if TYPE_CHECKING:
    from .shell import Key5DesktopShell


def ensure_default_workspace_files() -> Path:
    wdir = files_workspace_dir()
    wdir.mkdir(parents=True, exist_ok=True)
    readme = wdir / "README.TXT"
    if not readme.exists():
        readme.write_text(
            f"Welcome to {OS_NAME} v{OS_VERSION}!\n"
            "Built on Arch Linux and the Linux Kernel.\n"
            "Desktop interface modeled after ObsinOS (Key5GPU-64 64-bit renderer, no LVGL).\n",
            encoding="utf-8",
        )
    notes = wdir / "NOTES.TXT"
    if not notes.exists():
        notes.write_text(
            f"{OS_NAME} Notes\n"
            "- Linux Kernel: GPL-2.0 WITH Linux-syscall-note (Linus Torvalds & contributors)\n"
            "- Base OS: Arch Linux (Judd Vinet, Aaron Griffin, Levente Polyak & contributors)\n",
            encoding="utf-8",
        )
    return wdir


class AppView:
    app_id: str = ""

    def __init__(self, shell: "Key5DesktopShell") -> None:
        self.shell = shell

    def on_geometry_changed(self, content_rect: pygame.Rect) -> None:
        pass

    def tick(self, now_s: float) -> None:
        pass

    def handle_mouse_down(self, pos: tuple[int, int], button: int, content_rect: pygame.Rect) -> bool:
        return False

    def handle_mouse_motion(
        self, pos: tuple[int, int], buttons: tuple[int, int, int], content_rect: pygame.Rect
    ) -> None:
        pass

    def handle_mouse_up(self) -> None:
        pass

    def handle_wheel(self, dy: int, pos: tuple[int, int], content_rect: pygame.Rect) -> bool:
        return False

    def handle_key(self, event: pygame.event.Event) -> bool:
        return False

    def draw(self, canvas: GpuCanvas64, pal: Palette, content_rect: pygame.Rect) -> None:
        pass


class FilesApp(AppView):
    app_id = "files"

    def __init__(self, shell: "Key5DesktopShell") -> None:
        super().__init__(shell)
        self.wdir = ensure_default_workspace_files()
        self.entries: list[tuple[str, Path, bool]] = []
        self.selected_path: Optional[Path] = None
        self.selected_writable = False
        self.list_scroll = 0
        self.status_text = "Choose a file. Root access enables create, edit, and delete."

        self.btn_refresh = UIButton(pygame.Rect(0, 0, 66, 26), "Refresh", self.refresh)
        self.btn_new = UIButton(pygame.Rect(71, 0, 66, 26), "New", self._on_new)
        self.btn_save = UIButton(pygame.Rect(142, 0, 66, 26), "Save", self._on_save)
        self.btn_del = UIButton(pygame.Rect(213, 0, 67, 26), "Delete", self._on_delete)

        self.name_input = UITextInput(
            pygame.Rect(296, 8, 154, 28),
            placeholder="filename.txt",
            multiline=False,
            max_length=64,
            bg_role="surface_3",
        )
        self.editor = UITextInput(
            pygame.Rect(296, 44, 386, 350),
            placeholder="Select a text file or choose New...",
            multiline=True,
            mono=True,
            max_length=8192,
            disabled=True,
            bg_role="surface",
        )
        self.refresh()

    def refresh(self) -> None:
        self.wdir = ensure_default_workspace_files()
        root_ok = self.shell.files_root_granted
        if not root_ok and self.selected_writable:
            self.editor.disabled = True

        entries: list[tuple[str, Path, bool]] = []
        for item in sorted(self.wdir.iterdir(), key=lambda p: p.name.lower()):
            if item.is_file():
                sz = item.stat().st_size
                entries.append((f"~/Key5Files/{item.name} ({sz} B)", item, True))

        repo_root = Path(__file__).resolve().parents[2]
        for candidate, label in (
            (repo_root / "COPYRIGHTS.md", "System: COPYRIGHTS.md (Linux & Arch)"),
            (repo_root / "COPYING", "Linux Kernel: COPYING (GPL-2.0)"),
            (Path("/usr/share/licenses/key5linux/COPYRIGHTS.md"), "System: COPYRIGHTS.md"),
            (Path("/usr/share/licenses/key5linux/COPYING"), "Linux Kernel: COPYING"),
            (Path("/etc/os-release"), "Arch/Key5Linux: /etc/os-release"),
        ):
            if candidate.is_file() and not any(p == candidate for _, p, _ in entries):
                entries.append((label, candidate, False))
        self.entries = entries

    def _select_entry(self, idx: int) -> None:
        if idx < 0 or idx >= len(self.entries):
            return
        _, path, writable = self.entries[idx]
        try:
            content = path.read_text(encoding="utf-8", errors="replace")[:8192]
        except Exception as exc:
            self.status_text = f"Read error: {exc}"
            return
        self.selected_path = path
        self.selected_writable = writable
        self.name_input.set_text(path.name)
        self.editor.set_text(content)
        can_edit = writable and self.shell.files_root_granted
        self.editor.disabled = not can_edit
        if writable:
            self.status_text = (
                f"Editing {path.name}" if can_edit else f"Read-only ({path.name}); enable root access in Start."
            )
        else:
            self.status_text = f"Viewing protected system license/file: {path.name}"

    def _on_new(self) -> None:
        if not self.shell.files_root_granted:
            self.status_text = "Enable 'Application root access...' in Start Menu first."
            self.shell.sound.alert()
            return
        self.selected_path = None
        self.selected_writable = True
        self.name_input.set_text("NEWFILE.TXT")
        self.editor.set_text("")
        self.editor.disabled = False
        self.editor.focused = True
        self.status_text = "New file ready; enter a name and click Save."

    def _on_save(self) -> None:
        if not self.shell.files_root_granted:
            self.status_text = "Save denied: enable Application root access in Start Menu."
            self.shell.sound.alert()
            return
        raw_name = os.path.basename(self.name_input.text.strip())
        if not raw_name or raw_name in (".", ".."):
            self.status_text = "Enter a valid filename before saving."
            return
        target = self.wdir / raw_name
        try:
            target.write_text(self.editor.text, encoding="utf-8")
            self.selected_path = target
            self.selected_writable = True
            self.status_text = f"Saved ~/Key5Files/{raw_name} ({len(self.editor.text)} B)"
            self.shell.sound.beep()
            self.refresh()
        except Exception as exc:
            self.status_text = f"Save failed: {exc}"

    def _on_delete(self) -> None:
        if not self.shell.files_root_granted:
            self.status_text = "Delete denied: enable Application root access in Start Menu."
            self.shell.sound.alert()
            return
        if not self.selected_path or not self.selected_writable or not self.selected_path.is_file():
            self.status_text = "Select a writable ~/Key5Files file to delete."
            return
        try:
            deleted_name = self.selected_path.name
            self.selected_path.unlink()
            self.selected_path = None
            self.name_input.set_text("")
            self.editor.set_text("")
            self.editor.disabled = True
            self.status_text = f"Deleted {deleted_name}."
            self.shell.sound.beep()
            self.refresh()
        except Exception as exc:
            self.status_text = f"Delete failed: {exc}"

    def on_geometry_changed(self, content_rect: pygame.Rect) -> None:
        right_x = 288
        right_w = max(240, content_rect.width - right_x)
        self.name_input.rect = pygame.Rect(right_x + 8, 8, 154, 28)
        self.editor.rect = pygame.Rect(right_x + 8, 44, right_w - 16, max(120, content_rect.height - 54))

    def handle_mouse_down(self, pos: tuple[int, int], button: int, content_rect: pygame.Rect) -> bool:
        if button != 1:
            return False
        off = content_rect.topleft
        for b in (self.btn_refresh, self.btn_new, self.btn_save, self.btn_del):
            if b.handle_click(pos, off):
                return True
        if self.name_input.handle_click(pos, off):
            self.editor.focused = False
            return True
        if self.editor.handle_click(pos, off):
            self.name_input.focused = False
            return True

        list_rect = pygame.Rect(content_rect.x, content_rect.y + 34, 280, max(120, content_rect.height - 34))
        if list_rect.collidepoint(pos):
            rel_y = pos[1] - (list_rect.y + 28) + self.list_scroll
            idx = rel_y // 32
            if 0 <= idx < len(self.entries):
                self._select_entry(idx)
                return True
        return False

    def handle_wheel(self, dy: int, pos: tuple[int, int], content_rect: pygame.Rect) -> bool:
        list_rect = pygame.Rect(content_rect.x, content_rect.y + 34, 280, max(120, content_rect.height - 34))
        if list_rect.collidepoint(pos):
            self.list_scroll = max(0, self.list_scroll - dy * 24)
            return True
        return self.editor.handle_wheel(dy, pos, content_rect.topleft)

    def handle_key(self, event: pygame.event.Event) -> bool:
        return self.name_input.handle_key(event) or self.editor.handle_key(event)

    def draw(self, canvas: GpuCanvas64, pal: Palette, content_rect: pygame.Rect) -> None:
        self.on_geometry_changed(content_rect)
        off = content_rect.topleft
        self.btn_refresh.top_hex = self.btn_refresh.bottom_hex = pal.accent
        self.btn_refresh.text_hex = 0x111114
        self.btn_new.top_hex = self.btn_new.bottom_hex = pal.surface_3
        self.btn_save.top_hex = self.btn_save.bottom_hex = pal.good
        self.btn_save.text_hex = 0x111114
        self.btn_del.top_hex = self.btn_del.bottom_hex = pal.danger

        for b in (self.btn_refresh, self.btn_new, self.btn_save, self.btn_del):
            b.draw(canvas, pal, off)

        list_rect = pygame.Rect(content_rect.x, content_rect.y + 34, 280, max(120, content_rect.height - 34))
        draw_box(canvas, list_rect, pal.surface_3, pal.surface_3, radius=6)

        f_hdr = get_font(12, bold=True)
        root_state = "ON" if self.shell.files_root_granted else "OFF (read-only)"
        draw_label(canvas, f"Workspace | Root: {root_state}", f_hdr, (list_rect.x + 8, list_rect.y + 6), pal.accent)

        items_clip = pygame.Rect(list_rect.x + 4, list_rect.y + 26, list_rect.width - 8, list_rect.height - 30)
        prev_clip = canvas.get_clip()
        canvas.set_clip(prev_clip.clip(items_clip))
        f_row = get_font(12)
        for idx, (label, path, _) in enumerate(self.entries):
            ry = items_clip.y + idx * 32 - self.list_scroll
            if ry + 28 < items_clip.y or ry > items_clip.bottom:
                continue
            row_rect = pygame.Rect(items_clip.x + 2, ry, items_clip.width - 4, 28)
            sel = self.selected_path == path
            bg = pal.accent if sel else pal.surface_2
            fg = 0x111114 if sel else pal.text
            draw_box(canvas, row_rect, bg, bg, radius=6, border_width=1, border_hex=pal.border)
            txt = ellipsize_text(label, f_row, row_rect.width - 12)
            _, th = f_row.size(txt)
            draw_label(canvas, txt, f_row, (row_rect.x + 6, row_rect.centery - th // 2), fg)
        canvas.set_clip(prev_clip)

        right_box = pygame.Rect(content_rect.x + 288, content_rect.y, max(240, content_rect.width - 288), content_rect.height)
        draw_box(canvas, right_box, pal.surface_2, pal.surface_2, radius=6, border_width=1, border_hex=pal.border)

        self.name_input.draw(canvas, pal, off)
        f_st = get_font(12)
        st_max = max(60, right_box.width - 178)
        draw_label(canvas, ellipsize_text(self.status_text, f_st, st_max), f_st, (right_box.x + 168, right_box.y + 14), pal.text_dim)
        self.editor.draw(canvas, pal, off)


class NotepadApp(AppView):
    app_id = "notepad"

    def __init__(self, shell: "Key5DesktopShell") -> None:
        super().__init__(shell)
        wdir = ensure_default_workspace_files()
        self.notes_path = wdir / "NOTES.TXT"
        initial = self.notes_path.read_text(encoding="utf-8", errors="replace") if self.notes_path.is_file() else ""
        self.status = "Ready"
        self.btn_save = UIButton(pygame.Rect(0, 0, 96, 28), "Save", self._save, radius=6)
        self.textarea = UITextInput(
            pygame.Rect(0, 36, 450, 246),
            text=initial,
            placeholder="Type your notes here...",
            multiline=True,
            max_length=16384,
            bg_role="surface_2",
        )
        self.textarea.focused = True

    def _save(self) -> None:
        try:
            self.notes_path.parent.mkdir(parents=True, exist_ok=True)
            self.notes_path.write_text(self.textarea.text, encoding="utf-8")
            self.status = "Saved to ~/Key5Files/NOTES.TXT"
            self.shell.sound.beep()
            files_view = self.shell.app_views.get("files")
            if isinstance(files_view, FilesApp):
                files_view.refresh()
        except Exception as exc:
            self.status = f"Save failed: {exc}"

    def on_geometry_changed(self, content_rect: pygame.Rect) -> None:
        self.textarea.rect = pygame.Rect(0, 36, content_rect.width, max(80, content_rect.height - 36))

    def handle_mouse_down(self, pos: tuple[int, int], button: int, content_rect: pygame.Rect) -> bool:
        if button != 1:
            return False
        off = content_rect.topleft
        if self.btn_save.handle_click(pos, off):
            return True
        return self.textarea.handle_click(pos, off)

    def handle_wheel(self, dy: int, pos: tuple[int, int], content_rect: pygame.Rect) -> bool:
        return self.textarea.handle_wheel(dy, pos, content_rect.topleft)

    def handle_key(self, event: pygame.event.Event) -> bool:
        return self.textarea.handle_key(event)

    def draw(self, canvas: GpuCanvas64, pal: Palette, content_rect: pygame.Rect) -> None:
        self.on_geometry_changed(content_rect)
        off = content_rect.topleft
        self.btn_save.top_hex = self.btn_save.bottom_hex = pal.accent
        self.btn_save.text_hex = 0x111114
        self.btn_save.draw(canvas, pal, off)
        f_st = get_font(12)
        draw_label(canvas, self.status, f_st, (content_rect.x + 110, content_rect.y + 6), pal.text_dim)
        self.textarea.draw(canvas, pal, off)


class TerminalApp(AppView):
    app_id = "terminal"

    BANNER = f"{OS_NAME} Terminal [v{OS_VERSION}] (Arch Linux / Key5GPU-64)\nType 'help' for built-in or Linux commands."

    def __init__(self, shell: "Key5DesktopShell") -> None:
        super().__init__(shell)
        self.output = UIScrollView(
            pygame.Rect(0, 0, 520, 250),
            text=self.BANNER,
            mono=True,
            font_size=13,
            text_role="good",
            bg_role="surface_2",
        )
        self.input = UITextInput(
            pygame.Rect(0, 260, 420, 34),
            placeholder="key5@Key5Linux:~$ enter command",
            multiline=False,
            mono=True,
            max_length=256,
            on_submit=lambda _: self.execute_command(),
        )
        self.input.focused = True
        self.btn_run = UIButton(pygame.Rect(428, 260, 88, 34), "Run", self.execute_command, radius=6)

    def on_geometry_changed(self, content_rect: pygame.Rect) -> None:
        in_y = max(60, content_rect.height - 34)
        self.output.rect = pygame.Rect(0, 0, content_rect.width, max(50, in_y - 8))
        run_w = 88
        self.input.rect = pygame.Rect(0, in_y, max(120, content_rect.width - run_w - 8), 34)
        self.btn_run.rect = pygame.Rect(content_rect.width - run_w, in_y, run_w, 34)

    def _append(self, block: str) -> None:
        combined = (self.output.text + "\n" + block).strip()
        if len(combined) > 8000:
            combined = combined[-8000:]
        self.output.set_text(combined, scroll_bottom=True)

    def execute_command(self, raw_override: Optional[str] = None) -> None:
        raw = (raw_override if raw_override is not None else self.input.text).strip()
        self.input.set_text("")
        if not raw:
            return
        parts = raw.split(maxsplit=1)
        cmd = parts[0].lower()
        arg = parts[1].strip() if len(parts) > 1 else ""
        prompt = f"\n[key5@{OS_NAME} ~]$ {raw}\n"
        wdir = ensure_default_workspace_files()

        if cmd == "help":
            self._append(
                prompt
                + "  dir | type <f> | del <f> | disk | save <n> <txt> | load <n>\n"
                + "  time | date | mem | ver | gpu | copyrights | id | theme | beep | lock | cls\n"
                + "  apps: notepad, snake, settings, browser, compiler\n"
                + "  Plus any Arch Linux shell command (uname -a, ls, nmcli, pacman -V, etc.)"
            )
        elif cmd == "ver":
            ov = get_system_overview()
            self._append(
                prompt
                + f"{OS_NAME} v{OS_VERSION} [Arch Linux base | {ov.kernel_release} | 64-bit Color]"
            )
        elif cmd == "gpu":
            ms = max(0.01, self.shell.last_render_ms)
            self._append(
                prompt
                + f"Engine : {self.shell.gpu_backend_label}\n"
                + "Color  : 64-bit per pixel (RGBA16F / RGBA16, 16-bit x 4 channels + IGN dither)\n"
                + f"Timing : {ms:.2f} ms/frame (~{1000.0 / ms:.0f} FPS theoretical)"
            )
        elif cmd in ("copyrights", "license", "licenses"):
            self._append(
                prompt
                + "Linux® Kernel: Copyright (C) Linus Torvalds & contributors (GPL-2.0 WITH Linux-syscall-note)\n"
                + "Arch Linux™: Copyright (C) Judd Vinet, Aaron Griffin, Levente Polyak & contributors\n"
                + f"OS Distribution: {OS_NAME} (see COPYRIGHTS.md and COPYING)"
            )
        elif cmd == "id":
            self._append(prompt + f"uid={os.getuid()} gid={os.getgid()}")
        elif cmd == "mem":
            ov = get_system_overview()
            self._append(prompt + f"Total RAM: {ov.total_ram_mb} MB | Available RAM: {ov.free_ram_mb} MB")
        elif cmd == "time":
            self._append(prompt + datetime.now().strftime("Time: %H:%M:%S"))
        elif cmd == "date":
            self._append(prompt + datetime.now().strftime("Date: %Y-%m-%d"))
        elif cmd == "dir":
            items = [f"{p.name} ({p.stat().st_size} B)" for p in sorted(wdir.iterdir()) if p.is_file()]
            self._append(prompt + ("\n".join(items) if items else "(empty)"))
        elif cmd == "type":
            if not arg:
                self._append(prompt + "Usage: type <filename>")
            else:
                target = wdir / os.path.basename(arg)
                if target.is_file():
                    self._append(prompt + target.read_text(encoding="utf-8", errors="replace")[:1000])
                else:
                    self._append(prompt + f"No such file: {arg}")
        elif cmd == "del":
            if not arg:
                self._append(prompt + "Usage: del <filename>")
            else:
                target = wdir / os.path.basename(arg)
                if target.is_file():
                    target.unlink()
                    self._append(prompt + f"Deleted {target.name}")
                else:
                    self._append(prompt + f"No such file: {arg}")
        elif cmd == "save":
            sp = arg.split(maxsplit=1)
            if not sp:
                self._append(prompt + "Usage: save NOTES.TXT hello")
            else:
                fname = os.path.basename(sp[0])
                txt = sp[1] if len(sp) > 1 else ""
                (wdir / fname).write_text(txt, encoding="utf-8")
                self._append(prompt + f"Saved ~/Key5Files/{fname}")
        elif cmd == "load":
            target = wdir / os.path.basename(arg) if arg else None
            if target and target.is_file():
                self._append(prompt + target.read_text(encoding="utf-8", errors="replace")[:1000])
            else:
                self._append(prompt + f"Nothing saved under {arg or '<empty>'}")
        elif cmd == "disk":
            ov = get_system_overview()
            self._append(prompt + f"Root filesystem: {ov.disk_free_gb:.1f} GB free / {ov.disk_total_gb:.1f} GB total")
        elif cmd == "theme":
            nxt = (self.shell.config.theme + 1) % len(THEME_NAMES)
            self.shell.select_theme(nxt)
            self._append(prompt + f"Theme: {THEME_NAMES[nxt]}")
        elif cmd == "beep":
            self.shell.sound.startup_chime()
            self._append(prompt + "Played startup chime.")
        elif cmd == "lock":
            self.shell.lock()
        elif cmd in ("cls", "clear"):
            self.output.set_text(self.BANNER, scroll_bottom=False)
        elif cmd in ("notepad", "snake", "settings", "browser", "files", "calculator"):
            self.shell.open_app(cmd)
            self._append(prompt + f"Opened {cmd.capitalize()}.")
        elif cmd == "compiler":
            self.shell.open_app("c_compiler")
            self._append(prompt + "Opened C Compiler.")
        elif cmd in ("reboot", "shutdown"):
            msg = request_power_action(cmd)
            self._append(prompt + msg)
        else:
            try:
                proc = subprocess.run(
                    raw,
                    shell=True,
                    cwd=str(wdir),
                    capture_output=True,
                    text=True,
                    timeout=3.0,
                )
                out = ((proc.stdout or "") + (proc.stderr or "")).strip()
                self._append(prompt + (out[:1500] if out else f"(exit {proc.returncode})"))
            except subprocess.TimeoutExpired:
                self._append(prompt + "Command timed out (3s interactive limit).")
            except Exception as exc:
                self._append(prompt + f"Error: {exc}")

    def handle_mouse_down(self, pos: tuple[int, int], button: int, content_rect: pygame.Rect) -> bool:
        if button != 1:
            return False
        off = content_rect.topleft
        if self.btn_run.handle_click(pos, off):
            return True
        return self.input.handle_click(pos, off)

    def handle_wheel(self, dy: int, pos: tuple[int, int], content_rect: pygame.Rect) -> bool:
        return self.output.handle_wheel(dy, pos, content_rect.topleft)

    def handle_key(self, event: pygame.event.Event) -> bool:
        return self.input.handle_key(event)

    def draw(self, canvas: GpuCanvas64, pal: Palette, content_rect: pygame.Rect) -> None:
        self.on_geometry_changed(content_rect)
        off = content_rect.topleft
        self.output.draw(canvas, pal, off)
        self.input.draw(canvas, pal, off)
        self.btn_run.top_hex = self.btn_run.bottom_hex = pal.accent
        self.btn_run.text_hex = 0x111114
        self.btn_run.draw(canvas, pal, off)


class CalculatorApp(AppView):
    app_id = "calculator"

    KEYS = (
        "7", "8", "9", "/",
        "4", "5", "6", "*",
        "1", "2", "3", "-",
        "C", "0", "=", "+",
    )

    def __init__(self, shell: "Key5DesktopShell") -> None:
        super().__init__(shell)
        self.acc = 0
        self.cur = 0
        self.op = ""
        self.new_entry = True
        self.display = "0"
        self.buttons: list[tuple[UIButton, bool]] = []
        for idx, key in enumerate(self.KEYS):
            row, col = divmod(idx, 4)
            is_op = col == 3 or key == "="
            btn = UIButton(
                pygame.Rect(col * 60, 56 + row * 58, 54, 50),
                key,
                on_click=lambda k=key: self.press(k),
                radius=10,
                font_size=16,
                bold=True,
            )
            self.buttons.append((btn, is_op))

    def _apply_pending(self) -> None:
        if self.op == "+":
            self.cur = self.acc + self.cur
        elif self.op == "-":
            self.cur = self.acc - self.cur
        elif self.op == "*":
            self.cur = self.acc * self.cur
        elif self.op == "/" and self.cur != 0:
            self.cur = int(self.acc / self.cur)

    def press(self, key: str) -> None:
        if key.isdigit():
            if self.new_entry:
                self.cur = 0
                self.new_entry = False
            self.cur = self.cur * 10 + int(key)
            self.display = str(self.cur)
        elif key == "C":
            self.acc = 0
            self.cur = 0
            self.op = ""
            self.new_entry = True
            self.display = "0"
        elif key == "=":
            self._apply_pending()
            self.op = ""
            self.new_entry = True
            self.display = str(self.cur)
        elif key in ("+", "-", "*", "/"):
            if not self.new_entry and self.op:
                self._apply_pending()
            self.acc = self.cur
            self.op = key
            self.new_entry = True
            self.display = str(self.cur)
        self.shell.sound.beep()

    def handle_mouse_down(self, pos: tuple[int, int], button: int, content_rect: pygame.Rect) -> bool:
        if button != 1:
            return False
        off = content_rect.topleft
        for btn, _ in self.buttons:
            if btn.handle_click(pos, off):
                return True
        return False

    def handle_key(self, event: pygame.event.Event) -> bool:
        if event.key in (pygame.K_RETURN, pygame.K_KP_ENTER):
            self.press("=")
            return True
        if event.key == pygame.K_ESCAPE:
            self.press("C")
            return True
        ch = event.unicode
        if ch in ("0", "1", "2", "3", "4", "5", "6", "7", "8", "9", "+", "-", "*", "/", "=", "c", "C"):
            self.press(ch.upper())
            return True
        return False

    def draw(self, canvas: GpuCanvas64, pal: Palette, content_rect: pygame.Rect) -> None:
        off = content_rect.topleft
        disp_rect = pygame.Rect(content_rect.x, content_rect.y, min(236, content_rect.width), 46)
        draw_box(canvas, disp_rect, pal.surface_2, pal.surface_2, radius=8)
        f_disp = get_font(22, bold=True)
        txt = ellipsize_text(self.display, f_disp, disp_rect.width - 16)
        tw, th = f_disp.size(txt)
        draw_label(canvas, txt, f_disp, (disp_rect.right - 10 - tw, disp_rect.centery - th // 2), pal.text)

        for btn, is_op in self.buttons:
            col = pal.warn if is_op else pal.surface_3
            btn.top_hex = btn.bottom_hex = col
            btn.text_hex = 0x111114 if is_op else pal.text
            btn.draw(canvas, pal, off)


class SnakeApp(AppView):
    app_id = "snake"
    COLS = 42
    ROWS = 25
    STEP_S = 0.14

    def __init__(self, shell: "Key5DesktopShell") -> None:
        super().__init__(shell)
        self.rng = random.Random(0x9E3779B9 ^ int(time.time() * 1000))
        self.cells: list[tuple[int, int]] = []
        self.food: tuple[int, int] = (10, 10)
        self.direction = (1, 0)
        self.want_dir = (1, 0)
        self.score = 0
        self.alive = True
        self.last_step = time.monotonic()
        self.cell_px = 8
        self.board_rect = pygame.Rect(0, 0, self.COLS * 8, self.ROWS * 8)

        self.dpad_btns = [
            UIButton(pygame.Rect(0, 0, 48, 48), icon=load_snake_icon("up", 28), on_click=lambda: self.set_dir(0, -1), radius=6),
            UIButton(pygame.Rect(0, 0, 48, 48), icon=load_snake_icon("right", 28), on_click=lambda: self.set_dir(1, 0), radius=6),
            UIButton(pygame.Rect(0, 0, 48, 48), icon=load_snake_icon("down", 28), on_click=lambda: self.set_dir(0, 1), radius=6),
            UIButton(pygame.Rect(0, 0, 48, 48), icon=load_snake_icon("left", 28), on_click=lambda: self.set_dir(-1, 0), radius=6),
        ]
        self.btn_restart = UIButton(
            pygame.Rect(0, 0, 48, 48), icon=load_snake_icon("restart", 28), on_click=self.restart, radius=6
        )
        self.btn_back = UIButton(
            pygame.Rect(0, 0, 48, 48), icon=load_snake_icon("back", 28), on_click=lambda: self.shell.close_app("snake"), radius=6
        )
        self.restart()

    def restart(self) -> None:
        cx, cy = self.COLS // 2, self.ROWS // 2
        self.cells = [(cx - i, cy) for i in range(5)]
        self.direction = (1, 0)
        self.want_dir = (1, 0)
        self.score = 0
        self.alive = True
        self.last_step = time.monotonic()
        self._place_food()

    def _place_food(self) -> None:
        occupied = set(self.cells)
        for _ in range(400):
            cand = (self.rng.randrange(self.COLS), self.rng.randrange(self.ROWS))
            if cand not in occupied:
                self.food = cand
                return

    def set_dir(self, dx: int, dy: int) -> None:
        if (dx, dy) != (-self.direction[0], -self.direction[1]):
            self.want_dir = (dx, dy)

    def tick(self, now_s: float) -> None:
        if not self.alive or now_s - self.last_step < self.STEP_S:
            return
        self.last_step = now_s
        self.direction = self.want_dir
        hx, hy = self.cells[0]
        nx, ny = hx + self.direction[0], hy + self.direction[1]
        if not (0 <= nx < self.COLS and 0 <= ny < self.ROWS):
            self.alive = False
            self.shell.sound.alert()
            return
        ate = (nx, ny) == self.food
        body_check = self.cells if ate else self.cells[:-1]
        if (nx, ny) in body_check:
            self.alive = False
            self.shell.sound.alert()
            return
        self.cells.insert(0, (nx, ny))
        if ate:
            self.score += 10
            self.shell.sound.beep()
            self._place_food()
        else:
            self.cells.pop()

    def on_geometry_changed(self, content_rect: pygame.Rect) -> None:
        btn_px = 56 if content_rect.width >= 900 else 42
        controls_w = btn_px * 3 + 16
        avail_w = max(120, content_rect.width - controls_w - 24)
        avail_h = max(100, content_rect.height - 28)
        cell = max(4, min(32, avail_w // self.COLS, avail_h // self.ROWS))
        self.cell_px = cell
        bw, bh = self.COLS * cell, self.ROWS * cell
        self.board_rect = pygame.Rect(0, 0, bw, bh)

        sx = bw + 18
        gap = 6
        dpad_y = 28
        step = btn_px + gap
        coords = ((1, 0), (2, 1), (1, 2), (0, 1))
        for btn, (gx, gy) in zip(self.dpad_btns, coords):
            btn.rect = pygame.Rect(sx + gx * step, dpad_y + gy * step, btn_px, btn_px)

        action_y = dpad_y + step * 3 + 8
        pair_w = btn_px * 2 + gap
        ax = sx + (controls_w - pair_w) // 2
        self.btn_restart.rect = pygame.Rect(ax, action_y, btn_px, btn_px)
        self.btn_back.rect = pygame.Rect(ax + btn_px + gap, action_y, btn_px, btn_px)

    def handle_mouse_down(self, pos: tuple[int, int], button: int, content_rect: pygame.Rect) -> bool:
        if button != 1:
            return False
        off = content_rect.topleft
        for b in (*self.dpad_btns, self.btn_restart, self.btn_back):
            if b.handle_click(pos, off):
                return True
        abs_board = self.board_rect.move(off)
        if abs_board.collidepoint(pos) and self.alive:
            hx = abs_board.x + self.cells[0][0] * self.cell_px + self.cell_px // 2
            hy = abs_board.y + self.cells[0][1] * self.cell_px + self.cell_px // 2
            dx, dy = pos[0] - hx, pos[1] - hy
            if abs(dx) > abs(dy):
                self.set_dir(1 if dx > 0 else -1, 0)
            else:
                self.set_dir(0, 1 if dy > 0 else -1)
            return True
        return False

    def handle_key(self, event: pygame.event.Event) -> bool:
        if event.key in (pygame.K_UP, pygame.K_w):
            self.set_dir(0, -1)
            return True
        if event.key in (pygame.K_DOWN, pygame.K_s):
            self.set_dir(0, 1)
            return True
        if event.key in (pygame.K_LEFT, pygame.K_a):
            self.set_dir(-1, 0)
            return True
        if event.key in (pygame.K_RIGHT, pygame.K_d):
            self.set_dir(1, 0)
            return True
        if event.key == pygame.K_r and not self.alive:
            self.restart()
            return True
        return False

    def draw(self, canvas: GpuCanvas64, pal: Palette, content_rect: pygame.Rect) -> None:
        self.on_geometry_changed(content_rect)
        off = content_rect.topleft
        abs_board = self.board_rect.move(off)
        draw_box(canvas, abs_board, 0x0B2E1A, 0x092414, radius=4)
        c = self.cell_px
        grid_w = 2 if c >= 20 else 1
        for x in range(0, abs_board.width, c * 3):
            draw_box(canvas, pygame.Rect(abs_board.x + x, abs_board.y, grid_w, abs_board.height), 0x134427)
        for y in range(0, abs_board.height, c * 3):
            draw_box(canvas, pygame.Rect(abs_board.x, abs_board.y + y, abs_board.width, grid_w), 0x134427)

        fx = abs_board.x + self.food[0] * c + c // 2
        fy = abs_board.y + self.food[1] * c + c // 2
        draw_circle(canvas, (fx, fy), max(2, c // 3), 0xFF5252)

        inset = max(1, c // 8)
        for idx, (sx, sy) in enumerate(self.cells):
            col = 0xFFFFFF if idx == 0 else 0x38BDF8
            cell_r = pygame.Rect(
                abs_board.x + sx * c + inset,
                abs_board.y + sy * c + inset,
                max(2, c - inset * 2),
                max(2, c - inset * 2),
            )
            draw_box(canvas, cell_r, col, col, radius=max(1, c // 5))

        f_score = get_font(14, bold=True)
        draw_label(canvas, f"Score: {self.score}  |  Len: {len(self.cells)}", f_score, (abs_board.right + 18, content_rect.y + 4), pal.text)

        f_st = get_font(12)
        status = "Arrows / WASD / D-pad / click board" if self.alive else "GAME OVER - press New"
        draw_label(canvas, status, f_st, (abs_board.x, abs_board.bottom + 6), pal.text_dim if self.alive else pal.danger)

        for b in (*self.dpad_btns, self.btn_restart, self.btn_back):
            b.top_hex = b.bottom_hex = pal.surface_3
            b.border_hex = pal.border
            b.draw(canvas, pal, off)

        f_lbl = get_font(11)
        for btn, txt in ((self.btn_restart, "New"), (self.btn_back, "Back")):
            tw, _ = f_lbl.size(txt)
            r = btn.rect.move(off)
            draw_label(canvas, txt, f_lbl, (r.centerx - tw // 2, r.bottom + 2), pal.text_dim)


class CCompilerApp(AppView):
    app_id = "c_compiler"

    DEFAULT_SOURCE = (
        "#include <stdio.h>\n\n"
        "int main(void) {\n"
        '    puts("Hello from Key5Linux on Arch Linux!");\n'
        "    return 0;\n"
        "}\n"
    )

    def __init__(self, shell: "Key5DesktopShell") -> None:
        super().__init__(shell)
        self.editor = UITextInput(
            pygame.Rect(0, 24, 680, 220),
            text=self.DEFAULT_SOURCE,
            multiline=True,
            mono=True,
            max_length=4096,
            bg_role="surface_2",
        )
        self.editor.focused = True
        self.btn_run_subset = UIButton(pygame.Rect(0, 252, 118, 32), "Run", self.run_subset, radius=6)
        self.btn_run_gcc = UIButton(pygame.Rect(126, 252, 156, 32), "Compile & Run (GCC)", self.run_gcc, radius=6)
        self.output = UIScrollView(
            pygame.Rect(0, 292, 680, 120),
            text="Press Run for the safe C subset interpreter, or Compile & Run (GCC) for native Arch Linux GCC.",
            mono=True,
            font_size=12,
            bg_role="surface_2",
        )

    def run_subset(self) -> None:
        ok, code, out = c_subset_compile(self.editor.text)
        if not ok:
            self.output.set_text(
                "C subset compile error. Supported in subset mode:\n"
                "int main(void) with int locals, assignments, return, puts, printf (%d, %i, %%).\n"
                "Tip: Click 'Compile & Run (GCC)' to compile full ISO C11 with Arch Linux GCC!"
            )
            return
        shown = out.rstrip("\n") if out else "(no text output)"
        self.output.set_text(f"Program output (Safe C subset)\n\n{shown}\n\nExit code: {code}")

    def run_gcc(self) -> None:
        ok, code, out = gcc_compile_and_run(self.editor.text)
        if not ok:
            self.output.set_text(f"GCC error (exit {code}):\n\n{out}")
            return
        shown = out.rstrip("\n") if out else "(no text output)"
        self.output.set_text(f"Program output (Native Arch GCC C11)\n\n{shown}\n\nExit code: {code}")

    def on_geometry_changed(self, content_rect: pygame.Rect) -> None:
        ed_h = max(140, (content_rect.height - 84) * 58 // 100)
        self.editor.rect = pygame.Rect(0, 24, content_rect.width, ed_h)
        btn_y = 24 + ed_h + 8
        self.btn_run_subset.rect = pygame.Rect(0, btn_y, 118, 32)
        self.btn_run_gcc.rect = pygame.Rect(126, btn_y, 168, 32)
        out_y = btn_y + 40
        self.output.rect = pygame.Rect(0, out_y, content_rect.width, max(60, content_rect.height - out_y))

    def handle_mouse_down(self, pos: tuple[int, int], button: int, content_rect: pygame.Rect) -> bool:
        if button != 1:
            return False
        off = content_rect.topleft
        if self.btn_run_subset.handle_click(pos, off) or self.btn_run_gcc.handle_click(pos, off):
            return True
        return self.editor.handle_click(pos, off)

    def handle_wheel(self, dy: int, pos: tuple[int, int], content_rect: pygame.Rect) -> bool:
        off = content_rect.topleft
        return self.editor.handle_wheel(dy, pos, off) or self.output.handle_wheel(dy, pos, off)

    def handle_key(self, event: pygame.event.Event) -> bool:
        return self.editor.handle_key(event)

    def draw(self, canvas: GpuCanvas64, pal: Palette, content_rect: pygame.Rect) -> None:
        self.on_geometry_changed(content_rect)
        off = content_rect.topleft
        f_hint = get_font(12)
        draw_label(
            canvas,
            "Safe C subset (ObsinOS-compatible) + full native Arch Linux GCC C11 compiler.",
            f_hint,
            (content_rect.x, content_rect.y + 2),
            pal.text_dim,
        )
        self.editor.draw(canvas, pal, off)
        self.btn_run_subset.top_hex = self.btn_run_subset.bottom_hex = pal.surface_3
        self.btn_run_gcc.top_hex = self.btn_run_gcc.bottom_hex = pal.accent
        self.btn_run_gcc.text_hex = 0x111114
        self.btn_run_subset.draw(canvas, pal, off)
        self.btn_run_gcc.draw(canvas, pal, off)
        self.output.draw(canvas, pal, off)


class SettingsApp(AppView):
    app_id = "settings"

    def __init__(self, shell: "Key5DesktopShell") -> None:
        super().__init__(shell)
        self.wallpaper_status = "64-bit RGBA16 wallpaper persisted in ~/.config/key5linux."
        self.btn_wallpaper = UIButton(
            pygame.Rect(10, 232, 280, 28),
            "Change wallpaper (save to disk)",
            self._change_wallpaper,
            radius=10,
        )
        self.btn_theme = UIButton(pygame.Rect(312, 0, 224, 34), "", self._cycle_theme, radius=6)
        self.btn_sound = UIButton(pygame.Rect(312, 40, 110, 32), "", self._toggle_sound, radius=6)
        self.btn_chime = UIButton(
            pygame.Rect(428, 40, 108, 32), "Test sound", lambda: self.shell.sound.startup_chime(), radius=6
        )
        self.slider_bright = UISlider(
            pygame.Rect(312, 98, 224, 14), 4, 20, self.shell.config.brightness, self.shell.set_brightness
        )
        self.slider_vol = UISlider(
            pygame.Rect(312, 140, 224, 14), 0, 20, self.shell.config.volume, self.shell.set_volume
        )
        self.btn_save = UIButton(pygame.Rect(312, 166, 224, 30), "Save settings", self._save_cfg, radius=6)
        self.btn_lock = UIButton(pygame.Rect(312, 202, 224, 30), "Lock screen", self.shell.lock, radius=6)
        self.btn_reboot = UIButton(
            pygame.Rect(312, 238, 108, 30), "Restart", lambda: request_power_action("reboot"), radius=6
        )
        self.btn_shut = UIButton(
            pygame.Rect(428, 238, 108, 30), "Shutdown", lambda: request_power_action("shutdown"), radius=6
        )

    def _change_wallpaper(self) -> None:
        saved = self.shell.wallpaper.toggle_wallpaper(self.shell.palette.accent)
        self.wallpaper_status = (
            "64-bit wallpaper changed and saved to disk." if saved else "Wallpaper changed for this session."
        )
        self.shell.sound.beep()

    def _cycle_theme(self) -> None:
        nxt = (self.shell.config.theme + 1) % len(THEME_NAMES)
        self.shell.select_theme(nxt)
        self.shell.config.save()

    def _toggle_sound(self) -> None:
        self.shell.set_volume(0 if self.shell.config.volume > 0 else 10)
        if self.shell.config.volume > 0:
            self.shell.sound.startup_chime()
        self.shell.config.save()

    def _save_cfg(self) -> None:
        self.shell.config.save()
        self.shell.sound.beep()

    def handle_mouse_down(self, pos: tuple[int, int], button: int, content_rect: pygame.Rect) -> bool:
        if button != 1:
            return False
        off = content_rect.topleft
        for b in (
            self.btn_wallpaper,
            self.btn_theme,
            self.btn_sound,
            self.btn_chime,
            self.btn_save,
            self.btn_lock,
            self.btn_reboot,
            self.btn_shut,
        ):
            if b.handle_click(pos, off):
                return True
        return self.slider_bright.handle_mouse_down(pos, off) or self.slider_vol.handle_mouse_down(pos, off)

    def handle_mouse_motion(
        self, pos: tuple[int, int], buttons: tuple[int, int, int], content_rect: pygame.Rect
    ) -> None:
        off = content_rect.topleft
        self.slider_bright.handle_mouse_motion(pos, buttons, off)
        self.slider_vol.handle_mouse_motion(pos, buttons, off)

    def handle_mouse_up(self) -> None:
        self.slider_bright.handle_mouse_up()
        self.slider_vol.handle_mouse_up()

    def draw(self, canvas: GpuCanvas64, pal: Palette, content_rect: pygame.Rect) -> None:
        off = content_rect.topleft
        self.slider_bright.value = self.shell.config.brightness
        self.slider_vol.value = self.shell.config.volume

        left_card = pygame.Rect(content_rect.x, content_rect.y, 300, max(268, content_rect.height))
        draw_box(canvas, left_card, pal.surface_2, pal.surface_2, radius=8, border_width=1, border_hex=pal.border)

        f_hdr = get_font(15, bold=True)
        draw_label(canvas, "System overview", f_hdr, (left_card.x + 10, left_card.y + 8), pal.accent)

        ov = get_system_overview()
        ms = max(0.01, self.shell.last_render_ms)
        info_lines = [
            ov.os_name,
            f"Kernel: {ov.kernel_release}",
            f"Display: {self.shell.width}x{self.shell.height} (64-bit RGBA16F)",
            f"GPU: {self.shell.gpu_backend_label} ({ms:.2f} ms)",
            f"Memory: {ov.free_ram_mb} / {ov.total_ram_mb} MB free",
            f"Tasks: {ov.proc_count} procs | {ov.thread_count} threads",
            f"Disk (/): {ov.disk_free_gb:.1f} / {ov.disk_total_gb:.1f} GB free",
            f"RTC: {ov.rtc_str}",
            "Copyright © Linux® (GPL-2.0) & Arch Linux™",
        ]
        f_info = get_font(11)
        y = left_card.y + 32
        for ln in info_lines:
            draw_label(canvas, ellipsize_text(ln, f_info, 280), f_info, (left_card.x + 10, y), pal.text)
            y += 18

        draw_label(
            canvas,
            ellipsize_text(self.wallpaper_status, f_info, 280),
            f_info,
            (left_card.x + 10, left_card.y + 206),
            pal.text_dim,
        )
        self.btn_wallpaper.top_hex = self.btn_wallpaper.bottom_hex = pal.surface_3
        self.btn_wallpaper.border_hex = pal.border
        self.btn_wallpaper.draw(canvas, pal, off)

        self.btn_theme.label = f"Theme: {THEME_NAMES[self.shell.config.theme]}"
        self.btn_theme.top_hex = self.btn_theme.bottom_hex = pal.accent
        self.btn_theme.text_hex = 0x111114

        self.btn_sound.label = f"Sound: {'ON' if self.shell.config.volume > 0 else 'MUTE'}"
        self.btn_sound.top_hex = self.btn_sound.bottom_hex = pal.surface_3
        self.btn_chime.top_hex = self.btn_chime.bottom_hex = pal.surface_3
        self.btn_save.top_hex = self.btn_save.bottom_hex = pal.surface_3
        self.btn_lock.top_hex = self.btn_lock.bottom_hex = pal.surface_2
        self.btn_reboot.top_hex = self.btn_reboot.bottom_hex = pal.warn
        self.btn_reboot.text_hex = 0x111114
        self.btn_shut.top_hex = self.btn_shut.bottom_hex = pal.danger

        for b in (
            self.btn_theme,
            self.btn_sound,
            self.btn_chime,
            self.btn_save,
            self.btn_lock,
            self.btn_reboot,
            self.btn_shut,
        ):
            b.draw(canvas, pal, off)

        f_lbl = get_font(12)
        draw_label(
            canvas,
            f"Brightness: {self.shell.config.brightness * 5}%",
            f_lbl,
            (content_rect.x + 312, content_rect.y + 78),
            pal.text_dim,
        )
        self.slider_bright.draw(canvas, pal, off)
        draw_label(
            canvas,
            f"Volume: {self.shell.config.volume * 5}%",
            f_lbl,
            (content_rect.x + 312, content_rect.y + 120),
            pal.text_dim,
        )
        self.slider_vol.draw(canvas, pal, off)


class BrowserApp(AppView):
    app_id = "browser"

    def __init__(self, shell: "Key5DesktopShell") -> None:
        super().__init__(shell)
        self.url_input = UITextInput(
            pygame.Rect(0, 0, 560, 34),
            text="https://archlinux.org/",
            multiline=False,
            max_length=511,
            on_submit=lambda _: self.go(),
        )
        self.url_input.focused = True
        self.btn_go = UIButton(pygame.Rect(568, 0, 82, 34), "Go", self.go, radius=6)
        self.status_text = (
            f"Enter an HTTP(S) URL and press Go. {OS_NAME} verifies TLS certificates via system CA roots."
        )
        self.page_view = UIScrollView(
            pygame.Rect(0, 64, 660, 340),
            text=(
                f"{OS_NAME} HTTP/HTTPS Preview Browser (Arch Linux)\n\n"
                "• Verified TLS certificate chain & hostname checking\n"
                "• Extracts clean text and previews the first page image\n"
                "• Respects all Linux® and Arch Linux™ open-source licenses"
            ),
            bg_role="surface_2",
        )

    def go(self) -> None:
        url = self.url_input.text.strip()
        if not url:
            return
        if "://" not in url:
            url = "https://" + url
            self.url_input.set_text(url)
        self.status_text = f"Connecting to {url}..."
        self.page_view.image = None
        self.page_view.set_text("Loading page...")

        def _done(_ok: bool, _status: int, status_line: str, text_body: str, img: Optional[pygame.Surface]) -> None:
            self.status_text = status_line
            self.page_view.image = img
            if text_body:
                self.page_view.set_text(text_body)

        fetch_url_async(url, _done)

    def on_geometry_changed(self, content_rect: pygame.Rect) -> None:
        go_w = 82
        self.url_input.rect = pygame.Rect(0, 0, max(160, content_rect.width - go_w - 8), 34)
        self.btn_go.rect = pygame.Rect(content_rect.width - go_w, 0, go_w, 34)
        self.page_view.rect = pygame.Rect(0, 64, content_rect.width, max(80, content_rect.height - 64))

    def handle_mouse_down(self, pos: tuple[int, int], button: int, content_rect: pygame.Rect) -> bool:
        if button != 1:
            return False
        off = content_rect.topleft
        if self.btn_go.handle_click(pos, off):
            return True
        return self.url_input.handle_click(pos, off)

    def handle_wheel(self, dy: int, pos: tuple[int, int], content_rect: pygame.Rect) -> bool:
        return self.page_view.handle_wheel(dy, pos, content_rect.topleft)

    def handle_key(self, event: pygame.event.Event) -> bool:
        return self.url_input.handle_key(event)

    def draw(self, canvas: GpuCanvas64, pal: Palette, content_rect: pygame.Rect) -> None:
        self.on_geometry_changed(content_rect)
        off = content_rect.topleft
        self.url_input.draw(canvas, pal, off)
        self.btn_go.top_hex = self.btn_go.bottom_hex = pal.accent
        self.btn_go.text_hex = 0x111114
        self.btn_go.draw(canvas, pal, off)

        f_st = get_font(11)
        lines = wrap_text(self.status_text, f_st, content_rect.width)
        draw_label(
            canvas,
            ellipsize_text(lines[0], f_st, content_rect.width),
            f_st,
            (content_rect.x, content_rect.y + 40),
            pal.text_dim,
        )
        self.page_view.draw(canvas, pal, off)
