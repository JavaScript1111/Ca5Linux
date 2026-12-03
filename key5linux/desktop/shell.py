"""Key5Linux Fluent Desktop Shell for Arch Linux (modeled 1:1 on ObsinOS, without LVGL),
powered by the native Key5GPU-64 (OpenGL 3.3 GL_RGBA16F + C11 SIMD 64-bit RGBA16) renderer."""

from __future__ import annotations

import argparse
from datetime import datetime
from http import HTTPStatus
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import io
import json
import os
import threading
import time
from typing import Dict, List, Optional, Tuple

import pygame

from . import OS_NAME
from .apps import (
    AppView,
    BrowserApp,
    CCompilerApp,
    CalculatorApp,
    FilesApp,
    NotepadApp,
    SettingsApp,
    SnakeApp,
    TerminalApp,
)
from .gpu64 import GpuCanvas64, save_png64
from .system_bridge import (
    SoundController,
    WifiNetwork,
    arch_auto_connect_async,
    arch_connect_wifi_async,
    arch_scan_wifi_async,
    check_internet_async,
    get_battery_label,
    get_network_status,
    request_power_action,
)
from .theme import (
    PALETTES,
    TASKBAR_BORDER,
    TASKBAR_COLOR,
    TASKBAR_GRAD_COLOR,
    TASKBAR_HEIGHT,
    THEME_NAMES,
    USER_APP_SPECS,
    Key5Config,
    Palette,
    WallpaperManager,
    draw_box,
    draw_circle,
    draw_label,
    draw_label_centered,
    ellipsize_text,
    get_font,
    wrap_text,
)
from .widgets import UIButton, UICheckbox, UISlider, UITextInput, WindowFrame


APP_WINDOW_SPECS: Dict[str, tuple[str, int, int, int, int, type[AppView]]] = {
    "files": ("Files", 38, 38, 720, 460, FilesApp),
    "notepad": ("Notepad - ~/Key5Files/NOTES.TXT", 120, 74, 470, 340, NotepadApp),
    "terminal": ("Terminal", 180, 96, 540, 350, TerminalApp),
    "calculator": ("Calculator", 320, 86, 260, 344, CalculatorApp),
    "snake": ("Snake", 170, 70, 560, 340, SnakeApp),
    "c_compiler": ("C Compiler (safe subset + Arch GCC)", 120, 54, 700, 470, CCompilerApp),
    "settings": ("Settings", 220, 90, 560, 340, SettingsApp),
    "browser": ("Browser (HTTP/HTTPS preview)", 48, 36, 700, 460, BrowserApp),
}


class _FloatingModal:
    """Draggable floating utility dialog (Network status & Application root access)."""

    def __init__(self, rect: pygame.Rect, title: str) -> None:
        self.rect = pygame.Rect(rect)
        self.title = title
        self.visible = False
        self.drag_active = False
        self.drag_moved = False
        self.drag_mouse_start = (0, 0)
        self.drag_pos_start = (rect.x, rect.y)

    def start_drag_if_hit(self, pos: tuple[int, int]) -> bool:
        tbar = pygame.Rect(self.rect.x, self.rect.y, self.rect.width, 32)
        if tbar.collidepoint(pos):
            self.drag_active = True
            self.drag_moved = False
            self.drag_mouse_start = pos
            self.drag_pos_start = self.rect.topleft
            return True
        return False

    def update_drag(self, pos: tuple[int, int], left_down: bool, screen_w: int, screen_h: int) -> None:
        if not self.drag_active:
            return
        if not left_down or not self.visible:
            self.drag_active = False
            return
        dx = pos[0] - self.drag_mouse_start[0]
        dy = pos[1] - self.drag_mouse_start[1]
        if not self.drag_moved:
            if abs(dx) > 5 or abs(dy) > 5:
                self.drag_moved = True
            else:
                return
        max_x = max(0, screen_w - self.rect.width)
        max_y = max(0, screen_h - TASKBAR_HEIGHT - self.rect.height)
        self.rect.x = max(0, min(max_x, self.drag_pos_start[0] + dx))
        self.rect.y = max(0, min(max_y, self.drag_pos_start[1] + dy))


class Key5DesktopShell:
    """Full Key5Linux desktop shell on Arch Linux reproducing ObsinOS UI & UX."""

    def __init__(
        self,
        width: int = 1280,
        height: int = 720,
        offscreen: bool = False,
        gpu_canvas: Optional[GpuCanvas64] = None,
    ) -> None:
        self.width = width
        self.height = height
        self.offscreen = offscreen
        self.lock_mutex = threading.RLock()

        self.gpu_canvas = gpu_canvas or GpuCanvas64(
            width=width,
            height=height,
            try_hw_gl=(not offscreen and os.environ.get("SDL_VIDEODRIVER") != "dummy"),
        )
        self.last_render_ms: float = 0.8
        self.gpu_backend_label: str = self.gpu_canvas.backend_name

        self.config = Key5Config()
        self.wallpaper = WallpaperManager(self.config)
        self.sound = SoundController(self.config.volume)

        self.windows: Dict[str, WindowFrame] = {}
        self.app_views: Dict[str, AppView] = {}
        self.z_order: List[str] = []  # back -> front
        self.fullscreen_app: Optional[str] = None

        self.start_menu_open = False
        self.start_menu_opened_at = 0.0
        self.cc_open = False
        self.context_menu_open = False
        self.context_menu_pos = (0, 0)
        self.locked = False
        self.files_root_granted = False

        self.pointer_pos = (width // 2, height // 2)
        self.left_button_down = False

        # Cached status polled once per second
        self._last_poll_sec = -1
        self.battery_text = "BAT N/A"
        self.net_short_text = "Network\nOffline"
        self.net_detail_text = ""
        self.net_has_ip = False
        self.net_busy = False
        self.internet_test_override = ""
        self.wifi_networks: List[WifiNetwork] = []
        self.wifi_list_hint = "Click 'Scan Wi-Fi' to list Arch Linux wireless networks (nmcli / iwctl)."

        # ObsinOS-styled Arch Linux Network Manager popup (opened from the ObsinOS taskbar button)
        self.net_modal = _FloatingModal(
            pygame.Rect((width - 448) // 2, (height - 332) // 2, 448, 332),
            "Arch Linux Network — drag to move",
        )
        self.net_btn_dhcp = UIButton(
            pygame.Rect(14, 96, 98, 28),
            "Auto DHCP",
            self._run_arch_dhcp,
            top_hex=0x2B5B44,
            bottom_hex=0x1E4030,
            radius=6,
            font_size=12,
        )
        self.net_btn_scan = UIButton(
            pygame.Rect(120, 96, 98, 28),
            "Scan Wi-Fi",
            self._run_wifi_scan,
            top_hex=0x383838,
            bottom_hex=0x252525,
            radius=6,
            font_size=12,
        )
        self.net_btn_test = UIButton(
            pygame.Rect(226, 96, 118, 28),
            "Test Internet",
            self._run_internet_test,
            top_hex=0x315A9B,
            bottom_hex=0x234477,
            radius=6,
            font_size=12,
        )
        self.net_btn_close = UIButton(
            pygame.Rect(352, 96, 82, 28),
            "Close",
            lambda: setattr(self.net_modal, "visible", False),
            top_hex=0x333333,
            bottom_hex=0x242424,
            radius=6,
            font_size=12,
        )
        self.net_ssid_input = UITextInput(
            pygame.Rect(14, 250, 184, 30),
            placeholder="Wi-Fi SSID",
            multiline=False,
            max_length=64,
            font_size=12,
            bg_role="surface_2",
        )
        self.net_pass_input = UITextInput(
            pygame.Rect(206, 250, 228, 30),
            placeholder="WPA2/WPA3 password (optional)",
            multiline=False,
            password=True,
            max_length=128,
            font_size=12,
            bg_role="surface_2",
            on_submit=lambda _: self._run_wifi_connect(),
        )
        self.net_btn_connect_wifi = UIButton(
            pygame.Rect(14, 288, 420, 30),
            "Connect Wi-Fi (Arch NetworkManager / iwd)",
            self._run_wifi_connect,
            radius=6,
            font_size=12,
            bold=True,
        )

        self.root_modal = _FloatingModal(
            pygame.Rect((width - 430) // 2, (height - 254) // 2, 430, 254),
            "Application root access — drag to move",
        )
        self.root_checkbox = UICheckbox(
            (20, 112),
            "Allow Files app to create, edit, and delete (session only)",
            checked=False,
            on_toggle=self._on_root_toggle,
        )
        self.root_btn_done = UIButton(
            pygame.Rect(332, 208, 82, 30),
            "Done",
            lambda: setattr(self.root_modal, "visible", False),
            top_hex=0x333333,
            bottom_hex=0x242424,
            radius=6,
        )

        self.cc_slider = UISlider(
            pygame.Rect(16, 146, 216, 14), 4, 20, self.config.brightness, self.set_brightness
        )
        self._poll_system_status(force=True)

    @property
    def palette(self) -> Palette:
        return PALETTES[self.config.theme % len(PALETTES)]

    def select_theme(self, theme_idx: int) -> None:
        self.config.theme = int(theme_idx) % len(PALETTES)
        if self.config.custom_wallpaper:
            self.wallpaper.invalidate()

    def set_brightness(self, level: int) -> None:
        self.config.brightness = max(4, min(20, int(level)))
        self.cc_slider.value = self.config.brightness

    def set_volume(self, level: int) -> None:
        self.config.volume = max(0, min(20, int(level)))
        self.sound.set_volume(self.config.volume)

    def lock(self) -> None:
        self.start_menu_open = False
        self.cc_open = False
        self.context_menu_open = False
        self.locked = True

    def unlock(self) -> None:
        self.locked = False

    def _on_root_toggle(self, checked: bool) -> None:
        self.files_root_granted = checked
        view = self.app_views.get("files")
        if isinstance(view, FilesApp):
            view.refresh()

    def _run_arch_dhcp(self) -> None:
        if self.net_busy:
            return
        self.net_busy = True
        self.internet_test_override = "Connecting Arch Linux wired Ethernet / renewing DHCP lease..."

        def _done(_ok: bool, msg: str) -> None:
            self.net_busy = False
            self.internet_test_override = msg
            self._poll_system_status(force=True)

        arch_auto_connect_async(_done)

    def _run_wifi_scan(self) -> None:
        if self.net_busy:
            return
        self.net_busy = True
        self.wifi_list_hint = "Scanning nearby Wi-Fi networks via Arch Linux nmcli / iwctl..."

        def _done(_ok: bool, msg: str, nets: List[WifiNetwork]) -> None:
            self.net_busy = False
            self.wifi_networks = nets
            self.wifi_list_hint = msg
            self.internet_test_override = msg

        arch_scan_wifi_async(_done)

    def _run_wifi_connect(self) -> None:
        if self.net_busy:
            return
        ssid = self.net_ssid_input.text.strip()
        pwd = self.net_pass_input.text
        if not ssid:
            self.internet_test_override = "Select a Wi-Fi network from the list or type its SSID first."
            return
        self.net_busy = True
        self.internet_test_override = f"Connecting to Wi-Fi '{ssid}' via Arch Linux NetworkManager / iwd..."

        def _done(ok: bool, msg: str) -> None:
            self.net_busy = False
            self.internet_test_override = msg
            if ok:
                self.net_pass_input.set_text("")
            self._poll_system_status(force=True)

        arch_connect_wifi_async(ssid, pwd, _done)

    def _run_internet_test(self) -> None:
        if self.net_busy:
            return
        self.net_busy = True
        self.internet_test_override = "Testing DNS resolution and verified TLS HTTPS handshake..."

        def _done(_ok: bool, msg: str) -> None:
            self.net_busy = False
            self.internet_test_override = msg
            self._poll_system_status(force=True)

        check_internet_async(_done)

    def _poll_system_status(self, force: bool = False) -> None:
        sec = int(time.monotonic())
        if not force and sec == self._last_poll_sec:
            return
        self._last_poll_sec = sec
        self.battery_text = get_battery_label()
        short, detail, has_ip, _ = get_network_status()
        self.net_short_text = short
        self.net_detail_text = detail
        self.net_has_ip = has_ip

    def open_app(self, app_id: str) -> None:
        if app_id not in APP_WINDOW_SPECS:
            return
        if self.fullscreen_app and self.fullscreen_app != app_id:
            self.restore_fullscreen(self.fullscreen_app)
        self.start_menu_open = False
        self.cc_open = False
        self.context_menu_open = False

        if app_id in self.windows:
            win = self.windows[app_id]
            was_min = win.minimized
            win.minimized = False
            if was_min:
                win.trigger_open_anim()
            self.activate_window(app_id)
            return

        title, x, y, w, h, view_cls = APP_WINDOW_SPECS[app_id]
        win = WindowFrame(
            app_id=app_id,
            title=title,
            x=x,
            y=y,
            w=w,
            h=h,
            screen_w=self.width,
            screen_h=self.height,
            on_close=self.close_app,
            on_minimize=self.minimize_app,
            on_toggle_fullscreen=self.toggle_fullscreen_app,
        )
        view = view_cls(self)
        self.windows[app_id] = win
        self.app_views[app_id] = view
        self.activate_window(app_id)
        view.on_geometry_changed(win.content_rect())

    def activate_window(self, app_id: str) -> None:
        if app_id not in self.windows:
            return
        win = self.windows[app_id]
        win.clamp_to_workarea(self.width, self.height)
        if app_id in self.z_order:
            self.z_order.remove(app_id)
        self.z_order.append(app_id)

    def close_app(self, app_id: str) -> None:
        if self.fullscreen_app == app_id:
            self.restore_fullscreen(app_id)
        self.windows.pop(app_id, None)
        self.app_views.pop(app_id, None)
        if app_id in self.z_order:
            self.z_order.remove(app_id)

    def minimize_app(self, app_id: str) -> None:
        if app_id in self.windows:
            self.windows[app_id].minimized = True

    def restore_fullscreen(self, app_id: Optional[str] = None) -> None:
        target = app_id or self.fullscreen_app
        if not target or target not in self.windows:
            self.fullscreen_app = None
            return
        win = self.windows[target]
        if not win.maximized:
            return
        win.maximized = False
        win.rect = win.saved_rect.copy()
        win.clamp_to_workarea(self.width, self.height)
        self.fullscreen_app = None
        if target in self.app_views:
            self.app_views[target].on_geometry_changed(win.content_rect())

    def toggle_fullscreen_app(self, app_id: str) -> None:
        if app_id not in self.windows:
            return
        win = self.windows[app_id]
        if win.maximized:
            self.restore_fullscreen(app_id)
        else:
            if self.fullscreen_app and self.fullscreen_app != app_id:
                self.restore_fullscreen(self.fullscreen_app)
            win.saved_rect = win.rect.copy()
            win.rect = pygame.Rect(0, 0, self.width, self.height)
            win.maximized = True
            self.fullscreen_app = app_id
            self.start_menu_open = False
            self.cc_open = False
            self.context_menu_open = False
            if app_id in self.app_views:
                self.app_views[app_id].on_geometry_changed(win.content_rect())
        self.activate_window(app_id)

    def active_app_id(self) -> Optional[str]:
        for app_id in reversed(self.z_order):
            win = self.windows.get(app_id)
            if win and not win.minimized:
                return app_id
        return None

    # --- Layout geometries matching ObsinOS desktop.c ---

    def _desktop_icon_rect(self, index: int) -> pygame.Rect:
        col = index % 2
        row = index // 2
        return pygame.Rect(20 + col * 114, 20 + row * 84, 100, 78)

    def _taskbar_rect(self) -> pygame.Rect:
        return pygame.Rect(0, self.height - TASKBAR_HEIGHT, self.width, TASKBAR_HEIGHT)

    def _start_btn_rect(self) -> pygame.Rect:
        return pygame.Rect((self.width - 80) // 2, self.height - TASKBAR_HEIGHT + 6, 80, 32)

    def _clock_rect(self) -> pygame.Rect:
        return pygame.Rect(6, self.height - TASKBAR_HEIGHT + 3, 112, 38)

    def _tray_sound_rect(self) -> pygame.Rect:
        return pygame.Rect(self.width - 192, self.height - TASKBAR_HEIGHT + 1, 58, 42)

    def _tray_net_rect(self) -> pygame.Rect:
        return pygame.Rect(self.width - 130, self.height - TASKBAR_HEIGHT + 1, 78, 42)

    def _tray_cc_btn_rect(self) -> pygame.Rect:
        return pygame.Rect(self.width - 48, self.height - TASKBAR_HEIGHT + 5, 42, 34)

    def _start_menu_rect(self) -> pygame.Rect:
        sm_h = min(472, self.height - TASKBAR_HEIGHT - 12)
        return pygame.Rect(0, self.height - TASKBAR_HEIGHT - sm_h, 456, sm_h)

    def _cc_rect(self) -> pygame.Rect:
        return pygame.Rect(self.width - 258, self.height - TASKBAR_HEIGHT - 242, 250, 236)

    def _fullscreen_restore_rect(self) -> pygame.Rect:
        return pygame.Rect((self.width - 26) // 2, 3, 26, 22)

    # --- Event handling ---

    def handle_event(self, event: pygame.event.Event) -> None:
        with self.lock_mutex:
            if event.type == pygame.MOUSEMOTION:
                self.pointer_pos = event.pos
                buttons = getattr(event, "buttons", (1 if self.left_button_down else 0, 0, 0))
                self._on_mouse_motion(event.pos, buttons)
            elif event.type == pygame.MOUSEBUTTONDOWN:
                self.pointer_pos = event.pos
                if event.button == 1:
                    self.left_button_down = True
                if event.button in (4, 5):
                    self._on_mouse_wheel(1 if event.button == 4 else -1, event.pos)
                else:
                    self._on_mouse_down(event.pos, event.button)
            elif event.type == pygame.MOUSEBUTTONUP:
                self.pointer_pos = event.pos
                if event.button == 1:
                    self.left_button_down = False
                self._on_mouse_up()
            elif event.type == pygame.MOUSEWHEEL:
                self._on_mouse_wheel(event.y, self.pointer_pos)
            elif event.type == pygame.KEYDOWN:
                self._on_key_down(event)

    def _on_mouse_motion(self, pos: tuple[int, int], buttons: tuple[int, int, int]) -> None:
        if self.locked:
            return
        left_down = bool(buttons[0])
        for win in self.windows.values():
            win.update_drag(pos, left_down, self.width, self.height)
        self.net_modal.update_drag(pos, left_down, self.width, self.height)
        self.root_modal.update_drag(pos, left_down, self.width, self.height)
        if self.cc_open:
            self.cc_slider.handle_mouse_motion(pos, buttons, self._cc_rect().topleft)
        active = self.active_app_id()
        if active and active in self.app_views:
            self.app_views[active].handle_mouse_motion(pos, buttons, self.windows[active].content_rect())

    def _on_mouse_up(self) -> None:
        for win in self.windows.values():
            win.drag_active = False
        self.net_modal.drag_active = False
        self.root_modal.drag_active = False
        self.cc_slider.handle_mouse_up()
        for view in self.app_views.values():
            view.handle_mouse_up()

    def _on_mouse_wheel(self, dy: int, pos: tuple[int, int]) -> None:
        if self.locked:
            return
        for app_id in reversed(self.z_order):
            win = self.windows.get(app_id)
            if win and not win.minimized and win.rect.collidepoint(pos):
                self.app_views[app_id].handle_wheel(dy, pos, win.content_rect())
                return

    def _on_key_down(self, event: pygame.event.Event) -> None:
        if self.locked:
            if event.key in (pygame.K_RETURN, pygame.K_KP_ENTER, pygame.K_SPACE):
                self.unlock()
            return
        if event.key == pygame.K_ESCAPE:
            if self.start_menu_open or self.cc_open or self.context_menu_open or self.net_modal.visible:
                self.start_menu_open = False
                self.cc_open = False
                self.context_menu_open = False
                self.net_modal.visible = False
                self.net_ssid_input.focused = False
                self.net_pass_input.focused = False
                return
        if self.net_modal.visible and (self.net_ssid_input.focused or self.net_pass_input.focused):
            if self.net_ssid_input.handle_key(event) or self.net_pass_input.handle_key(event):
                return
        active = self.active_app_id()
        if active and active in self.app_views:
            self.app_views[active].handle_key(event)

    def _on_mouse_down(self, pos: tuple[int, int], button: int) -> None:
        if self.locked:
            self.unlock()
            return

        if button == 3:
            if self.fullscreen_app is None and pos[1] < self.height - TASKBAR_HEIGHT:
                hit_win = any(
                    not w.minimized and w.rect.collidepoint(pos) for w in self.windows.values()
                )
                if not hit_win:
                    self.start_menu_open = False
                    self.cc_open = False
                    mx = max(0, min(self.width - 244, pos[0]))
                    my = max(0, min(self.height - TASKBAR_HEIGHT - 106, pos[1]))
                    self.context_menu_pos = (mx, my)
                    self.context_menu_open = True
            return

        if button != 1:
            return

        if self.fullscreen_app is not None and self._fullscreen_restore_rect().collidepoint(pos):
            self.restore_fullscreen(self.fullscreen_app)
            return

        if self.context_menu_open:
            cm_rect = pygame.Rect(self.context_menu_pos[0], self.context_menu_pos[1], 244, 106)
            if cm_rect.collidepoint(pos):
                b_files = pygame.Rect(cm_rect.x + 12, cm_rect.y + 38, 106, 28)
                b_cc = pygame.Rect(cm_rect.x + 126, cm_rect.y + 38, 106, 28)
                b_close = pygame.Rect(cm_rect.x + 12, cm_rect.y + 72, 220, 26)
                if b_files.collidepoint(pos):
                    self.context_menu_open = False
                    self.open_app("files")
                elif b_cc.collidepoint(pos):
                    self.context_menu_open = False
                    self.cc_open = True
                elif b_close.collidepoint(pos):
                    self.context_menu_open = False
                return
            self.context_menu_open = False

        if self.start_menu_open:
            sm = self._start_menu_rect()
            if sm.collidepoint(pos):
                self._handle_start_menu_click(pos, sm)
                return
            if not self._start_btn_rect().collidepoint(pos):
                self.start_menu_open = False

        if self.cc_open:
            cc = self._cc_rect()
            if cc.collidepoint(pos):
                self._handle_cc_click(pos, cc)
                return
            if not self._tray_cc_btn_rect().collidepoint(pos) and not self._clock_rect().collidepoint(pos):
                self.cc_open = False

        if self.root_modal.visible and self.root_modal.rect.collidepoint(pos):
            off = self.root_modal.rect.topleft
            if self.root_btn_done.handle_click(pos, off) or self.root_checkbox.handle_click(pos, off):
                return
            self.root_modal.start_drag_if_hit(pos)
            return

        if self.net_modal.visible and self.net_modal.rect.collidepoint(pos):
            off = self.net_modal.rect.topleft
            for b in (
                self.net_btn_dhcp,
                self.net_btn_scan,
                self.net_btn_test,
                self.net_btn_close,
                self.net_btn_connect_wifi,
            ):
                if b.handle_click(pos, off):
                    return
            if self.net_ssid_input.handle_click(pos, off):
                self.net_pass_input.focused = False
                return
            if self.net_pass_input.handle_click(pos, off):
                self.net_ssid_input.focused = False
                return
            self.net_ssid_input.focused = False
            self.net_pass_input.focused = False

            wifi_box = pygame.Rect(self.net_modal.rect.x + 14, self.net_modal.rect.y + 132, 420, 110)
            if wifi_box.collidepoint(pos) and self.wifi_networks:
                idx = (pos[1] - (wifi_box.y + 6)) // 24
                if 0 <= idx < min(4, len(self.wifi_networks)):
                    chosen = self.wifi_networks[idx]
                    self.net_ssid_input.set_text(chosen.ssid)
                    self.net_pass_input.focused = chosen.security.upper() not in ("", "NONE", "OPEN", "--")
                    return

            self.net_modal.start_drag_if_hit(pos)
            return

        if self.fullscreen_app is None and self._taskbar_rect().collidepoint(pos):
            if self._start_btn_rect().collidepoint(pos):
                self.cc_open = False
                self.start_menu_open = not self.start_menu_open
                if self.start_menu_open:
                    self.start_menu_opened_at = time.monotonic()
                return
            if self._tray_sound_rect().collidepoint(pos):
                self.set_volume(0 if self.config.volume > 0 else 10)
                if self.config.volume > 0:
                    self.sound.beep()
                self.config.save()
                return
            if self._tray_net_rect().collidepoint(pos):
                self.internet_test_override = ""
                self.net_modal.visible = not self.net_modal.visible
                return
            if self._tray_cc_btn_rect().collidepoint(pos) or self._clock_rect().collidepoint(pos):
                self.start_menu_open = False
                self.cc_open = not self.cc_open
                return
            for idx, app_id in enumerate(list(self.windows.keys())):
                pill = pygame.Rect(126 + idx * 82, self.height - TASKBAR_HEIGHT + 7, 78, 30)
                if pill.right < self._start_btn_rect().left - 8 and pill.collidepoint(pos):
                    win = self.windows[app_id]
                    if win.minimized:
                        win.minimized = False
                        win.trigger_open_anim()
                        self.activate_window(app_id)
                    elif self.active_app_id() == app_id:
                        win.minimized = True
                    else:
                        self.activate_window(app_id)
                    return
            return

        for app_id in reversed(list(self.z_order)):
            win = self.windows.get(app_id)
            if not win or win.minimized:
                continue
            if win.rect.collidepoint(pos):
                self.activate_window(app_id)
                if win.handle_titlebar_mouse_down(pos):
                    return
                if app_id in self.app_views:
                    self.app_views[app_id].handle_mouse_down(pos, 1, win.content_rect())
                return

        if self.fullscreen_app is None:
            for i, (app_id, *_rest) in enumerate(USER_APP_SPECS):
                if self._desktop_icon_rect(i).collidepoint(pos):
                    self.open_app(app_id)
                    return

    def _handle_start_menu_click(self, pos: tuple[int, int], sm: pygame.Rect) -> None:
        left_x = sm.x + 16
        for i, (app_id, *_rest) in enumerate(USER_APP_SPECS):
            r = pygame.Rect(left_x, sm.y + 42 + i * 32, 180, 28)
            if r.collidepoint(pos):
                self.open_app(app_id)
                return
        util_y = sm.y + 42 + len(USER_APP_SPECS) * 32 + 4
        b_root = pygame.Rect(left_x, util_y, 180, 28)
        b_lock = pygame.Rect(left_x, util_y + 32, 180, 26)
        b_reb = pygame.Rect(left_x, util_y + 62, 180, 26)
        b_shut = pygame.Rect(left_x, util_y + 92, 180, 26)
        if b_root.collidepoint(pos):
            self.start_menu_open = False
            self.root_modal.visible = True
            return
        if b_lock.collidepoint(pos):
            self.lock()
            return
        if b_reb.collidepoint(pos):
            self.start_menu_open = False
            request_power_action("reboot")
            return
        if b_shut.collidepoint(pos):
            self.start_menu_open = False
            request_power_action("shutdown")
            return

        right_x = sm.x + 218
        right_y = sm.y + 18
        for i, (app_id, *_rest) in enumerate(USER_APP_SPECS):
            row, col = divmod(i, 2)
            tile = pygame.Rect(right_x + col * 108, right_y + row * 80, 100, 72)
            if tile.collidepoint(pos):
                self.open_app(app_id)
                return

    def _handle_cc_click(self, pos: tuple[int, int], cc: pygame.Rect) -> None:
        b_theme = pygame.Rect(cc.x + 12, cc.y + 40, 224, 34)
        b_sound = pygame.Rect(cc.x + 12, cc.y + 80, 224, 34)
        b_lock = pygame.Rect(cc.x + 12, cc.y + 180, 108, 34)
        b_reb = pygame.Rect(cc.x + 128, cc.y + 180, 108, 34)
        if b_theme.collidepoint(pos):
            self.select_theme((self.config.theme + 1) % len(THEME_NAMES))
            self.config.save()
            return
        if b_sound.collidepoint(pos):
            self.set_volume(0 if self.config.volume > 0 else 10)
            if self.config.volume > 0:
                self.sound.beep()
            self.config.save()
            return
        if self.cc_slider.handle_mouse_down(pos, cc.topleft):
            self.config.save()
            return
        if b_lock.collidepoint(pos):
            self.lock()
            return
        if b_reb.collidepoint(pos):
            self.cc_open = False
            request_power_action("reboot")

    # --- Update & 64-Bit GPU/SIMD Render ---

    def step(self) -> None:
        with self.lock_mutex:
            self._poll_system_status()
            if not self.locked:
                now_s = time.monotonic()
                for app_id, view in list(self.app_views.items()):
                    win = self.windows.get(app_id)
                    if win and not win.minimized:
                        view.tick(now_s)

    def record_scene(self, canvas: GpuCanvas64, draw_custom_cursor: bool = False) -> None:
        """Record the entire desktop frame into Key5GPU-64 64-bit command buffer."""
        pal = self.palette
        self.wallpaper.ensure_uploaded(canvas, pal.accent)
        canvas.begin_frame()

        # 1. Desktop icons (2x4)
        if self.fullscreen_app is None:
            f_glyph = get_font(15, bold=True)
            f_icon = get_font(12)
            for i, (_app_id, label, glyph, badge_hex) in enumerate(USER_APP_SPECS):
                ir = self._desktop_icon_rect(i)
                badge = pygame.Rect(ir.centerx - 18, ir.y + 4, 36, 36)
                draw_box(canvas, badge, badge_hex, badge_hex, radius=8)
                draw_label_centered(canvas, glyph, f_glyph, badge, 0xFFFFFF)

                lw, lh = f_icon.size(label)
                lx = ir.centerx - lw // 2
                ly = ir.bottom - lh - 6
                draw_label(canvas, label, f_icon, (lx + 1, ly + 1), 0x0A0A0E, alpha16=52000)
                draw_label(canvas, label, f_icon, (lx, ly), 0xFFFFFF)

        # 2. Application windows
        active_id = self.active_app_id()
        for app_id in self.z_order:
            win = self.windows.get(app_id)
            view = self.app_views.get(app_id)
            if not win or not view or win.minimized:
                continue
            dy, _ = win.draw_chrome(canvas, pal, is_active=(app_id == active_id))
            crect = win.content_rect().move(0, dy)
            prev_clip = canvas.get_clip()
            canvas.set_clip(crect)
            view.draw(canvas, pal, crect)
            canvas.set_clip(prev_clip)

        # 3. Fullscreen '+' restore button or Taskbar
        if self.fullscreen_app is not None:
            p_rect = self._fullscreen_restore_rect()
            draw_box(canvas, p_rect, pal.surface_3, pal.surface_3, radius=11, border_width=1, border_hex=pal.border)
            fp = get_font(14, bold=True)
            draw_label_centered(canvas, "+", fp, p_rect, pal.text)
        else:
            self._draw_taskbar(canvas, pal, active_id)

        # 4. Floating dialogs
        if self.net_modal.visible:
            self._draw_net_modal(canvas, pal)
        if self.root_modal.visible:
            self._draw_root_modal(canvas, pal)

        # 5. Start Menu & Control Center & Context Menu
        if self.start_menu_open:
            self._draw_start_menu(canvas, pal)
        if self.cc_open:
            self._draw_control_center(canvas, pal)
        if self.context_menu_open:
            self._draw_context_menu(canvas, pal)

        # 6. 64-bit smooth brightness dim overlay
        if self.config.brightness < 20:
            dim_alpha16 = max(0, min(52000, (20 - self.config.brightness) * 2827))
            draw_box(canvas, pygame.Rect(0, 0, self.width, self.height), 0x000000, 0x000000, alpha16=dim_alpha16)

        # 7. Lock Screen
        if self.locked:
            self._draw_lock_screen(canvas)

        # 8. Optional ObsinOS rounded blue cursor (#4F8CFF with white border)
        if draw_custom_cursor:
            cx, cy = self.pointer_pos
            draw_circle(canvas, (cx, cy), 6, 0xFFFFFF)
            draw_circle(canvas, (cx, cy), 4, 0x4F8CFF)

    def render_gpu(
        self,
        draw_custom_cursor: bool = False,
        need_scanout_rgba8: bool = True,
        need_hdr_rgba16: bool = False,
    ) -> Tuple[Optional[bytes], Optional[bytes]]:
        with self.lock_mutex:
            t0 = time.perf_counter()
            self.record_scene(self.gpu_canvas, draw_custom_cursor=draw_custom_cursor)
            out8, out16 = self.gpu_canvas.finish_frame(
                need_scanout_rgba8=need_scanout_rgba8,
                need_hdr_rgba16=need_hdr_rgba16,
            )
            self.last_render_ms = (time.perf_counter() - t0) * 1000.0
            self.gpu_backend_label = self.gpu_canvas.backend_name
            return out8, out16

    def render(self, surface: pygame.Surface, draw_custom_cursor: bool = False) -> None:
        """Render through Key5GPU-64 and copy dithered scanout into an SDL2 surface when needed."""
        out8, _ = self.render_gpu(
            draw_custom_cursor=draw_custom_cursor,
            need_scanout_rgba8=True,
            need_hdr_rgba16=False,
        )
        assert out8 is not None
        frame_surf = pygame.image.frombuffer(out8, (self.width, self.height), "RGBA")
        surface.blit(frame_surf, (0, 0))

    def save_screenshot64(self, path: str, draw_custom_cursor: bool = True) -> None:
        """Export a native 64-bit per pixel (16-bit/channel RGBA) PNG directly from Key5GPU-64."""
        _, out16 = self.render_gpu(
            draw_custom_cursor=draw_custom_cursor,
            need_scanout_rgba8=False,
            need_hdr_rgba16=True,
        )
        assert out16 is not None
        save_png64(path, out16, self.width, self.height)

    def _draw_taskbar(self, canvas: GpuCanvas64, pal: Palette, active_id: Optional[str]) -> None:
        tb = self._taskbar_rect()
        draw_box(canvas, tb, TASKBAR_GRAD_COLOR, TASKBAR_COLOR, radius=0, border_width=2, border_hex=TASKBAR_BORDER)

        now = datetime.now()
        f_clk = get_font(11)
        clk_r = self._clock_rect()
        d_txt = now.strftime("%Y-%m-%d")
        t_txt = now.strftime("%H:%M")
        dw, _ = f_clk.size(d_txt)
        tw, _ = f_clk.size(t_txt)
        draw_label(canvas, d_txt, f_clk, (clk_r.centerx - dw // 2, clk_r.y + 3), pal.text)
        draw_label(canvas, t_txt, f_clk, (clk_r.centerx - tw // 2, clk_r.y + 19), pal.text)

        start_r = self._start_btn_rect()
        f_pill = get_font(11)
        for idx, (app_id, win) in enumerate(self.windows.items()):
            pill = pygame.Rect(126 + idx * 82, tb.y + 7, 78, 30)
            if pill.right >= start_r.left - 8:
                break
            is_act = (app_id == active_id) and not win.minimized
            draw_box(
                canvas,
                pill,
                0x3A3A42 if is_act else 0x26262B,
                0x242429 if is_act else 0x1C1C20,
                radius=6,
                border_width=1,
                border_hex=pal.accent if is_act else TASKBAR_BORDER,
            )
            short_lbl = next((lbl for aid, lbl, *_ in USER_APP_SPECS if aid == app_id), app_id)
            draw_label_centered(canvas, ellipsize_text(short_lbl, f_pill, 66), f_pill, pill, pal.text)

        draw_box(canvas, start_r, 0x383838, TASKBAR_COLOR, radius=6, border_width=1, border_hex=TASKBAR_BORDER)
        f_start = get_font(13, bold=True)
        draw_label_centered(canvas, "Start", f_start, start_r, pal.text)

        f_tray = get_font(10, bold=True)
        bat_r = pygame.Rect(self.width - 256, tb.y + 1, 58, 42)
        draw_label_centered(canvas, self.battery_text, f_tray, bat_r, pal.text_dim)

        snd_r = self._tray_sound_rect()
        snd_txt = "SND ON" if self.config.volume > 0 else "SND OFF"
        draw_label_centered(canvas, snd_txt, f_tray, snd_r, pal.text_dim)

        net_r = self._tray_net_rect()
        draw_box(
            canvas,
            net_r,
            0x303030,
            TASKBAR_COLOR,
            radius=6,
            border_width=1,
            border_hex=pal.good if self.net_has_ip else TASKBAR_BORDER,
        )
        dot_col = pal.good if self.net_has_ip else pal.warn
        draw_circle(canvas, (net_r.x + 8, net_r.y + 8), 3, dot_col)
        nlines = self.net_short_text.split("\n")
        for idx, nl in enumerate(nlines[:2]):
            clipped = ellipsize_text(nl, f_tray, 66)
            nw, _ = f_tray.size(clipped)
            draw_label(
                canvas,
                clipped,
                f_tray,
                (net_r.centerx - nw // 2 + 2, net_r.y + 7 + idx * 14),
                pal.text if self.net_has_ip else pal.text_dim,
            )

        cc_btn = self._tray_cc_btn_rect()
        draw_box(canvas, cc_btn, 0x303030, TASKBAR_COLOR, radius=6, border_width=1, border_hex=TASKBAR_BORDER)
        draw_label_centered(canvas, "CC", f_tray, cc_btn, pal.accent)

    def _draw_start_menu(self, canvas: GpuCanvas64, pal: Palette) -> None:
        base_sm = self._start_menu_rect()
        elapsed = time.monotonic() - self.start_menu_opened_at
        dy = int(round((1.0 - min(1.0, elapsed / 0.12)) * 8)) if elapsed < 0.12 else 0
        sm = base_sm.move(0, dy)
        draw_box(canvas, sm, TASKBAR_GRAD_COLOR, TASKBAR_COLOR, radius=8, border_width=1, border_hex=TASKBAR_BORDER)

        left_box = pygame.Rect(sm.x + 10, sm.y + 10, 192, sm.height - 20)
        draw_box(canvas, left_box, 0x292929, 0x202020, radius=8)

        f_hdr = get_font(15, bold=True)
        draw_label(canvas, OS_NAME, f_hdr, (left_box.x + 10, left_box.y + 7), 0xFFFFFF)

        f_btn = get_font(12)
        for i, (_app_id, label, *_rest) in enumerate(USER_APP_SPECS):
            r = pygame.Rect(left_box.x + 6, sm.y + 42 + i * 32, 180, 28)
            draw_box(canvas, r, 0x333333, 0x242424, radius=6, border_width=1, border_hex=TASKBAR_BORDER)
            draw_label_centered(canvas, label, f_btn, r, pal.text)

        util_y = sm.y + 42 + len(USER_APP_SPECS) * 32 + 4
        b_root = pygame.Rect(left_box.x + 6, util_y, 180, 28)
        draw_box(canvas, b_root, 0x4B3B20, 0x332A1A, radius=6, border_width=1, border_hex=TASKBAR_BORDER)
        draw_label_centered(canvas, "Application root access...", get_font(11), b_root, pal.warn)

        for offset_y, txt, top_c, bot_c in (
            (32, "Lock", 0x333333, 0x242424),
            (62, "Reboot", 0x333333, 0x242424),
            (92, "Shutdown", pal.danger, 0x4A1D26),
        ):
            r = pygame.Rect(left_box.x + 6, util_y + offset_y, 180, 26)
            draw_box(canvas, r, top_c, bot_c, radius=6, border_width=1, border_hex=TASKBAR_BORDER)
            draw_label_centered(canvas, txt, f_btn, r, pal.text)

        right_box = pygame.Rect(sm.x + 212, sm.y + 10, 234, sm.height - 20)
        draw_box(canvas, right_box, 0x292929, 0x202020, radius=8)
        f_tile = get_font(12, bold=True)
        f_glyph = get_font(12, bold=True)
        for i, (_app_id, label, glyph, badge_hex) in enumerate(USER_APP_SPECS):
            row, col = divmod(i, 2)
            tile = pygame.Rect(right_box.x + 6 + col * 108, right_box.y + 8 + row * 80, 100, 72)
            draw_box(canvas, tile, 0x343434, 0x222222, radius=8, border_width=1, border_hex=TASKBAR_BORDER)
            mini = pygame.Rect(tile.centerx - 12, tile.y + 9, 24, 24)
            draw_box(canvas, mini, badge_hex, badge_hex, radius=6)
            draw_label_centered(canvas, glyph, f_glyph, mini, 0xFFFFFF)
            tw, th = f_tile.size(label)
            draw_label(canvas, label, f_tile, (tile.centerx - tw // 2, tile.bottom - th - 9), 0xFFFFFF)

    def _draw_control_center(self, canvas: GpuCanvas64, pal: Palette) -> None:
        cc = self._cc_rect()
        draw_box(canvas, cc, pal.surface, pal.surface, radius=10, border_width=1, border_hex=pal.border)
        f_hdr = get_font(14, bold=True)
        draw_label(canvas, "Control Center", f_hdr, (cc.x + 12, cc.y + 12), pal.text)

        f_btn = get_font(12, bold=True)
        b_theme = pygame.Rect(cc.x + 12, cc.y + 40, 224, 34)
        draw_box(canvas, b_theme, pal.surface_3, pal.surface_3, radius=8, border_width=1, border_hex=TASKBAR_BORDER)
        draw_label_centered(canvas, f"Theme: {THEME_NAMES[self.config.theme]}", f_btn, b_theme, pal.text)

        b_sound = pygame.Rect(cc.x + 12, cc.y + 80, 224, 34)
        draw_box(canvas, b_sound, pal.surface_3, pal.surface_3, radius=8, border_width=1, border_hex=TASKBAR_BORDER)
        draw_label_centered(canvas, f"Sound: {'ON' if self.config.volume > 0 else 'MUTE'}", f_btn, b_sound, pal.text)

        f_dim = get_font(12)
        draw_label(canvas, "Brightness", f_dim, (cc.x + 12, cc.y + 122), pal.text_dim)
        self.cc_slider.value = self.config.brightness
        self.cc_slider.draw(canvas, pal, cc.topleft)

        b_lock = pygame.Rect(cc.x + 12, cc.y + 180, 108, 34)
        draw_box(canvas, b_lock, pal.accent, pal.accent, radius=8)
        draw_label_centered(canvas, "Lock", f_btn, b_lock, 0x111114)

        b_reb = pygame.Rect(cc.x + 128, cc.y + 180, 108, 34)
        draw_box(canvas, b_reb, pal.danger, pal.danger, radius=8)
        draw_label_centered(canvas, "Reboot", f_btn, b_reb, pal.text)

    def _draw_context_menu(self, canvas: GpuCanvas64, pal: Palette) -> None:
        cm = pygame.Rect(self.context_menu_pos[0], self.context_menu_pos[1], 244, 106)
        draw_box(canvas, cm, pal.surface_2, pal.surface_2, radius=12, border_width=1, border_hex=pal.border)
        f_hdr = get_font(13, bold=True)
        draw_label(canvas, "Desktop shortcuts", f_hdr, (cm.x + 14, cm.y + 10), pal.text)
        f_btn = get_font(12)
        for rect, txt in (
            (pygame.Rect(cm.x + 12, cm.y + 38, 106, 28), "Open Files"),
            (pygame.Rect(cm.x + 126, cm.y + 38, 106, 28), "Control Center"),
            (pygame.Rect(cm.x + 12, cm.y + 72, 220, 26), "Close"),
        ):
            draw_box(canvas, rect, pal.surface_3, pal.surface_3, radius=10, border_width=1, border_hex=pal.border)
            draw_label_centered(canvas, txt, f_btn, rect, pal.text)

    def _draw_net_modal(self, canvas: GpuCanvas64, pal: Palette) -> None:
        r = self.net_modal.rect
        draw_box(canvas, r, TASKBAR_GRAD_COLOR, TASKBAR_COLOR, radius=8, border_width=1, border_hex=TASKBAR_BORDER)
        f_hdr = get_font(13, bold=True)
        draw_label(canvas, self.net_modal.title, f_hdr, (r.x + 14, r.y + 9), 0xFFFFFF)

        status_box = pygame.Rect(r.x + 14, r.y + 34, r.width - 28, 54)
        draw_box(canvas, status_box, pal.surface_2, pal.surface_2, radius=6, border_width=1, border_hex=pal.border)
        msg = self.internet_test_override or self.net_detail_text
        f_body = get_font(11)
        y = status_box.y + 6
        for ln in wrap_text(msg, f_body, status_box.width - 16)[:3]:
            draw_label(canvas, ln, f_body, (status_box.x + 8, y), pal.text)
            y += 15

        off = r.topleft
        self.net_btn_dhcp.draw(canvas, pal, off)
        self.net_btn_scan.draw(canvas, pal, off)
        self.net_btn_test.draw(canvas, pal, off)
        self.net_btn_close.draw(canvas, pal, off)

        wifi_box = pygame.Rect(r.x + 14, r.y + 132, 420, 110)
        draw_box(canvas, wifi_box, pal.surface_2, pal.surface_2, radius=6, border_width=1, border_hex=pal.border)
        if not self.wifi_networks:
            zy = wifi_box.y + 12
            for ln in wrap_text(self.wifi_list_hint, f_body, wifi_box.width - 20)[:4]:
                draw_label(canvas, ln, f_body, (wifi_box.x + 10, zy), pal.text_dim)
                zy += 17
        else:
            f_row = get_font(11, mono=True)
            for idx, net in enumerate(self.wifi_networks[:4]):
                row_r = pygame.Rect(wifi_box.x + 6, wifi_box.y + 6 + idx * 24, wifi_box.width - 12, 22)
                selected = self.net_ssid_input.text.strip() == net.ssid
                bg = pal.accent if selected else pal.surface_3
                fg = 0x111114 if selected else (pal.good if net.in_use else pal.text)
                draw_box(canvas, row_r, bg, bg, radius=4)
                prefix = "*" if net.in_use else " "
                line = f"{prefix} {net.ssid[:24]:<24} {net.signal:>3}%  {net.security[:10]}"
                draw_label(canvas, ellipsize_text(line, f_row, row_r.width - 10), f_row, (row_r.x + 6, row_r.y + 3), fg)

        self.net_ssid_input.draw(canvas, pal, off)
        self.net_pass_input.draw(canvas, pal, off)
        self.net_btn_connect_wifi.top_hex = self.net_btn_connect_wifi.bottom_hex = pal.accent
        self.net_btn_connect_wifi.text_hex = 0x111114
        self.net_btn_connect_wifi.draw(canvas, pal, off)

    def _draw_root_modal(self, canvas: GpuCanvas64, pal: Palette) -> None:
        r = self.root_modal.rect
        draw_box(canvas, r, pal.surface, pal.surface, radius=8, border_width=1, border_hex=pal.border)
        f_hdr = get_font(13, bold=True)
        draw_label(canvas, self.root_modal.title, f_hdr, (r.x + 16, r.y + 14), pal.text)

        f_warn = get_font(12)
        warn_lines = wrap_text(
            "Session-only application policy for the Files app on Key5Linux. "
            "When disabled, ~/Key5Files is opened read-only to prevent accidental edits or deletion.",
            f_warn,
            r.width - 32,
        )
        y = r.y + 44
        for ln in warn_lines[:3]:
            draw_label(canvas, ln, f_warn, (r.x + 16, y), pal.warn)
            y += 18

        self.root_checkbox.checked = self.files_root_granted
        self.root_checkbox.draw(canvas, pal, r.topleft)

        status = (
            "Files create, edit, and delete enabled this session."
            if self.files_root_granted
            else "Files create, edit, and delete are disabled."
        )
        draw_label(canvas, status, f_warn, (r.x + 20, r.y + 156), pal.text_dim)
        self.root_btn_done.draw(canvas, pal, r.topleft)

    def _draw_lock_screen(self, canvas: GpuCanvas64) -> None:
        draw_box(canvas, pygame.Rect(0, 0, self.width, self.height), 0x090D16, 0x05070D, alpha16=59600)

        now = datetime.now()
        f_clk = get_font(36, bold=True)
        t_str = now.strftime("%H:%M")
        tw, _ = f_clk.size(t_str)
        draw_label(canvas, t_str, f_clk, (self.width // 2 - tw // 2, self.height // 2 - 58), 0xFFFFFF)

        f_sub = get_font(16)
        sub_str = f"{now.strftime('%Y-%m-%d')}  |  {OS_NAME} Locked"
        sw, _ = f_sub.size(sub_str)
        draw_label(canvas, sub_str, f_sub, (self.width // 2 - sw // 2, self.height // 2 - 2), 0x94A3B8)

        f_hint = get_font(13)
        hint_str = "Click anywhere or press Enter to unlock"
        hw, _ = f_hint.size(hint_str)
        draw_label(canvas, hint_str, f_hint, (self.width // 2 - hw // 2, self.height - 54), 0x4F8CFF)


_PREVIEW_HTML = """<!doctype html>
<html lang="en">
<head>
  <meta charset="utf-8" />
  <meta name="viewport" content="width=device-width,initial-scale=1" />
  <title>Key5Linux Desktop Preview (Arch Linux · Key5GPU-64)</title>
  <style>
    html, body {
      margin: 0; padding: 0; width: 100%; height: 100%;
      background: #0b0c10; color: #f3f0f7;
      font-family: system-ui, -apple-system, sans-serif;
      display: flex; flex-direction: column; align-items: center; justify-content: center;
      overflow: hidden; user-select: none;
    }
    #stage {
      max-width: 100vw; max-height: 100vh;
      aspect-ratio: 16 / 9;
      box-shadow: 0 20px 60px rgba(0,0,0,0.65);
      border: 1px solid #2e2e36;
      cursor: none;
      background: #111114;
    }
  </style>
</head>
<body>
  <canvas id="stage" width="1280" height="720" tabindex="0"></canvas>
  <script>
    const canvas = document.getElementById('stage');
    const ctx = canvas.getContext('2d');
    canvas.focus();

    function toDesktopCoords(e) {
      const r = canvas.getBoundingClientRect();
      return {
        x: Math.max(0, Math.min(1279, Math.round((e.clientX - r.left) * 1280 / r.width))),
        y: Math.max(0, Math.min(719, Math.round((e.clientY - r.top) * 720 / r.height)))
      };
    }

    async function sendEvent(payload) {
      try {
        await fetch('api/event', {
          method: 'POST',
          headers: { 'Content-Type': 'application/json' },
          body: JSON.stringify(payload)
        });
      } catch (_) {}
    }

    let lastMove = 0;
    canvas.addEventListener('mousemove', (e) => {
      const now = performance.now();
      if (now - lastMove < 22 && e.buttons === 0) return;
      lastMove = now;
      const p = toDesktopCoords(e);
      sendEvent({ type: 'mousemove', x: p.x, y: p.y, buttons: e.buttons });
    });
    canvas.addEventListener('mousedown', (e) => {
      canvas.focus();
      const p = toDesktopCoords(e);
      const btn = e.button === 2 ? 3 : 1;
      sendEvent({ type: 'mousedown', x: p.x, y: p.y, button: btn });
    });
    canvas.addEventListener('mouseup', (e) => {
      const p = toDesktopCoords(e);
      const btn = e.button === 2 ? 3 : 1;
      sendEvent({ type: 'mouseup', x: p.x, y: p.y, button: btn });
    });
    canvas.addEventListener('contextmenu', (e) => e.preventDefault());
    canvas.addEventListener('wheel', (e) => {
      e.preventDefault();
      const p = toDesktopCoords(e);
      sendEvent({ type: 'wheel', x: p.x, y: p.y, dy: e.deltaY < 0 ? 1 : -1 });
    }, { passive: false });
    window.addEventListener('keydown', (e) => {
      if (['ArrowUp','ArrowDown','ArrowLeft','ArrowRight','Tab','Backspace',' '].includes(e.key)) {
        e.preventDefault();
      }
      sendEvent({ type: 'keydown', key: e.key });
    });

    let busy = false;
    async function refreshFrame() {
      if (busy) return;
      busy = true;
      try {
        const res = await fetch('api/frame?t=' + Date.now(), { cache: 'no-store' });
        if (res.ok) {
          const blob = await res.blob();
          const bmp = await createImageBitmap(blob);
          ctx.drawImage(bmp, 0, 0, 1280, 720);
          bmp.close();
        }
      } catch (_) {}
      busy = false;
    }
    setInterval(refreshFrame, 55);
    refreshFrame();
  </script>
</body>
</html>
"""

_WEB_KEY_MAP = {
    "Enter": pygame.K_RETURN,
    "Backspace": pygame.K_BACKSPACE,
    "Delete": pygame.K_DELETE,
    "Escape": pygame.K_ESCAPE,
    "Tab": pygame.K_TAB,
    "ArrowUp": pygame.K_UP,
    "ArrowDown": pygame.K_DOWN,
    "ArrowLeft": pygame.K_LEFT,
    "ArrowRight": pygame.K_RIGHT,
    "Home": pygame.K_HOME,
    "End": pygame.K_END,
}


def run_web_preview(port: int, width: int = 1280, height: int = 720) -> None:
    os.environ.setdefault("SDL_VIDEODRIVER", "dummy")
    os.environ.setdefault("SDL_AUDIODRIVER", "dummy")
    os.environ.setdefault("KEY5_HEADLESS_TEST", "1")
    pygame.init()
    shell = Key5DesktopShell(width=width, height=height, offscreen=True)
    frame_lock = threading.Lock()
    latest_jpeg = b""

    def _render_loop() -> None:
        nonlocal latest_jpeg
        while True:
            shell.step()
            with shell.lock_mutex:
                t0 = time.perf_counter()
                shell.record_scene(shell.gpu_canvas, draw_custom_cursor=True)
                img = shell.gpu_canvas.to_pil_rgb()
                shell.last_render_ms = (time.perf_counter() - t0) * 1000.0
                shell.gpu_backend_label = shell.gpu_canvas.backend_name
            buf = io.BytesIO()
            img.save(buf, format="JPEG", quality=90)
            with frame_lock:
                latest_jpeg = buf.getvalue()
            time.sleep(0.033)

    threading.Thread(target=_render_loop, daemon=True).start()

    class _Handler(BaseHTTPRequestHandler):
        def log_message(self, fmt: str, *args: object) -> None:
            return

        def _send_cors(self) -> None:
            self.send_header("Access-Control-Allow-Origin", "*")
            self.send_header("Access-Control-Allow-Methods", "GET, POST, OPTIONS")
            self.send_header("Access-Control-Allow-Headers", "Content-Type")

        def do_OPTIONS(self) -> None:
            self.send_response(HTTPStatus.NO_CONTENT)
            self._send_cors()
            self.end_headers()

        def do_GET(self) -> None:
            path = self.path.split("?", 1)[0]
            if path in ("/", "/index.html"):
                body = _PREVIEW_HTML.encode("utf-8")
                self.send_response(HTTPStatus.OK)
                self._send_cors()
                self.send_header("Content-Type", "text/html; charset=utf-8")
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)
                return
            if path.endswith("/api/frame") or path == "/api/frame":
                with frame_lock:
                    data = latest_jpeg
                self.send_response(HTTPStatus.OK)
                self._send_cors()
                self.send_header("Content-Type", "image/jpeg")
                self.send_header("Cache-Control", "no-store")
                self.send_header("Content-Length", str(len(data)))
                self.end_headers()
                self.wfile.write(data)
                return
            self.send_response(HTTPStatus.NOT_FOUND)
            self.end_headers()

        def do_POST(self) -> None:
            path = self.path.split("?", 1)[0]
            if not (path.endswith("/api/event") or path == "/api/event"):
                self.send_response(HTTPStatus.NOT_FOUND)
                self.end_headers()
                return
            length = int(self.headers.get("Content-Length", "0"))
            payload = json.loads(self.rfile.read(length).decode("utf-8"))
            etype = payload.get("type")
            if etype == "mousemove":
                pos = (int(payload.get("x", 0)), int(payload.get("y", 0)))
                bmask = int(payload.get("buttons", 0))
                ev = pygame.event.Event(pygame.MOUSEMOTION, pos=pos, buttons=(bmask & 1, 0, 1 if bmask & 2 else 0))
                shell.handle_event(ev)
            elif etype == "mousedown":
                pos = (int(payload.get("x", 0)), int(payload.get("y", 0)))
                ev = pygame.event.Event(pygame.MOUSEBUTTONDOWN, pos=pos, button=int(payload.get("button", 1)))
                shell.handle_event(ev)
            elif etype == "mouseup":
                pos = (int(payload.get("x", 0)), int(payload.get("y", 0)))
                ev = pygame.event.Event(pygame.MOUSEBUTTONUP, pos=pos, button=int(payload.get("button", 1)))
                shell.handle_event(ev)
            elif etype == "wheel":
                pos = (int(payload.get("x", 0)), int(payload.get("y", 0)))
                shell.pointer_pos = pos
                ev = pygame.event.Event(pygame.MOUSEWHEEL, y=int(payload.get("dy", 0)))
                shell.handle_event(ev)
            elif etype == "keydown":
                kstr = str(payload.get("key", ""))
                if kstr in _WEB_KEY_MAP:
                    ev = pygame.event.Event(pygame.KEYDOWN, key=_WEB_KEY_MAP[kstr], unicode="")
                    shell.handle_event(ev)
                elif len(kstr) == 1:
                    ev = pygame.event.Event(pygame.KEYDOWN, key=ord(kstr.lower()), unicode=kstr)
                    shell.handle_event(ev)

            out = b'{"ok":true}'
            self.send_response(HTTPStatus.OK)
            self._send_cors()
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(out)))
            self.end_headers()
            self.wfile.write(out)

    class _ReuseServer(ThreadingHTTPServer):
        allow_reuse_address = True

    server = _ReuseServer(("0.0.0.0", port), _Handler)
    print(
        f"[Key5Linux] Live desktop preview listening on http://0.0.0.0:{port} ({shell.gpu_canvas.backend_name})",
        flush=True,
    )
    server.serve_forever()


def _create_display_window(width: int, height: int, fullscreen: bool, want_gl: bool) -> Tuple[pygame.Surface, bool]:
    base_flags = pygame.FULLSCREEN if fullscreen else 0
    if want_gl:
        try:
            pygame.display.gl_set_attribute(pygame.GL_CONTEXT_MAJOR_VERSION, 3)
            pygame.display.gl_set_attribute(pygame.GL_CONTEXT_MINOR_VERSION, 3)
            pygame.display.gl_set_attribute(pygame.GL_CONTEXT_PROFILE_MASK, pygame.GL_CONTEXT_PROFILE_CORE)
            pygame.display.gl_set_attribute(pygame.GL_DOUBLEBUFFER, 1)
            screen = pygame.display.set_mode((width, height), base_flags | pygame.OPENGL | pygame.DOUBLEBUF)
            return screen, True
        except Exception:
            pass
    screen = pygame.display.set_mode((width, height), base_flags)
    return screen, False


def main() -> int:
    parser = argparse.ArgumentParser(description="Key5Linux Desktop Environment (Arch Linux · Key5GPU-64)")
    parser.add_argument("--width", type=int, default=1280)
    parser.add_argument("--height", type=int, default=720)
    parser.add_argument("--windowed", action="store_true", help="Run windowed instead of fullscreen")
    parser.add_argument("--screenshot", type=str, default="", help="Render 8-bit dithered PNG screenshot and exit")
    parser.add_argument("--screenshot64", type=str, default="", help="Render 64-bit (16-bit/channel RGBA) PNG and exit")
    parser.add_argument("--open-apps", type=str, default="", help="Comma-separated apps to open initially")
    parser.add_argument("--web-preview", type=int, default=0, help="Serve interactive browser preview on port")
    args = parser.parse_args()

    if args.web_preview > 0:
        run_web_preview(args.web_preview, args.width, args.height)
        return 0

    offscreen = bool(args.screenshot or args.screenshot64)
    if offscreen:
        os.environ.setdefault("SDL_VIDEODRIVER", "dummy")
        os.environ.setdefault("SDL_AUDIODRIVER", "dummy")
        os.environ.setdefault("KEY5_HEADLESS_TEST", "1")

    pygame.init()
    screen: Optional[pygame.Surface] = None
    gl_window = False
    actual_w, actual_h = args.width, args.height

    if not offscreen:
        screen, gl_window = _create_display_window(
            args.width,
            args.height,
            fullscreen=not args.windowed,
            want_gl=(os.environ.get("SDL_VIDEODRIVER") != "dummy"),
        )
        pygame.display.set_caption(f"{OS_NAME} Desktop (Key5GPU-64)")
        if not args.windowed:
            pygame.mouse.set_visible(False)
        actual_w, actual_h = screen.get_size()

    gpu_canvas = GpuCanvas64(width=actual_w, height=actual_h, try_hw_gl=gl_window)
    # If SDL opened an OpenGL window but the driver lacked GL 3.3 FBO/shader support, reopen standard surface cleanly
    if gl_window and not gpu_canvas.is_hw_gpu and not offscreen:
        screen, gl_window = _create_display_window(actual_w, actual_h, fullscreen=not args.windowed, want_gl=False)

    shell = Key5DesktopShell(width=actual_w, height=actual_h, offscreen=offscreen, gpu_canvas=gpu_canvas)
    if args.open_apps:
        for aid in args.open_apps.split(","):
            aid = aid.strip()
            if aid:
                shell.open_app(aid)

    if offscreen:
        for win in shell.windows.values():
            win.opened_at -= 1.0
        shell.step()
        if args.screenshot64:
            shell.save_screenshot64(args.screenshot64, draw_custom_cursor=True)
        if args.screenshot:
            shell.record_scene(shell.gpu_canvas, draw_custom_cursor=True)
            shell.gpu_canvas.to_pil_rgb().save(args.screenshot, format="PNG")
        pygame.quit()
        return 0

    assert screen is not None
    clock = pygame.time.Clock()
    running = True
    while running:
        for event in pygame.event.get():
            if event.type == pygame.QUIT:
                running = False
                break
            shell.handle_event(event)
        shell.step()
        if shell.gpu_canvas.is_hw_gpu:
            # Direct zero-copy GPU OpenGL 3.3 GL_RGBA16F (64-bit) render -> SwapBuffers
            shell.render_gpu(
                draw_custom_cursor=not args.windowed,
                need_scanout_rgba8=False,
                need_hdr_rgba16=False,
            )
        else:
            shell.render(screen, draw_custom_cursor=not args.windowed)
        pygame.display.flip()
        clock.tick(60)

    pygame.quit()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
