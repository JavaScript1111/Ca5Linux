"""Arch Linux & Linux kernel system bridge for Key5Linux (including full Arch network control)."""

from __future__ import annotations

from dataclasses import dataclass
from datetime import datetime
from html.parser import HTMLParser
import io
import math
import os
from pathlib import Path
import platform
import re
import shutil
import socket
import ssl
import struct
import subprocess
import threading
import time
from typing import Callable, List, Optional, Tuple
from urllib.parse import urljoin, urlparse
import urllib.request

from PIL import Image
import pygame

from . import OS_NAME, OS_VERSION


@dataclass
class WifiNetwork:
    ssid: str
    signal: int
    security: str
    in_use: bool = False


@dataclass
class SystemOverview:
    os_name: str
    kernel_release: str
    free_ram_mb: int
    total_ram_mb: int
    proc_count: int
    thread_count: int
    disk_free_gb: float
    disk_total_gb: float
    battery_label: str
    net_short_label: str
    net_detail: str
    has_ip: bool
    ipv4: str
    rtc_str: str


def _read_meminfo_mb() -> Tuple[int, int]:
    total_kb = 0
    avail_kb = 0
    try:
        with open("/proc/meminfo", "r", encoding="utf-8") as fh:
            for line in fh:
                if line.startswith("MemTotal:"):
                    total_kb = int(line.split()[1])
                elif line.startswith("MemAvailable:"):
                    avail_kb = int(line.split()[1])
    except Exception:
        pass
    return avail_kb // 1024, total_kb // 1024


def _count_procs_threads() -> Tuple[int, int]:
    procs = 0
    threads = 0
    try:
        for entry in os.scandir("/proc"):
            if entry.is_dir() and entry.name.isdigit():
                procs += 1
                try:
                    threads += len(os.listdir(os.path.join(entry.path, "task")))
                except Exception:
                    threads += 1
    except Exception:
        procs, threads = 1, 1
    return procs, max(procs, threads)


def get_battery_label() -> str:
    ps_root = Path("/sys/class/power_supply")
    if ps_root.is_dir():
        for item in sorted(ps_root.iterdir()):
            if item.name.startswith("BAT"):
                cap_file = item / "capacity"
                if cap_file.is_file():
                    try:
                        pct = int(cap_file.read_text(encoding="utf-8").strip())
                        return f"BAT {pct}%"
                    except Exception:
                        pass
    return "BAT N/A"


def detect_arch_net_backend() -> str:
    if shutil.which("nmcli"):
        try:
            res = subprocess.run(
                ["nmcli", "-t", "-f", "RUNNING", "general"],
                capture_output=True,
                text=True,
                timeout=0.5,
            )
            if res.returncode == 0 and "running" in res.stdout.lower():
                return "NetworkManager (nmcli)"
        except Exception:
            pass
    if shutil.which("iwctl") or shutil.which("networkctl"):
        return "systemd-networkd / iwd"
    return "Linux kernel netstack"


def list_linux_net_devices() -> Tuple[List[str], List[str]]:
    """Return (wired_ifaces, wifi_ifaces) from /sys/class/net."""
    wired: List[str] = []
    wifi: List[str] = []
    net_sys = Path("/sys/class/net")
    if not net_sys.is_dir():
        return wired, wifi
    for entry in sorted(net_sys.iterdir()):
        name = entry.name
        if name == "lo":
            continue
        if (entry / "wireless").is_dir() or name.startswith(("wl", "wlan", "wifi")):
            wifi.append(name)
        elif name.startswith(("en", "eth", "ens", "eno", "usb")):
            wired.append(name)
        else:
            wired.append(name)
    return wired, wifi


def _get_default_gateway() -> str:
    try:
        res = subprocess.run(
            ["ip", "-4", "route", "show", "default"],
            capture_output=True,
            text=True,
            timeout=0.5,
        )
        if res.returncode == 0:
            for line in res.stdout.splitlines():
                parts = line.split()
                if "via" in parts:
                    idx = parts.index("via")
                    if idx + 1 < len(parts):
                        return parts[idx + 1]
    except Exception:
        pass
    return ""


def _get_active_wifi_ssid() -> str:
    if shutil.which("nmcli"):
        try:
            res = subprocess.run(
                ["nmcli", "-t", "-f", "ACTIVE,SSID", "dev", "wifi"],
                capture_output=True,
                text=True,
                timeout=0.6,
            )
            if res.returncode == 0:
                for ln in res.stdout.splitlines():
                    if ln.startswith("yes:"):
                        return ln.split(":", 1)[1].strip()
        except Exception:
            pass
    return ""


def get_network_status() -> Tuple[str, str, bool, str]:
    """Return (tray_label, detail_message, has_ip, ipv4) using Arch Linux networking."""
    iface_kind = "Ethernet"
    active_dev = ""
    ipv4 = ""
    try:
        proc = subprocess.run(
            ["ip", "-4", "-o", "addr", "show", "scope", "global"],
            capture_output=True,
            text=True,
            timeout=0.8,
        )
        if proc.returncode == 0:
            for line in proc.stdout.splitlines():
                parts = line.split()
                if len(parts) >= 4:
                    dev = parts[1]
                    ip_addr = parts[3].split("/")[0]
                    if ip_addr and not ip_addr.startswith("127."):
                        ipv4 = ip_addr
                        active_dev = dev
                        if dev.startswith(("wl", "wlan", "wifi")) or Path(f"/sys/class/net/{dev}/wireless").is_dir():
                            iface_kind = "Wi-Fi"
                        else:
                            iface_kind = "Ethernet"
                        break
    except Exception:
        pass

    if not ipv4:
        try:
            with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
                s.settimeout(0.2)
                s.connect(("1.1.1.1", 80))
                cand = s.getsockname()[0]
                if cand and not cand.startswith("127."):
                    ipv4 = cand
                    active_dev = active_dev or "eth0"
        except Exception:
            pass

    backend = detect_arch_net_backend()
    wired_devs, wifi_devs = list_linux_net_devices()
    gw = _get_default_gateway()

    if ipv4:
        ssid = _get_active_wifi_ssid() if iface_kind == "Wi-Fi" else ""
        top_line = f"Wi-Fi {ssid}"[:11] if ssid else iface_kind
        short = f"{top_line}\n{ipv4}"
        gw_part = f", gateway {gw}" if gw else ""
        dev_part = f" ({active_dev})" if active_dev else ""
        detail = (
            f"Arch Linux {backend}: connected on {iface_kind}{dev_part} — IPv4 {ipv4}{gw_part}. "
            "Use Auto DHCP, Scan Wi-Fi, or Test Internet below."
        )
        return short, detail, True, ipv4

    iface_summary = ", ".join(wired_devs + wifi_devs) or "none"
    short = "Network\nOffline"
    detail = (
        f"Arch Linux {backend}: no global IPv4 lease yet (interfaces: {iface_summary}). "
        "Click Auto DHCP for wired Ethernet or Scan Wi-Fi to connect to WPA2/WPA3."
    )
    return short, detail, False, ""


def arch_auto_connect_async(callback: Callable[[bool, str], None]) -> None:
    """Bring up Arch Linux wired Ethernet / DHCP via NetworkManager, networkctl, or dhcpcd."""

    def _worker() -> None:
        wired_devs, _ = list_linux_net_devices()
        tried: List[str] = []

        if shutil.which("nmcli"):
            tried.append("nmcli")
            try:
                subprocess.run(["nmcli", "networking", "on"], capture_output=True, timeout=3.0)
                for dev in wired_devs:
                    subprocess.run(["nmcli", "device", "connect", dev], capture_output=True, timeout=6.0)
            except Exception:
                pass

        if shutil.which("networkctl"):
            tried.append("networkctl")
            try:
                for dev in wired_devs:
                    subprocess.run(["ip", "link", "set", dev, "up"], capture_output=True, timeout=2.0)
                    subprocess.run(["networkctl", "reconfigure", dev], capture_output=True, timeout=3.0)
            except Exception:
                pass

        if shutil.which("dhcpcd") and wired_devs:
            tried.append("dhcpcd")
            try:
                subprocess.run(["dhcpcd", "-n", wired_devs[0]], capture_output=True, timeout=4.0)
            except Exception:
                pass

        time.sleep(0.4)
        _, _, has_ip, ipv4 = get_network_status()
        if has_ip:
            via = "/".join(tried) if tried else "Arch Linux kernel stack"
            callback(True, f"Arch Linux network active ({via}): IPv4 lease {ipv4}.")
        else:
            via = "/".join(tried) if tried else "no root DHCP client in sandbox"
            callback(
                False,
                f"No DHCP lease acquired yet ({via}). Ensure virtual NIC (-nic user,model=e1000) or cable is attached.",
            )

    threading.Thread(target=_worker, daemon=True).start()


def _strip_ansi(s: str) -> str:
    return re.sub(r"\x1b\[[0-9;]*m", "", s)


def arch_scan_wifi_async(callback: Callable[[bool, str, List[WifiNetwork]], None]) -> None:
    """Scan nearby Wi-Fi networks using Arch Linux nmcli or iwctl."""

    def _worker() -> None:
        _, wifi_devs = list_linux_net_devices()

        if shutil.which("nmcli"):
            try:
                subprocess.run(["nmcli", "radio", "wifi", "on"], capture_output=True, timeout=2.0)
                res = subprocess.run(
                    ["nmcli", "-t", "-f", "IN-USE,SSID,SIGNAL,SECURITY", "device", "wifi", "list", "--rescan", "auto"],
                    capture_output=True,
                    text=True,
                    timeout=8.0,
                )
                if res.returncode == 0:
                    seen: dict[str, WifiNetwork] = {}
                    for raw_ln in res.stdout.splitlines():
                        parts = raw_ln.split(":")
                        if len(parts) < 4:
                            continue
                        in_use = parts[0].strip() == "*"
                        ssid = parts[1].strip()
                        if not ssid:
                            continue
                        try:
                            sig = int(parts[2].strip())
                        except ValueError:
                            sig = 50
                        sec = parts[3].strip() or "OPEN"
                        prev = seen.get(ssid)
                        if prev is None or sig > prev.signal or in_use:
                            seen[ssid] = WifiNetwork(ssid=ssid, signal=sig, security=sec, in_use=in_use)
                    nets = sorted(seen.values(), key=lambda n: (not n.in_use, -n.signal, n.ssid))
                    if nets:
                        callback(True, f"Found {len(nets)} Wi-Fi network(s) via Arch NetworkManager.", nets)
                        return
                    if not wifi_devs:
                        callback(
                            False,
                            "No Wi-Fi radio detected on this machine/VM (using Arch wired Ethernet).",
                            [],
                        )
                        return
                    callback(True, "Wi-Fi scan completed via nmcli: 0 networks in range.", [])
                    return
            except Exception as exc:
                callback(False, f"nmcli Wi-Fi scan error: {exc}", [])
                return

        if shutil.which("iwctl") and wifi_devs:
            wdev = wifi_devs[0]
            try:
                subprocess.run(["iwctl", "station", wdev, "scan"], capture_output=True, timeout=4.0)
                time.sleep(0.8)
                res = subprocess.run(
                    ["iwctl", "station", wdev, "get-networks"],
                    capture_output=True,
                    text=True,
                    timeout=4.0,
                )
                nets: List[WifiNetwork] = []
                for ln in _strip_ansi(res.stdout).splitlines():
                    cleaned = ln.strip()
                    if not cleaned or cleaned.startswith(("Available", "---", "Network name")):
                        continue
                    in_use = cleaned.startswith(">")
                    cleaned = cleaned.lstrip("> ").strip()
                    cols = cleaned.split()
                    if len(cols) >= 2:
                        ssid = cols[0]
                        sec = cols[1].upper()
                        stars = cols[-1].count("*")
                        nets.append(WifiNetwork(ssid=ssid, signal=min(100, max(25, stars * 25)), security=sec, in_use=in_use))
                callback(True, f"Found {len(nets)} Wi-Fi network(s) via Arch iwd ({wdev}).", nets)
                return
            except Exception as exc:
                callback(False, f"iwctl scan error: {exc}", [])
                return

        if not wifi_devs:
            callback(
                False,
                "No wireless adapter present (Arch Linux is using wired Ethernet / host NAT).",
                [],
            )
        else:
            callback(False, "Install/start NetworkManager or iwd on Arch Linux to scan Wi-Fi.", [])

    threading.Thread(target=_worker, daemon=True).start()


def arch_connect_wifi_async(ssid: str, password: str, callback: Callable[[bool, str], None]) -> None:
    """Connect to a Wi-Fi SSID on Arch Linux via nmcli or iwctl."""

    def _worker() -> None:
        target = ssid.strip()
        if not target:
            callback(False, "Select or type a Wi-Fi SSID first.")
            return

        if shutil.which("nmcli"):
            cmd = ["nmcli", "device", "wifi", "connect", target]
            if password:
                cmd += ["password", password]
            try:
                res = subprocess.run(cmd, capture_output=True, text=True, timeout=15.0)
                if res.returncode == 0:
                    _, _, _, ip = get_network_status()
                    ip_note = f" (IPv4 {ip})" if ip else ""
                    callback(True, f"Connected to Wi-Fi '{target}' via NetworkManager{ip_note}!")
                else:
                    err = (res.stderr or res.stdout or "connection failed").strip().splitlines()[0]
                    callback(False, f"nmcli failed for '{target}': {err}")
                return
            except Exception as exc:
                callback(False, f"nmcli error: {exc}")
                return

        _, wifi_devs = list_linux_net_devices()
        if shutil.which("iwctl") and wifi_devs:
            cmd = ["iwctl"]
            if password:
                cmd += ["--passphrase", password]
            cmd += ["station", wifi_devs[0], "connect", target]
            try:
                res = subprocess.run(cmd, capture_output=True, text=True, timeout=15.0)
                if res.returncode == 0:
                    callback(True, f"Connected to Wi-Fi '{target}' via Arch iwd!")
                else:
                    err = (res.stderr or res.stdout or "connection failed").strip()
                    callback(False, f"iwctl failed: {err[:120]}")
                return
            except Exception as exc:
                callback(False, f"iwctl error: {exc}")
                return

        callback(False, "No Wi-Fi hardware or NetworkManager/iwd daemon available in this environment.")

    threading.Thread(target=_worker, daemon=True).start()


_OVERVIEW_CACHE: Tuple[float, Optional[SystemOverview]] = (0.0, None)


def get_system_overview() -> SystemOverview:
    global _OVERVIEW_CACHE
    now_mono = time.monotonic()
    cached_ts, cached_val = _OVERVIEW_CACHE
    if cached_val is not None and (now_mono - cached_ts) < 1.0:
        return cached_val

    free_mb, total_mb = _read_meminfo_mb()
    procs, threads = _count_procs_threads()
    try:
        du = shutil.disk_usage("/")
        disk_free_gb = du.free / (1024 ** 3)
        disk_total_gb = du.total / (1024 ** 3)
    except Exception:
        disk_free_gb, disk_total_gb = 0.0, 0.0
    bat = get_battery_label()
    net_short, net_detail, has_ip, ipv4 = get_network_status()
    now = datetime.now()
    ov = SystemOverview(
        os_name=f"{OS_NAME} v{OS_VERSION} (Arch Linux x86_64)",
        kernel_release=f"{platform.system()} {platform.release()}",
        free_ram_mb=free_mb,
        total_ram_mb=total_mb,
        proc_count=procs,
        thread_count=threads,
        disk_free_gb=disk_free_gb,
        disk_total_gb=disk_total_gb,
        battery_label=bat,
        net_short_label=net_short,
        net_detail=net_detail,
        has_ip=has_ip,
        ipv4=ipv4,
        rtc_str=now.strftime("%Y-%m-%d %H:%M:%S"),
    )
    _OVERVIEW_CACHE = (now_mono, ov)
    return ov


class SoundController:
    """Manages Arch Linux ALSA volume and synthesizes UI/startup chimes."""

    def __init__(self, initial_volume: int = 10) -> None:
        self.volume = max(0, min(20, initial_volume))
        self._mixer_ok = False
        try:
            if not pygame.mixer.get_init():
                pygame.mixer.init(frequency=22050, size=-16, channels=1, buffer=512)
            self._mixer_ok = True
        except Exception:
            self._mixer_ok = False

    @property
    def enabled(self) -> bool:
        return self.volume > 0

    def set_volume(self, level: int) -> None:
        self.volume = max(0, min(20, int(level)))
        amixer = shutil.which("amixer")
        if amixer and os.environ.get("KEY5_HEADLESS_TEST") != "1":
            pct = f"{self.volume * 5}%"
            state = "unmute" if self.volume > 0 else "mute"
            try:
                subprocess.run(
                    [amixer, "-q", "sset", "Master", pct, state],
                    stdout=subprocess.DEVNULL,
                    stderr=subprocess.DEVNULL,
                    timeout=0.5,
                )
            except Exception:
                pass

    def _play_tone(self, freq_hz: float, duration_ms: int) -> None:
        if not self.enabled or not self._mixer_ok:
            return
        try:
            sample_rate = 22050
            n_samples = max(1, int(sample_rate * duration_ms / 1000))
            amp = int(6000 * (self.volume / 20.0))
            buf = bytearray(n_samples * 2)
            for i in range(n_samples):
                env = 1.0
                if i < 80:
                    env = i / 80.0
                elif n_samples - i < 160:
                    env = (n_samples - i) / 160.0
                val = int(amp * env * math.sin(2.0 * math.pi * freq_hz * i / sample_rate))
                struct.pack_into("<h", buf, i * 2, val)
            snd = pygame.mixer.Sound(buffer=bytes(buf))
            snd.play()
        except Exception:
            pass

    def beep(self) -> None:
        self._play_tone(880.0, 55)

    def alert(self) -> None:
        self._play_tone(260.0, 140)

    def startup_chime(self) -> None:
        self._play_tone(659.25, 95)


class _HtmlToTextParser(HTMLParser):
    def __init__(self, base_url: str) -> None:
        super().__init__()
        self.base_url = base_url
        self._skip_depth = 0
        self.parts: list[str] = []
        self.first_image_url: Optional[str] = None

    def handle_starttag(self, tag: str, attrs: list[Tuple[str, Optional[str]]]) -> None:
        t = tag.lower()
        if t in ("script", "style", "noscript", "svg"):
            self._skip_depth += 1
            return
        if t in ("p", "div", "section", "article", "header", "footer", "br", "li", "tr", "h1", "h2", "h3", "h4"):
            self.parts.append("\n")
            if t == "li":
                self.parts.append("• ")
        if t == "img" and self.first_image_url is None:
            attr_map = dict(attrs)
            src = attr_map.get("src") or ""
            if src:
                resolved = urljoin(self.base_url, src)
                if resolved.lower().startswith(("http://", "https://")):
                    self.first_image_url = resolved

    def handle_endtag(self, tag: str) -> None:
        t = tag.lower()
        if t in ("script", "style", "noscript", "svg") and self._skip_depth > 0:
            self._skip_depth -= 1
        elif t in ("p", "div", "h1", "h2", "h3", "h4"):
            self.parts.append("\n")

    def handle_data(self, data: str) -> None:
        if self._skip_depth > 0:
            return
        cleaned = " ".join(data.split())
        if cleaned:
            if self.parts and not self.parts[-1].endswith(("\n", " ")):
                self.parts.append(" ")
            self.parts.append(cleaned)

    def get_text(self) -> str:
        raw = "".join(self.parts)
        lines = [ln.strip() for ln in raw.splitlines()]
        compact: list[str] = []
        prev_blank = False
        for ln in lines:
            if not ln:
                if not prev_blank and compact:
                    compact.append("")
                prev_blank = True
            else:
                compact.append(ln)
                prev_blank = False
        return "\n".join(compact).strip()


def check_internet_async(callback: Callable[[bool, str], None]) -> None:
    """Run DNS + verified TLS HTTPS connectivity check in a background thread."""

    def _worker() -> None:
        targets = ("https://archlinux.org/", "https://github.com/", "https://letsencrypt.org/")
        ctx = ssl.create_default_context()
        last_err = "All HTTPS probes failed"
        for url in targets:
            try:
                t0 = time.monotonic()
                parsed = urlparse(url)
                host = parsed.hostname or ""
                ip = socket.gethostbyname(host)
                req = urllib.request.Request(url, headers={"User-Agent": f"{OS_NAME}/{OS_VERSION}"})
                with urllib.request.urlopen(req, context=ctx, timeout=5.0) as resp:
                    status = getattr(resp, "status", 200)
                ms = int((time.monotonic() - t0) * 1000)
                callback(
                    True,
                    f"Internet OK ({ms} ms): DNS {host} -> {ip}, verified TLS HTTPS HTTP {status}.",
                )
                return
            except Exception as exc:
                last_err = f"{url}: {exc}"
        callback(False, f"Internet check failed ({last_err}). Check DHCP / Wi-Fi / host NAT.")

    threading.Thread(target=_worker, daemon=True).start()


def fetch_url_async(
    url: str,
    callback: Callable[[bool, int, str, str, Optional[pygame.Surface]], None],
) -> None:
    """Fetch HTTP(S) page with verified TLS, extract text and optional first image."""

    def _worker() -> None:
        parsed = urlparse(url.strip())
        if parsed.scheme not in ("http", "https") or not parsed.hostname:
            callback(False, 0, "Invalid URL. Enter an http:// or https:// address.", "", None)
            return
        ctx = ssl.create_default_context() if parsed.scheme == "https" else None
        req = urllib.request.Request(
            url.strip(),
            headers={"User-Agent": f"{OS_NAME}/{OS_VERSION} (Arch Linux; TextPreview)"},
        )
        try:
            with urllib.request.urlopen(req, context=ctx, timeout=6.0) as resp:
                status = int(getattr(resp, "status", 200))
                ctype = (resp.headers.get("Content-Type") or "").lower()
                body = resp.read(262144)
                final_url = resp.geturl()

            if "image/" in ctype:
                img = Image.open(io.BytesIO(body)).convert("RGBA")
                img.thumbnail((580, 220), Image.Resampling.LANCZOS)
                surf = pygame.image.frombuffer(img.tobytes(), img.size, "RGBA").convert_alpha()
                callback(True, status, f"HTTP {status} | Loaded image ({img.width}x{img.height})", final_url, surf)
                return

            text_raw = body.decode("utf-8", errors="replace")
            if "<html" in text_raw.lower() or "<body" in text_raw.lower() or "<div" in text_raw.lower():
                parser = _HtmlToTextParser(final_url)
                parser.feed(text_raw)
                page_text = parser.get_text() or "(Page contained no readable text)"
                img_surf: Optional[pygame.Surface] = None
                if parser.first_image_url:
                    try:
                        ireq = urllib.request.Request(
                            parser.first_image_url,
                            headers={"User-Agent": f"{OS_NAME}/{OS_VERSION}"},
                        )
                        ictx = ssl.create_default_context() if parser.first_image_url.startswith("https://") else None
                        with urllib.request.urlopen(ireq, context=ictx, timeout=4.0) as iresp:
                            ibody = iresp.read(524288)
                        img = Image.open(io.BytesIO(ibody)).convert("RGBA")
                        img.thumbnail((360, 140), Image.Resampling.LANCZOS)
                        img_surf = pygame.image.frombuffer(img.tobytes(), img.size, "RGBA").convert_alpha()
                    except Exception:
                        img_surf = None
            else:
                page_text = text_raw[:8000]
                img_surf = None

            tls_note = "Verified TLS" if final_url.startswith("https://") else "Plain HTTP"
            callback(
                True,
                status,
                f"HTTP {status} | {tls_note} ({final_url})",
                page_text[:8000],
                img_surf,
            )
        except Exception as exc:
            callback(False, 0, f"Request failed: {exc}", f"Could not load {url}:\n{exc}", None)

    threading.Thread(target=_worker, daemon=True).start()


def request_power_action(kind: str) -> str:
    """Trigger reboot or poweroff on live Arch Linux; return status text if suppressed."""
    if os.environ.get("KEY5_ALLOW_POWER_ACTIONS") == "1":
        systemctl = shutil.which("systemctl")
        if systemctl:
            subcmd = "reboot" if kind == "reboot" else "poweroff"
            subprocess.Popen([systemctl, subcmd])
            return f"Executing systemctl {subcmd}..."
    return f"Power action '{kind}' requested (suppressed outside live hardware session)."
