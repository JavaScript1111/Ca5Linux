"""Palettes, 64-bit GPU/SIMD drawing primitives, fonts, 64-bit wallpaper, and config persistence."""

from __future__ import annotations

import ctypes
from dataclasses import dataclass
from functools import lru_cache
import json
import os
from pathlib import Path
from typing import Optional, Tuple, Union

from PIL import Image
import pygame

from .gpu64 import GpuCanvas64, hex_to_color64

TASKBAR_HEIGHT = 44
TASKBAR_COLOR = 0x1E1E1E
TASKBAR_GRAD_COLOR = 0x303030
TASKBAR_BORDER = 0x4A4A4A

THEME_DARK = 0
THEME_GREEN = 1
THEME_AMBER = 2
THEME_MONO = 3
THEME_NAMES = ("Dark", "Green", "Amber", "Mono")

USER_APP_SPECS = (
    ("files", "Files", "F", 0xB7791F),
    ("notepad", "Notepad", "N", 0x2563EB),
    ("terminal", "Terminal", ">_", 0x374151),
    ("calculator", "Calculator", "=", 0x0F766E),
    ("snake", "Snake", "S", 0x16A34A),
    ("c_compiler", "C Compiler", "C", 0x7C3AED),
    ("settings", "Settings", "*", 0x64748B),
    ("browser", "Browser", "W", 0x2563EB),
)

RenderTarget = GpuCanvas64


@dataclass(frozen=True)
class Palette:
    bg_desktop: int
    surface: int
    surface_2: int
    surface_3: int
    border: int
    accent: int
    text: int
    text_dim: int
    danger: int
    good: int
    warn: int


PALETTES: Tuple[Palette, ...] = (
    Palette(
        bg_desktop=0x111114,
        surface=0x19191D,
        surface_2=0x232328,
        surface_3=0x303036,
        border=0x48484F,
        accent=0xB7A4DA,
        text=0xF3F0F7,
        text_dim=0xC1BDC8,
        danger=0xD7717A,
        good=0x82C8A5,
        warn=0xD8B26D,
    ),
    Palette(
        bg_desktop=0x111114,
        surface=0x19191D,
        surface_2=0x232328,
        surface_3=0x303036,
        border=0x48484F,
        accent=0x9EBFA7,
        text=0xF3F0F7,
        text_dim=0xC1BDC8,
        danger=0xD7717A,
        good=0x82C8A5,
        warn=0xD8B26D,
    ),
    Palette(
        bg_desktop=0x111114,
        surface=0x19191D,
        surface_2=0x232328,
        surface_3=0x303036,
        border=0x48484F,
        accent=0xD5B879,
        text=0xF3F0F7,
        text_dim=0xC1BDC8,
        danger=0xD7717A,
        good=0x82C8A5,
        warn=0xD8B26D,
    ),
    Palette(
        bg_desktop=0x111114,
        surface=0x19191D,
        surface_2=0x232328,
        surface_3=0x303036,
        border=0x48484F,
        accent=0xD6D6D8,
        text=0xF3F0F7,
        text_dim=0xC1BDC8,
        danger=0xCECECE,
        good=0xD6D6D8,
        warn=0xAAAAAA,
    ),
)


def hex_to_rgb(value: int) -> Tuple[int, int, int]:
    return ((value >> 16) & 0xFF, (value >> 8) & 0xFF, value & 0xFF)


def asset_root() -> Path:
    env_dir = os.environ.get("KEY5_ASSETS_DIR")
    if env_dir and Path(env_dir).is_dir():
        return Path(env_dir)
    repo_assets = Path(__file__).resolve().parent.parent / "assets"
    if repo_assets.is_dir():
        return repo_assets
    return Path("/usr/share/key5linux/assets")


def config_dir() -> Path:
    env_dir = os.environ.get("KEY5_CONFIG_DIR")
    if env_dir:
        return Path(env_dir)
    xdg = os.environ.get("XDG_CONFIG_HOME")
    if xdg:
        return Path(xdg) / "key5linux"
    return Path.home() / ".config" / "key5linux"


def files_workspace_dir() -> Path:
    env_dir = os.environ.get("KEY5_FILES_DIR")
    if env_dir:
        return Path(env_dir)
    return Path.home() / "Key5Files"


def draw_box(
    target: GpuCanvas64,
    rect: pygame.Rect,
    top_hex: int,
    bottom_hex: Optional[int] = None,
    radius: float = 0.0,
    border_width: float = 0.0,
    border_hex: int = 0x000000,
    alpha: int = 255,
    alpha16: Optional[int] = None,
) -> None:
    if rect.width <= 0 or rect.height <= 0:
        return
    a16 = max(0, min(65535, int(alpha) * 257 if alpha16 is None else int(alpha16)))
    top64 = hex_to_color64(top_hex, a16)
    bot64 = top64 if bottom_hex is None else hex_to_color64(bottom_hex, a16)
    brd64 = hex_to_color64(border_hex, a16)
    target.draw_box64(rect, top64, bot64, radius=radius, border_width=border_width, brd64=brd64)


def draw_circle(
    target: GpuCanvas64,
    center: Tuple[int, int],
    radius: int,
    color_hex: int,
    alpha16: int = 65535,
) -> None:
    target.draw_circle64(center, radius, hex_to_color64(color_hex, alpha16))


def draw_label(
    target: GpuCanvas64,
    text: str,
    font: pygame.font.Font,
    pos: Tuple[int, int],
    color_hex: Union[int, Tuple[int, int, int]],
    alpha16: int = 65535,
) -> Tuple[int, int]:
    if isinstance(color_hex, tuple):
        c64 = (color_hex[0] * 257, color_hex[1] * 257, color_hex[2] * 257, alpha16)
    else:
        c64 = hex_to_color64(color_hex, alpha16)
    return target.draw_text(text, font, pos, c64)


def draw_label_centered(
    target: GpuCanvas64,
    text: str,
    font: pygame.font.Font,
    rect: pygame.Rect,
    color_hex: Union[int, Tuple[int, int, int]],
    alpha16: int = 65535,
) -> None:
    tw, th = font.size(text)
    px = rect.centerx - tw // 2
    py = rect.centery - th // 2
    draw_label(target, text, font, (px, py), color_hex, alpha16=alpha16)


_FONT_PATHS_SANS = (
    "/usr/share/fonts/TTF/Montserrat-Medium.ttf",
    "/usr/share/fonts/TTF/Montserrat-Regular.ttf",
    "/usr/share/fonts/montserrat/Montserrat-Regular.ttf",
    "/usr/share/fonts/TTF/DejaVuSans.ttf",
    "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
)
_FONT_PATHS_BOLD = (
    "/usr/share/fonts/TTF/Montserrat-SemiBold.ttf",
    "/usr/share/fonts/TTF/Montserrat-Bold.ttf",
    "/usr/share/fonts/TTF/DejaVuSans-Bold.ttf",
    "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf",
)
_FONT_PATHS_MONO = (
    "/usr/share/fonts/TTF/DejaVuSansMono.ttf",
    "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf",
)


@lru_cache(maxsize=64)
def get_font(size: int, bold: bool = False, mono: bool = False) -> pygame.font.Font:
    candidates = _FONT_PATHS_MONO if mono else (_FONT_PATHS_BOLD if bold else _FONT_PATHS_SANS)
    for path in candidates:
        if os.path.isfile(path):
            return pygame.font.Font(path, size)
    font = pygame.font.Font(None, int(size * 1.35))
    font.set_bold(bold)
    return font


def wrap_text(text: str, font: pygame.font.Font, max_width: int) -> list[str]:
    lines: list[str] = []
    max_width = max(24, max_width)
    for raw_line in text.split("\n"):
        if raw_line == "":
            lines.append("")
            continue
        words = raw_line.split(" ")
        cur = ""
        for word in words:
            trial = word if not cur else f"{cur} {word}"
            if font.size(trial)[0] <= max_width:
                cur = trial
            else:
                if cur:
                    lines.append(cur)
                if font.size(word)[0] <= max_width:
                    cur = word
                else:
                    chunk = ""
                    for ch in word:
                        if font.size(chunk + ch)[0] <= max_width:
                            chunk += ch
                        else:
                            if chunk:
                                lines.append(chunk)
                            chunk = ch
                    cur = chunk
        lines.append(cur)
    return lines or [""]


def ellipsize_text(text: str, font: pygame.font.Font, max_width: int) -> str:
    if font.size(text)[0] <= max_width:
        return text
    ellipsis = "..."
    if font.size(ellipsis)[0] > max_width:
        return ""
    trimmed = text
    while trimmed and font.size(trimmed + ellipsis)[0] > max_width:
        trimmed = trimmed[:-1]
    return trimmed + ellipsis


class Key5Config:
    """Persists theme, brightness, volume, and wallpaper selection on Arch Linux."""

    def __init__(self) -> None:
        self.theme: int = THEME_DARK
        self.brightness: int = 20
        self.volume: int = 10
        self.custom_wallpaper: bool = False
        self.saved_to_disk: bool = False
        self.load()

    @property
    def config_file(self) -> Path:
        return config_dir() / "config.json"

    def load(self) -> None:
        cfg = self.config_file
        if not cfg.is_file():
            return
        try:
            data = json.loads(cfg.read_text(encoding="utf-8"))
            self.theme = int(data.get("theme", THEME_DARK)) % len(PALETTES)
            self.brightness = max(4, min(20, int(data.get("brightness", 20))))
            self.volume = max(0, min(20, int(data.get("volume", 10))))
            self.custom_wallpaper = bool(data.get("custom_wallpaper", False))
            self.saved_to_disk = True
        except Exception:
            self.saved_to_disk = False

    def save(self) -> bool:
        try:
            cdir = config_dir()
            cdir.mkdir(parents=True, exist_ok=True)
            payload = {
                "os": "Key5Linux",
                "color_depth_bits": 64,
                "theme": self.theme,
                "theme_name": THEME_NAMES[self.theme],
                "brightness": self.brightness,
                "volume": self.volume,
                "custom_wallpaper": self.custom_wallpaper,
            }
            self.config_file.write_text(json.dumps(payload, indent=2) + "\n", encoding="utf-8")
            self.saved_to_disk = True
            return True
        except Exception:
            self.saved_to_disk = False
            return False


class WallpaperManager:
    """Generates and uploads true 64-bit RGBA16 (16-bit/channel) wallpapers to Key5GPU-64."""

    def __init__(self, config: Key5Config) -> None:
        self.config = config
        self._uploaded_key: Optional[Tuple[int, int, int, bool, int]] = None
        self._cached_rgba16: Optional[ctypes.Array[ctypes.c_uint16]] = None
        self._cached_key: Optional[Tuple[int, int, bool, int]] = None

    def invalidate(self) -> None:
        self._uploaded_key = None
        self._cached_key = None
        self._cached_rgba16 = None

    def toggle_wallpaper(self, accent_hex: int) -> bool:
        _ = accent_hex
        self.config.custom_wallpaper = not self.config.custom_wallpaper
        self.invalidate()
        return self.config.save()

    @staticmethod
    def _build_procedural_rgba16(width: int, height: int, accent_hex: int) -> ctypes.Array[ctypes.c_uint16]:
        """Compute smooth 64-bit (16-bit x 4, 0..65535) accent gradient without 8-bit quantization."""
        red16 = ((accent_hex >> 16) & 0xFF) * 257.0
        green16 = ((accent_hex >> 8) & 0xFF) * 257.0
        blue16 = (accent_hex & 0xFF) * 257.0

        arr = (ctypes.c_uint16 * (width * height * 4))()
        # Smooth row/col ramps in full 16-bit precision
        mv = memoryview(arr).cast("B")
        row_buf = bytearray(width * 8)
        inv_w = 24.0 / max(1, width - 1)
        inv_h = 10.0 / max(1, height - 1)
        base_r = 14.0 * 257.0
        base_gb = 12.0 * 257.0

        import struct as _st

        for y in range(height):
            y_term = 10.0 + y * inv_h
            off = 0
            for x in range(width):
                shade = (y_term + x * inv_w) / 255.0
                r16 = min(65535, int(round(base_r + red16 * shade)))
                g16 = min(65535, int(round(base_gb + green16 * shade)))
                b16 = min(65535, int(round(base_gb + blue16 * shade)))
                _st.pack_into("<HHHH", row_buf, off, r16, g16, b16, 65535)
                off += 8
            mv[y * width * 8 : (y + 1) * width * 8] = row_buf
        return arr

    @staticmethod
    def _load_image_rgba16(width: int, height: int, accent_hex: int) -> ctypes.Array[ctypes.c_uint16]:
        wp_path = asset_root() / "key5linux-wallpaper.png"
        if not wp_path.is_file():
            return WallpaperManager._build_procedural_rgba16(width, height, accent_hex)

        pil_img = Image.open(wp_path)
        iw, ih = pil_img.size
        scale = max(width / max(1, iw), height / max(1, ih))
        nw, nh = max(width, int(round(iw * scale))), max(height, int(round(ih * scale)))
        left = (nw - width) // 2
        top = (nh - height) // 2

        # Resample each channel in 32-bit float ('F' mode) with convex BILINEAR weights (0..65535 guaranteed,
        # zero overshoot, and smooth sub-8-bit 16-bit gradient interpolation!)
        rgb = pil_img.convert("RGB")
        ch_u16 = []
        for ch in rgb.split():
            f_img = ch.convert("F").resize((nw, nh), Image.Resampling.BILINEAR).crop((left, top, left + width, top + height))
            # Scale 0..255 float -> 0..65535 and convert via 32-bit 'I' (unlike 'I;16', 'I' does not clamp to 255!)
            i32_bytes = f_img.point(lambda v: v * 257.0).convert("I").tobytes()
            ch_u16.append((i32_bytes[0::4], i32_bytes[1::4]))

        (r_lo, r_hi), (g_lo, g_hi), (b_lo, b_hi) = ch_u16
        npix = width * height
        interleaved = bytearray(npix * 8)
        interleaved[0::8] = r_lo
        interleaved[1::8] = r_hi
        interleaved[2::8] = g_lo
        interleaved[3::8] = g_hi
        interleaved[4::8] = b_lo
        interleaved[5::8] = b_hi
        interleaved[6::8] = b"\xff" * npix
        interleaved[7::8] = b"\xff" * npix

        arr = (ctypes.c_uint16 * (npix * 4))()
        ctypes.memmove(arr, bytes(interleaved), len(interleaved))
        return arr

    def ensure_uploaded(self, canvas: GpuCanvas64, accent_hex: int) -> None:
        key_data = (canvas.width, canvas.height, self.config.custom_wallpaper, accent_hex if self.config.custom_wallpaper else 0)
        if self._cached_key != key_data or self._cached_rgba16 is None:
            if self.config.custom_wallpaper:
                self._cached_rgba16 = self._build_procedural_rgba16(canvas.width, canvas.height, accent_hex)
            else:
                self._cached_rgba16 = self._load_image_rgba16(canvas.width, canvas.height, accent_hex)
            self._cached_key = key_data

        upload_key = (id(canvas), *key_data)
        if self._uploaded_key != upload_key:
            canvas.set_wallpaper_rgba16(self._cached_rgba16, canvas.width, canvas.height)
            self._uploaded_key = upload_key


@lru_cache(maxsize=32)
def load_snake_icon(name: str, target_px: int = 30) -> Optional[pygame.Surface]:
    path = asset_root() / "snake" / f"{name}.png"
    if not path.is_file():
        return None
    try:
        img = Image.open(path).convert("RGBA")
        if img.size != (target_px, target_px):
            img = img.resize((target_px, target_px), Image.Resampling.LANCZOS)
        return pygame.image.frombuffer(img.tobytes(), (target_px, target_px), "RGBA")
    except Exception:
        return None
