"""Key5GPU-64 Python bridge: ctypes binding to libkey5gpu64.so (Vulkan + SIMD C11 engine),
64-bit color math, shelf-packing GPU glyph/icon atlas, and 64-bit (16-bit/channel RGBA) PNG encoder."""

from __future__ import annotations

import ctypes
import os
from pathlib import Path
import struct
import subprocess
import tempfile
from typing import Dict, Optional, Tuple
import zlib

from PIL import Image
import pygame

KEY5_PRIM_BOX = 0
KEY5_PRIM_CIRCLE = 1
KEY5_PRIM_ATLAS = 2

ATLAS_WIDTH = 2048
ATLAS_HEIGHT = 1024
MAX_INSTANCES = 8192

Color64 = Tuple[int, int, int, int]  # (r16, g16, b16, a16) each 0..65535 -> 64 bits/pixel


def hex_to_color64(hex_rgb: int, alpha16: int = 65535) -> Color64:
    """Expand 24-bit hex color to full 64-bit RGBA16 (0..65535 per channel)."""
    r8 = (hex_rgb >> 16) & 0xFF
    g8 = (hex_rgb >> 8) & 0xFF
    b8 = hex_rgb & 0xFF
    return (r8 * 257, g8 * 257, b8 * 257, max(0, min(65535, int(alpha16))))


def rgb8_to_color64(rgb: Tuple[int, int, int], alpha16: int = 65535) -> Color64:
    return (
        max(0, min(255, int(rgb[0]))) * 257,
        max(0, min(255, int(rgb[1]))) * 257,
        max(0, min(255, int(rgb[2]))) * 257,
        max(0, min(65535, int(alpha16))),
    )


class Key5Instance64(ctypes.Structure):
    _fields_ = [
        ("x", ctypes.c_float),
        ("y", ctypes.c_float),
        ("w", ctypes.c_float),
        ("h", ctypes.c_float),
        ("radius", ctypes.c_float),
        ("border_width", ctypes.c_float),
        ("clip_x1", ctypes.c_float),
        ("clip_y1", ctypes.c_float),
        ("clip_x2", ctypes.c_float),
        ("clip_y2", ctypes.c_float),
        ("uv_x1", ctypes.c_float),
        ("uv_y1", ctypes.c_float),
        ("uv_x2", ctypes.c_float),
        ("uv_y2", ctypes.c_float),
        ("top_rgba", ctypes.c_uint16 * 4),
        ("bot_rgba", ctypes.c_uint16 * 4),
        ("brd_rgba", ctypes.c_uint16 * 4),
        ("kind", ctypes.c_uint32),
        ("flags", ctypes.c_uint32),
    ]


_LIB_CACHE: Optional[ctypes.CDLL] = None


def load_key5gpu64_lib() -> ctypes.CDLL:
    """Load prebuilt libkey5gpu64.so or compile it on the fly with gcc -O3."""
    global _LIB_CACHE
    if _LIB_CACHE is not None:
        return _LIB_CACHE

    gpu_dir = Path(__file__).resolve().parent.parent / "gpu"
    c_src = gpu_dir / "key5gpu64.c"

    candidate_paths = [
        Path(os.environ.get("KEY5_GPU_LIB", "")) if os.environ.get("KEY5_GPU_LIB") else None,
        Path("/usr/lib/key5linux/libkey5gpu64.so"),
        Path(tempfile.gettempdir()) / f"libkey5gpu64_{os.getuid()}.so",
    ]
    so_path: Optional[Path] = None
    for cand in candidate_paths:
        if cand and cand.is_file():
            if not c_src.is_file() or cand.stat().st_mtime >= c_src.stat().st_mtime:
                so_path = cand
                break

    if so_path is None:
        if not c_src.is_file():
            raise RuntimeError(f"Missing GPU engine source {c_src} and prebuilt libkey5gpu64.so")
        out_so = Path(tempfile.gettempdir()) / f"libkey5gpu64_{os.getuid()}.so"
        cmd = [
            os.environ.get("CC", "gcc"),
            "-std=c11",
            "-O3",
            "-msse4.1",
            "-ftree-vectorize",
            "-fPIC",
            "-shared",
            "-pthread",
            f"-I{gpu_dir}",
            str(c_src),
            "-o",
            str(out_so),
            "-ldl",
            "-lm",
        ]
        subprocess.run(cmd, check=True)
        so_path = out_so

    lib = ctypes.CDLL(str(so_path))
    lib.key5_renderer_create.argtypes = [ctypes.c_int, ctypes.c_int, ctypes.c_int]
    lib.key5_renderer_create.restype = ctypes.c_void_p

    lib.key5_renderer_destroy.argtypes = [ctypes.c_void_p]
    lib.key5_renderer_destroy.restype = None

    lib.key5_renderer_resize.argtypes = [ctypes.c_void_p, ctypes.c_int, ctypes.c_int]
    lib.key5_renderer_resize.restype = None

    lib.key5_renderer_is_hw_gpu.argtypes = [ctypes.c_void_p]
    lib.key5_renderer_is_hw_gpu.restype = ctypes.c_int

    lib.key5_renderer_backend_name.argtypes = [ctypes.c_void_p]
    lib.key5_renderer_backend_name.restype = ctypes.c_char_p

    lib.key5_renderer_last_frame_ms.argtypes = [ctypes.c_void_p]
    lib.key5_renderer_last_frame_ms.restype = ctypes.c_double

    lib.key5_renderer_set_wallpaper64.argtypes = [
        ctypes.c_void_p,
        ctypes.POINTER(ctypes.c_uint16),
        ctypes.c_int,
        ctypes.c_int,
    ]
    lib.key5_renderer_set_wallpaper64.restype = None

    lib.key5_renderer_update_atlas.argtypes = [
        ctypes.c_void_p,
        ctypes.POINTER(ctypes.c_uint8),
        ctypes.c_int,
        ctypes.c_int,
        ctypes.c_int,
        ctypes.c_int,
    ]
    lib.key5_renderer_update_atlas.restype = None

    lib.key5_renderer_render.argtypes = [
        ctypes.c_void_p,
        ctypes.POINTER(Key5Instance64),
        ctypes.c_int,
        ctypes.POINTER(ctypes.c_uint8),
        ctypes.POINTER(ctypes.c_uint16),
    ]
    lib.key5_renderer_render.restype = None

    _LIB_CACHE = lib
    return lib


def save_png64(path: str | Path, rgba16_bytes: bytes, width: int, height: int) -> None:
    """Write a standards-compliant 64-bit per pixel PNG (16-bit/channel RGBA, color_type=6)."""
    expected = width * height * 8
    if len(rgba16_bytes) != expected:
        raise ValueError(f"Expected {expected} bytes for {width}x{height} RGBA16, got {len(rgba16_bytes)}")

    # Convert little-endian uint16 host buffer -> big-endian network order per PNG spec, with filter=0 per row
    mv = memoryview(rgba16_bytes)
    row_bytes = width * 8
    raw_rows = bytearray((row_bytes + 1) * height)
    dst_off = 0
    for y in range(height):
        raw_rows[dst_off] = 0  # Filter type 0 (None)
        dst_off += 1
        src_row = mv[y * row_bytes : (y + 1) * row_bytes]
        # Byte-swap uint16 LE -> BE cleanly using slice assignment
        raw_rows[dst_off : dst_off + row_bytes : 2] = src_row[1::2]
        raw_rows[dst_off + 1 : dst_off + row_bytes : 2] = src_row[0::2]
        dst_off += row_bytes

    def _chunk(tag: bytes, payload: bytes) -> bytes:
        crc = zlib.crc32(tag)
        crc = zlib.crc32(payload, crc) & 0xFFFFFFFF
        return struct.pack(">I", len(payload)) + tag + payload + struct.pack(">I", crc)

    ihdr = struct.pack(">IIBBBBB", width, height, 16, 6, 0, 0, 0)
    compressed = zlib.compress(bytes(raw_rows), level=6)
    png_data = (
        b"\x89PNG\r\n\x1a\n"
        + _chunk(b"IHDR", ihdr)
        + _chunk(b"IDAT", compressed)
        + _chunk(b"IEND", b"")
    )
    Path(path).parent.mkdir(parents=True, exist_ok=True)
    Path(path).write_bytes(png_data)


class _ShelfAtlas:
    """Shelf-packing RGBA8 glyph & icon atlas uploaded incrementally to GPU/SIMD memory."""

    def __init__(self, width: int = ATLAS_WIDTH, height: int = ATLAS_HEIGHT) -> None:
        self.width = width
        self.height = height
        self.buffer = (ctypes.c_uint8 * (width * height * 4))()
        self.entries: Dict[object, Tuple[float, float, float, float, int, int, int]] = {}
        self.cur_x = 2
        self.cur_y = 2
        self.shelf_h = 0
        self.dirty_y0 = height
        self.dirty_y1 = 0
        self.full_reupload = True

    def clear(self) -> None:
        ctypes.memset(self.buffer, 0, ctypes.sizeof(self.buffer))
        self.entries.clear()
        self.cur_x = 2
        self.cur_y = 2
        self.shelf_h = 0
        self.dirty_y0 = 0
        self.dirty_y1 = self.height
        self.full_reupload = True

    def get_or_pack(
        self,
        key: object,
        rgba_bytes: bytes,
        w: int,
        h: int,
        flags: int,
    ) -> Tuple[float, float, float, float, int, int, int]:
        cached = self.entries.get(key)
        if cached is not None:
            return cached
        if w <= 0 or h <= 0:
            return (0.0, 0.0, 0.0, 0.0, 0, 0, flags)

        if self.cur_x + w + 2 > self.width:
            self.cur_x = 2
            self.cur_y += self.shelf_h + 2
            self.shelf_h = 0

        if self.cur_y + h + 2 > self.height:
            # Atlas full after many unique strings -> reset cleanly mid-between frames
            self.clear()

        px, py = self.cur_x, self.cur_y
        self.cur_x += w + 2
        if h > self.shelf_h:
            self.shelf_h = h

        dst_base = ctypes.addressof(self.buffer)
        row_stride = w * 4
        atlas_stride = self.width * 4
        for row in range(h):
            ctypes.memmove(
                dst_base + (py + row) * atlas_stride + px * 4,
                rgba_bytes[row * row_stride : (row + 1) * row_stride],
                row_stride,
            )

        if py < self.dirty_y0:
            self.dirty_y0 = py
        if py + h > self.dirty_y1:
            self.dirty_y1 = py + h

        entry = (
            px / self.width,
            py / self.height,
            (px + w) / self.width,
            (py + h) / self.height,
            w,
            h,
            flags,
        )
        self.entries[key] = entry
        return entry


class GpuCanvas64:
    """Immediate-mode 64-bit GPU/SIMD command recorder compatible with Key5Linux UI views."""

    def __init__(self, width: int = 1280, height: int = 720, try_hw: bool = True) -> None:
        """try_hw: attempt the hardware Vulkan backend before falling back to SIMD."""
        self.lib = load_key5gpu64_lib()
        self.width = width
        self.height = height
        self.ctx = self.lib.key5_renderer_create(width, height, 1 if try_hw else 0)
        if not self.ctx:
            raise RuntimeError("Failed to initialize Key5GPU-64 renderer")

        self.atlas = _ShelfAtlas()
        self.instances = (Key5Instance64 * MAX_INSTANCES)()
        self.count = 0
        self._clip: pygame.Rect = pygame.Rect(0, 0, width, height)

        self._scanout_buf = (ctypes.c_uint8 * (width * height * 4))()
        self._hdr64_buf: Optional[ctypes.Array[ctypes.c_uint16]] = None

    def close(self) -> None:
        if self.ctx:
            self.lib.key5_renderer_destroy(self.ctx)
            self.ctx = None

    def __del__(self) -> None:
        try:
            self.close()
        except Exception:
            pass

    @property
    def is_hw_gpu(self) -> bool:
        return bool(self.lib.key5_renderer_is_hw_gpu(self.ctx))

    @property
    def backend_name(self) -> str:
        raw = self.lib.key5_renderer_backend_name(self.ctx)
        return raw.decode("utf-8", errors="replace") if raw else "Key5GPU-64"

    @property
    def last_frame_ms(self) -> float:
        return float(self.lib.key5_renderer_last_frame_ms(self.ctx))

    def get_size(self) -> Tuple[int, int]:
        return (self.width, self.height)

    def get_clip(self) -> pygame.Rect:
        return self._clip.copy()

    def set_clip(self, rect: Optional[pygame.Rect]) -> None:
        full = pygame.Rect(0, 0, self.width, self.height)
        if rect is None:
            self._clip = full
        else:
            self._clip = full.clip(rect)

    def begin_frame(self) -> None:
        self.count = 0
        self._clip = pygame.Rect(0, 0, self.width, self.height)

    def set_wallpaper_rgba16(self, rgba16_array: ctypes.Array[ctypes.c_uint16], width: int, height: int) -> None:
        self.lib.key5_renderer_set_wallpaper64(self.ctx, rgba16_array, width, height)

    def draw_box64(
        self,
        rect: pygame.Rect,
        top64: Color64,
        bot64: Optional[Color64] = None,
        radius: float = 0.0,
        border_width: float = 0.0,
        brd64: Optional[Color64] = None,
    ) -> None:
        if rect.width <= 0 or rect.height <= 0 or self.count >= MAX_INSTANCES:
            return
        if self._clip.width <= 0 or self._clip.height <= 0:
            return
        inst = self.instances[self.count]
        inst.x = float(rect.x)
        inst.y = float(rect.y)
        inst.w = float(rect.width)
        inst.h = float(rect.height)
        inst.radius = float(max(0.0, radius))
        inst.border_width = float(max(0.0, border_width))
        inst.clip_x1 = float(self._clip.left)
        inst.clip_y1 = float(self._clip.top)
        inst.clip_x2 = float(self._clip.right)
        inst.clip_y2 = float(self._clip.bottom)
        inst.top_rgba[:] = top64
        inst.bot_rgba[:] = top64 if bot64 is None else bot64
        inst.brd_rgba[:] = (0, 0, 0, 65535) if brd64 is None else brd64
        inst.kind = KEY5_PRIM_BOX
        inst.flags = 0
        self.count += 1

    def draw_circle64(self, center: Tuple[int, int], radius: int, color64: Color64) -> None:
        if radius <= 0 or self.count >= MAX_INSTANCES:
            return
        r = pygame.Rect(center[0] - radius, center[1] - radius, radius * 2, radius * 2)
        if self._clip.width <= 0 or self._clip.height <= 0:
            return
        inst = self.instances[self.count]
        inst.x = float(r.x)
        inst.y = float(r.y)
        inst.w = float(r.width)
        inst.h = float(r.height)
        inst.radius = float(radius)
        inst.border_width = 0.0
        inst.clip_x1 = float(self._clip.left)
        inst.clip_y1 = float(self._clip.top)
        inst.clip_x2 = float(self._clip.right)
        inst.clip_y2 = float(self._clip.bottom)
        inst.top_rgba[:] = color64
        inst.bot_rgba[:] = color64
        inst.brd_rgba[:] = color64
        inst.kind = KEY5_PRIM_CIRCLE
        inst.flags = 0
        self.count += 1

    def draw_text(
        self,
        text: str,
        font: pygame.font.Font,
        pos: Tuple[int, int],
        color64: Color64,
    ) -> Tuple[int, int]:
        if not text or self.count >= MAX_INSTANCES:
            return (0, 0)
        key = ("glyph", id(font), text)
        cached = self.atlas.entries.get(key)
        if cached is None:
            surf = font.render(text, True, (255, 255, 255))
            w, h = surf.get_size()
            tobytes = getattr(pygame.image, "tobytes", None) or pygame.image.tostring
            rgba = tobytes(surf, "RGBA")
            cached = self.atlas.get_or_pack(key, rgba, w, h, flags=1)

        u1, v1, u2, v2, w, h, flags = cached
        if w <= 0 or h <= 0:
            return (0, 0)
        inst = self.instances[self.count]
        inst.x = float(pos[0])
        inst.y = float(pos[1])
        inst.w = float(w)
        inst.h = float(h)
        inst.radius = 0.0
        inst.border_width = 0.0
        inst.clip_x1 = float(self._clip.left)
        inst.clip_y1 = float(self._clip.top)
        inst.clip_x2 = float(self._clip.right)
        inst.clip_y2 = float(self._clip.bottom)
        inst.uv_x1 = u1
        inst.uv_y1 = v1
        inst.uv_x2 = u2
        inst.uv_y2 = v2
        inst.top_rgba[:] = color64
        inst.bot_rgba[:] = color64
        inst.brd_rgba[:] = color64
        inst.kind = KEY5_PRIM_ATLAS
        inst.flags = flags
        self.count += 1
        return (w, h)

    def blit_rgba_surface(
        self,
        surf: pygame.Surface,
        dest: Tuple[int, int] | pygame.Rect,
        cache_key: Optional[object] = None,
        alpha16: int = 65535,
    ) -> None:
        if self.count >= MAX_INSTANCES:
            return
        px = dest.x if isinstance(dest, pygame.Rect) else dest[0]
        py = dest.y if isinstance(dest, pygame.Rect) else dest[1]
        key = cache_key if cache_key is not None else ("surf", id(surf))
        cached = self.atlas.entries.get(key)
        if cached is None:
            w, h = surf.get_size()
            if w > 512 or h > 384:
                return
            tobytes = getattr(pygame.image, "tobytes", None) or pygame.image.tostring
            rgba = tobytes(surf, "RGBA")
            cached = self.atlas.get_or_pack(key, rgba, w, h, flags=2)

        u1, v1, u2, v2, w, h, flags = cached
        if w <= 0 or h <= 0:
            return
        inst = self.instances[self.count]
        inst.x = float(px)
        inst.y = float(py)
        inst.w = float(w)
        inst.h = float(h)
        inst.clip_x1 = float(self._clip.left)
        inst.clip_y1 = float(self._clip.top)
        inst.clip_x2 = float(self._clip.right)
        inst.clip_y2 = float(self._clip.bottom)
        inst.uv_x1 = u1
        inst.uv_y1 = v1
        inst.uv_x2 = u2
        inst.uv_y2 = v2
        inst.top_rgba[:] = (65535, 65535, 65535, max(0, min(65535, alpha16)))
        inst.kind = KEY5_PRIM_ATLAS
        inst.flags = flags
        self.count += 1

    def _sync_atlas(self) -> None:
        if self.atlas.full_reupload:
            self.lib.key5_renderer_update_atlas(
                self.ctx, self.atlas.buffer, self.atlas.width, self.atlas.height, 0, self.atlas.height
            )
            self.atlas.full_reupload = False
            self.atlas.dirty_y0 = self.atlas.height
            self.atlas.dirty_y1 = 0
        elif self.atlas.dirty_y1 > self.atlas.dirty_y0:
            y0 = self.atlas.dirty_y0
            dh = self.atlas.dirty_y1 - y0
            self.lib.key5_renderer_update_atlas(
                self.ctx, self.atlas.buffer, self.atlas.width, self.atlas.height, y0, dh
            )
            self.atlas.dirty_y0 = self.atlas.height
            self.atlas.dirty_y1 = 0

    def finish_frame(
        self,
        need_scanout_rgba8: bool = True,
        need_hdr_rgba16: bool = False,
    ) -> Tuple[Optional[memoryview], Optional[memoryview]]:
        self._sync_atlas()
        p_rgba8 = self._scanout_buf if need_scanout_rgba8 else None
        p_rgba16 = None
        if need_hdr_rgba16:
            if self._hdr64_buf is None:
                self._hdr64_buf = (ctypes.c_uint16 * (self.width * self.height * 4))()
            p_rgba16 = self._hdr64_buf

        self.lib.key5_renderer_render(self.ctx, self.instances, self.count, p_rgba8, p_rgba16)
        out8 = memoryview(self._scanout_buf).cast("B") if need_scanout_rgba8 else None
        out16 = memoryview(self._hdr64_buf).cast("B") if (need_hdr_rgba16 and self._hdr64_buf is not None) else None
        return out8, out16

    def to_pil_rgb(self) -> Image.Image:
        out8, _ = self.finish_frame(need_scanout_rgba8=True, need_hdr_rgba16=False)
        assert out8 is not None
        return Image.frombuffer("RGBA", (self.width, self.height), out8, "raw", "RGBA", 0, 1).convert("RGB")
