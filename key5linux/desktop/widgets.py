"""Non-LVGL GPU-accelerated 64-bit color widgets and window frame matching ObsinOS."""

from __future__ import annotations

import time
from typing import Callable, Optional

import pygame

from .gpu64 import GpuCanvas64
from .theme import (
    TASKBAR_BORDER,
    TASKBAR_COLOR,
    TASKBAR_GRAD_COLOR,
    TASKBAR_HEIGHT,
    Palette,
    draw_box,
    draw_circle,
    draw_label,
    draw_label_centered,
    ellipsize_text,
    get_font,
    wrap_text,
)


class UIButton:
    def __init__(
        self,
        rect: pygame.Rect,
        label: str = "",
        on_click: Optional[Callable[[], None]] = None,
        top_hex: int = TASKBAR_GRAD_COLOR,
        bottom_hex: int = TASKBAR_COLOR,
        border_hex: int = TASKBAR_BORDER,
        border_width: int = 1,
        radius: int = 8,
        text_hex: Optional[int] = None,
        font_size: int = 13,
        bold: bool = False,
        icon: Optional[pygame.Surface] = None,
    ) -> None:
        self.rect = pygame.Rect(rect)
        self.label = label
        self.on_click = on_click
        self.top_hex = top_hex
        self.bottom_hex = bottom_hex
        self.border_hex = border_hex
        self.border_width = border_width
        self.radius = radius
        self.text_hex = text_hex
        self.font_size = font_size
        self.bold = bold
        self.icon = icon
        self.visible = True

    def draw(self, canvas: GpuCanvas64, pal: Palette, offset: tuple[int, int] = (0, 0)) -> None:
        if not self.visible:
            return
        r = self.rect.move(offset)
        draw_box(
            canvas,
            r,
            self.top_hex,
            self.bottom_hex,
            radius=self.radius,
            border_width=self.border_width,
            border_hex=self.border_hex,
        )
        if self.icon is not None:
            ir = self.icon.get_rect(center=r.center)
            canvas.blit_rgba_surface(self.icon, ir.topleft)
        if self.label:
            font = get_font(self.font_size, bold=self.bold)
            col = pal.text if self.text_hex is None else self.text_hex
            lines = self.label.split("\n")
            line_h = font.get_linesize()
            total_h = line_h * len(lines)
            start_y = r.centery - total_h // 2
            for idx, ln in enumerate(lines):
                clipped = ellipsize_text(ln, font, max(8, r.width - 8))
                tw, _ = font.size(clipped)
                draw_label(canvas, clipped, font, (r.centerx - tw // 2, start_y + idx * line_h), col)

    def handle_click(self, pos: tuple[int, int], offset: tuple[int, int] = (0, 0)) -> bool:
        if not self.visible:
            return False
        if self.rect.move(offset).collidepoint(pos):
            if self.on_click:
                self.on_click()
            return True
        return False


class UISlider:
    def __init__(
        self,
        rect: pygame.Rect,
        min_val: int,
        max_val: int,
        value: int,
        on_change: Optional[Callable[[int], None]] = None,
    ) -> None:
        self.rect = pygame.Rect(rect)
        self.min_val = min_val
        self.max_val = max_val
        self.value = max(min_val, min(max_val, value))
        self.on_change = on_change
        self.dragging = False

    def _set_from_x(self, x: int, left: int) -> None:
        rel = max(0.0, min(1.0, (x - left) / max(1, self.rect.width)))
        new_val = int(round(self.min_val + rel * (self.max_val - self.min_val)))
        if new_val != self.value:
            self.value = new_val
            if self.on_change:
                self.on_change(self.value)

    def handle_mouse_down(self, pos: tuple[int, int], offset: tuple[int, int] = (0, 0)) -> bool:
        r = self.rect.move(offset).inflate(8, 10)
        if r.collidepoint(pos):
            self.dragging = True
            self._set_from_x(pos[0], self.rect.x + offset[0])
            return True
        return False

    def handle_mouse_motion(self, pos: tuple[int, int], buttons: tuple[int, int, int], offset: tuple[int, int] = (0, 0)) -> None:
        if self.dragging:
            if not buttons[0]:
                self.dragging = False
            else:
                self._set_from_x(pos[0], self.rect.x + offset[0])

    def handle_mouse_up(self) -> None:
        self.dragging = False

    def draw(self, canvas: GpuCanvas64, pal: Palette, offset: tuple[int, int] = (0, 0)) -> None:
        r = self.rect.move(offset)
        draw_box(canvas, r, pal.surface_3, pal.surface_3, radius=r.height // 2, border_width=1, border_hex=pal.border)
        frac = (self.value - self.min_val) / max(1, self.max_val - self.min_val)
        fill_w = max(r.height, int(round(r.width * frac)))
        fill_rect = pygame.Rect(r.x, r.y, min(r.width, fill_w), r.height)
        draw_box(canvas, fill_rect, pal.accent, pal.accent, radius=r.height // 2)
        knob_x = r.x + int(round((r.width - r.height) * frac)) + r.height // 2
        draw_circle(canvas, (knob_x, r.centery), max(6, r.height // 2 + 1), pal.text)


class UICheckbox:
    def __init__(
        self,
        pos: tuple[int, int],
        text: str,
        checked: bool = False,
        on_toggle: Optional[Callable[[bool], None]] = None,
    ) -> None:
        self.x, self.y = pos
        self.text = text
        self.checked = checked
        self.on_toggle = on_toggle

    def hit_rect(self, offset: tuple[int, int] = (0, 0)) -> pygame.Rect:
        font = get_font(13)
        tw, _ = font.size(self.text)
        return pygame.Rect(self.x + offset[0], self.y + offset[1], 24 + tw + 8, 22)

    def handle_click(self, pos: tuple[int, int], offset: tuple[int, int] = (0, 0)) -> bool:
        if self.hit_rect(offset).collidepoint(pos):
            self.checked = not self.checked
            if self.on_toggle:
                self.on_toggle(self.checked)
            return True
        return False

    def draw(self, canvas: GpuCanvas64, pal: Palette, offset: tuple[int, int] = (0, 0)) -> None:
        bx = self.x + offset[0]
        by = self.y + offset[1]
        box = pygame.Rect(bx, by, 18, 18)
        bg = pal.accent if self.checked else pal.surface_3
        draw_box(canvas, box, bg, bg, radius=4, border_width=1, border_hex=pal.border)
        if self.checked:
            f_chk = get_font(12, bold=True)
            draw_label_centered(canvas, "✓", f_chk, box, 0x111114)
        font = get_font(13)
        draw_label(canvas, self.text, font, (bx + 26, by + 1), pal.text)


class UITextInput:
    """Single-line or multi-line text input / code editor rendered via GPU glyph atlas."""

    def __init__(
        self,
        rect: pygame.Rect,
        text: str = "",
        placeholder: str = "",
        multiline: bool = False,
        mono: bool = False,
        font_size: int = 13,
        max_length: int = 4096,
        disabled: bool = False,
        password: bool = False,
        bg_role: str = "surface_2",
        on_submit: Optional[Callable[[str], None]] = None,
    ) -> None:
        self.rect = pygame.Rect(rect)
        self.text = text
        self.placeholder = placeholder
        self.multiline = multiline
        self.mono = mono
        self.font_size = font_size
        self.max_length = max_length
        self.disabled = disabled
        self.password = password
        self.bg_role = bg_role
        self.on_submit = on_submit
        self.focused = False
        self.cursor = len(text)
        self.scroll_y = 0

    def set_text(self, value: str) -> None:
        self.text = value[: self.max_length]
        self.cursor = len(self.text)
        self.scroll_y = 0

    def handle_click(self, pos: tuple[int, int], offset: tuple[int, int] = (0, 0)) -> bool:
        r = self.rect.move(offset)
        if r.collidepoint(pos):
            if not self.disabled:
                self.focused = True
                self.cursor = len(self.text)
            return True
        self.focused = False
        return False

    def handle_wheel(self, dy: int, pos: tuple[int, int], offset: tuple[int, int] = (0, 0)) -> bool:
        if self.multiline and self.rect.move(offset).collidepoint(pos):
            self.scroll_y = max(0, self.scroll_y - dy * 24)
            return True
        return False

    def handle_key(self, event: pygame.event.Event) -> bool:
        if not self.focused or self.disabled:
            return False
        if event.key == pygame.K_BACKSPACE:
            if self.cursor > 0:
                self.text = self.text[: self.cursor - 1] + self.text[self.cursor :]
                self.cursor -= 1
            return True
        if event.key == pygame.K_DELETE:
            if self.cursor < len(self.text):
                self.text = self.text[: self.cursor] + self.text[self.cursor + 1 :]
            return True
        if event.key == pygame.K_LEFT:
            self.cursor = max(0, self.cursor - 1)
            return True
        if event.key == pygame.K_RIGHT:
            self.cursor = min(len(self.text), self.cursor + 1)
            return True
        if event.key == pygame.K_HOME:
            self.cursor = 0
            return True
        if event.key == pygame.K_END:
            self.cursor = len(self.text)
            return True
        if event.key in (pygame.K_RETURN, pygame.K_KP_ENTER):
            if self.multiline:
                if len(self.text) < self.max_length:
                    self.text = self.text[: self.cursor] + "\n" + self.text[self.cursor :]
                    self.cursor += 1
            elif self.on_submit:
                self.on_submit(self.text)
            return True
        if event.key == pygame.K_TAB and self.multiline:
            if len(self.text) + 4 <= self.max_length:
                self.text = self.text[: self.cursor] + "    " + self.text[self.cursor :]
                self.cursor += 4
            return True
        ch = event.unicode
        if ch and ch.isprintable() and len(self.text) < self.max_length:
            self.text = self.text[: self.cursor] + ch + self.text[self.cursor :]
            self.cursor += len(ch)
            return True
        return False

    def draw(self, canvas: GpuCanvas64, pal: Palette, offset: tuple[int, int] = (0, 0)) -> None:
        r = self.rect.move(offset)
        bg = getattr(pal, self.bg_role, pal.surface_2)
        bcol = pal.accent if (self.focused and not self.disabled) else pal.border
        draw_box(canvas, r, bg, bg, radius=6, border_width=1, border_hex=bcol)

        font = get_font(self.font_size, mono=self.mono)
        pad = 7
        inner = pygame.Rect(r.x + pad, r.y + 5, max(8, r.width - pad * 2), max(8, r.height - 10))
        prev_clip = canvas.get_clip()
        canvas.set_clip(prev_clip.clip(inner))

        show_caret = self.focused and not self.disabled and (int(time.monotonic() * 2.0) % 2 == 0)
        if not self.text and not show_caret:
            if self.placeholder:
                clipped = ellipsize_text(self.placeholder, font, inner.width)
                _, th = font.size(clipped)
                py = inner.y + (0 if self.multiline else max(0, (inner.height - th) // 2))
                draw_label(canvas, clipped, font, (inner.x, py), pal.text_dim)
        elif not self.multiline:
            base_txt = ("*" * len(self.text)) if self.password else self.text
            shown = base_txt
            if show_caret:
                shown = base_txt[: self.cursor] + "|" + base_txt[self.cursor :]
            while len(shown) > 1 and font.size(shown)[0] > inner.width:
                shown = shown[1:]
            col = pal.text_dim if self.disabled else pal.text
            _, th = font.size(shown)
            draw_label(canvas, shown, font, (inner.x, inner.y + max(0, (inner.height - th) // 2)), col)
        else:
            shown = self.text
            if show_caret:
                shown = self.text[: self.cursor] + "|" + self.text[self.cursor :]
            lines = wrap_text(shown, font, inner.width)
            lh = font.get_linesize()
            max_scroll = max(0, len(lines) * lh - inner.height)
            if self.scroll_y > max_scroll:
                self.scroll_y = max_scroll
            col = pal.text_dim if self.disabled else pal.text
            y = inner.y - self.scroll_y
            for ln in lines:
                if y + lh >= inner.y and y <= inner.bottom:
                    draw_label(canvas, ln, font, (inner.x, y), col)
                y += lh

        canvas.set_clip(prev_clip)


class UIScrollView:
    """Scrollable multi-line label/image container (used by Terminal & Browser)."""

    def __init__(
        self,
        rect: pygame.Rect,
        text: str = "",
        mono: bool = False,
        font_size: int = 13,
        text_role: str = "text",
        bg_role: Optional[str] = "surface_2",
    ) -> None:
        self.rect = pygame.Rect(rect)
        self.text = text
        self.mono = mono
        self.font_size = font_size
        self.text_role = text_role
        self.bg_role = bg_role
        self.scroll_y = 0
        self.auto_bottom = False
        self.image: Optional[pygame.Surface] = None

    def set_text(self, value: str, scroll_bottom: bool = False) -> None:
        self.text = value
        self.auto_bottom = scroll_bottom
        if not scroll_bottom:
            self.scroll_y = 0

    def handle_wheel(self, dy: int, pos: tuple[int, int], offset: tuple[int, int] = (0, 0)) -> bool:
        if self.rect.move(offset).collidepoint(pos):
            self.auto_bottom = False
            self.scroll_y = max(0, self.scroll_y - dy * 28)
            return True
        return False

    def draw(self, canvas: GpuCanvas64, pal: Palette, offset: tuple[int, int] = (0, 0)) -> None:
        r = self.rect.move(offset)
        if self.bg_role:
            bg = getattr(pal, self.bg_role, pal.surface_2)
            draw_box(canvas, r, bg, bg, radius=6)
        inner = pygame.Rect(r.x + 8, r.y + 6, max(12, r.width - 16), max(12, r.height - 12))
        font = get_font(self.font_size, mono=self.mono)
        lines = wrap_text(self.text, font, inner.width)
        lh = font.get_linesize()
        img_h = (self.image.get_height() + 10) if self.image is not None else 0
        total_h = img_h + len(lines) * lh
        max_scroll = max(0, total_h - inner.height)
        if self.auto_bottom:
            self.scroll_y = max_scroll
        else:
            self.scroll_y = min(self.scroll_y, max_scroll)

        prev_clip = canvas.get_clip()
        canvas.set_clip(prev_clip.clip(inner))
        y = inner.y - self.scroll_y
        if self.image is not None:
            canvas.blit_rgba_surface(self.image, (inner.x, y))
            y += img_h
        tcol = getattr(pal, self.text_role, pal.text)
        for ln in lines:
            if y + lh >= inner.y and y <= inner.bottom:
                draw_label(canvas, ln, font, (inner.x, y), tcol)
            y += lh
        canvas.set_clip(prev_clip)


class WindowFrame:
    """ObsinOS-style movable window with 34px gradient titlebar, _, [], X, and open animation."""

    TITLEBAR_H = 34

    def __init__(
        self,
        app_id: str,
        title: str,
        x: int,
        y: int,
        w: int,
        h: int,
        screen_w: int,
        screen_h: int,
        on_close: Callable[[str], None],
        on_minimize: Callable[[str], None],
        on_toggle_fullscreen: Callable[[str], None],
    ) -> None:
        w = min(w, screen_w - 20)
        h = min(h, screen_h - TASKBAR_HEIGHT - 16)
        if x + w > screen_w:
            x = screen_w - w - 10
        if y + h > screen_h - TASKBAR_HEIGHT:
            y = screen_h - TASKBAR_HEIGHT - h - 8
        x = max(8, x)
        y = max(8, y)

        self.app_id = app_id
        self.title = title
        self.rect = pygame.Rect(x, y, w, h)
        self.saved_rect = self.rect.copy()
        self.minimized = False
        self.maximized = False
        self.drag_active = False
        self.drag_moved = False
        self.drag_mouse_start = (0, 0)
        self.drag_win_start = (x, y)
        self.opened_at = time.monotonic()
        self._on_close = on_close
        self._on_minimize = on_minimize
        self._on_toggle_fullscreen = on_toggle_fullscreen

    def trigger_open_anim(self) -> None:
        self.opened_at = time.monotonic()

    def clamp_to_workarea(self, screen_w: int, screen_h: int) -> None:
        if self.maximized:
            self.rect = pygame.Rect(0, 0, screen_w, screen_h)
            return
        max_x = max(0, screen_w - self.rect.width)
        max_y = max(0, screen_h - TASKBAR_HEIGHT - self.rect.height)
        self.rect.x = max(0, min(max_x, self.rect.x))
        self.rect.y = max(0, min(max_y, self.rect.y))

    def content_rect(self) -> pygame.Rect:
        if self.maximized:
            return pygame.Rect(self.rect.x + 10, self.rect.y + 10, self.rect.width - 20, self.rect.height - 20)
        return pygame.Rect(
            self.rect.x + 10,
            self.rect.y + self.TITLEBAR_H + 10,
            self.rect.width - 20,
            self.rect.height - self.TITLEBAR_H - 20,
        )

    def _control_rects(self) -> tuple[pygame.Rect, pygame.Rect, pygame.Rect]:
        y = self.rect.y + (self.TITLEBAR_H - 22) // 2
        btn_close = pygame.Rect(self.rect.right - 8 - 26, y, 26, 22)
        btn_max = pygame.Rect(self.rect.right - 8 - 56, y, 26, 22)
        btn_min = pygame.Rect(self.rect.right - 8 - 86, y, 26, 22)
        return btn_min, btn_max, btn_close

    def anim_offset_and_alpha(self) -> tuple[int, int]:
        elapsed = time.monotonic() - self.opened_at
        if elapsed >= 0.14 or self.maximized:
            return 0, 255
        t = max(0.0, min(1.0, elapsed / 0.14))
        ease = 1.0 - (1.0 - t) * (1.0 - t)
        dy = int(round((1.0 - ease) * 8))
        alpha = max(40, min(255, int(round(ease * 255))))
        return dy, alpha

    def handle_titlebar_mouse_down(self, pos: tuple[int, int]) -> bool:
        if self.maximized or self.minimized:
            return False
        tbar = pygame.Rect(self.rect.x, self.rect.y, self.rect.width, self.TITLEBAR_H)
        if not tbar.collidepoint(pos):
            return False
        btn_min, btn_max, btn_close = self._control_rects()
        if btn_close.collidepoint(pos):
            self._on_close(self.app_id)
            return True
        if btn_max.collidepoint(pos):
            self._on_toggle_fullscreen(self.app_id)
            return True
        if btn_min.collidepoint(pos):
            self._on_minimize(self.app_id)
            return True
        self.drag_active = True
        self.drag_moved = False
        self.drag_mouse_start = pos
        self.drag_win_start = self.rect.topleft
        return True

    def update_drag(self, pos: tuple[int, int], left_pressed: bool, screen_w: int, screen_h: int) -> None:
        if not self.drag_active:
            return
        if not left_pressed or self.maximized or self.minimized:
            self.drag_active = False
            return
        dx = pos[0] - self.drag_mouse_start[0]
        dy = pos[1] - self.drag_mouse_start[1]
        if not self.drag_moved:
            if abs(dx) > 5 or abs(dy) > 5:
                self.drag_moved = True
            else:
                return
        self.rect.x = self.drag_win_start[0] + dx
        self.rect.y = self.drag_win_start[1] + dy
        self.clamp_to_workarea(screen_w, screen_h)

    def draw_chrome(self, canvas: GpuCanvas64, pal: Palette, is_active: bool) -> tuple[int, int]:
        dy, alpha = self.anim_offset_and_alpha()
        draw_rect = self.rect.move(0, dy)
        if self.maximized:
            draw_box(canvas, draw_rect, pal.surface, pal.surface, radius=0, border_width=0)
            return 0, 255

        border_col = pal.accent if is_active else pal.border
        draw_box(
            canvas,
            draw_rect,
            pal.surface,
            pal.surface,
            radius=10,
            border_width=1,
            border_hex=border_col,
            alpha=alpha,
        )
        tbar = pygame.Rect(draw_rect.x + 1, draw_rect.y + 1, draw_rect.width - 2, self.TITLEBAR_H)
        draw_box(canvas, tbar, TASKBAR_GRAD_COLOR, TASKBAR_COLOR, radius=9, alpha=alpha)
        # Square off bottom edge of titlebar cleanly
        seam = pygame.Rect(tbar.x, tbar.bottom - 8, tbar.width, 8)
        draw_box(canvas, seam, TASKBAR_COLOR, TASKBAR_COLOR, radius=0, alpha=alpha)
        sep = pygame.Rect(tbar.x, tbar.bottom, tbar.width, 1)
        draw_box(canvas, sep, TASKBAR_BORDER, TASKBAR_BORDER, radius=0, alpha=alpha)

        font = get_font(13, bold=True)
        title_txt = ellipsize_text(self.title, font, max(40, tbar.width - 110))
        _, th = font.size(title_txt)
        draw_label(canvas, title_txt, font, (tbar.x + 12, tbar.centery - th // 2), pal.text, alpha16=alpha * 257)

        btn_min, btn_max, btn_close = self._control_rects()
        bf = get_font(11, bold=True)
        for rect, label, col in (
            (btn_min.move(0, dy), "_", pal.surface_3),
            (btn_max.move(0, dy), "[]", pal.surface_3),
            (btn_close.move(0, dy), "X", pal.danger),
        ):
            draw_box(canvas, rect, col, col, radius=6, border_width=1, border_hex=TASKBAR_BORDER, alpha=alpha)
            draw_label_centered(canvas, label, bf, rect, pal.text, alpha16=alpha * 257)
        return dy, alpha
