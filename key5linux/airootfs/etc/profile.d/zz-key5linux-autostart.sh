# Auto-start the Key5Linux desktop environment on tty1
if [ -z "${DISPLAY:-}" ] && [ -z "${WAYLAND_DISPLAY:-}" ] && [ "$(tty 2>/dev/null || true)" = "/dev/tty1" ]; then
    if [ -z "${KEY5_AUTOSTART_RAN:-}" ]; then
        export KEY5_AUTOSTART_RAN=1
        echo "KEY5LINUX_BOOT_OK: Starting Key5Linux Desktop on Arch Linux..." > /dev/ttyS0 2>/dev/null || true
        /usr/bin/key5linux-session || true
    fi
fi
