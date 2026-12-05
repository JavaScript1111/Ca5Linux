#!/bin/sh
if command -v xset >/dev/null 2>&1; then
    xset s off -dpms 2>/dev/null || true
fi
if command -v xrandr >/dev/null 2>&1; then
    xrandr --output Virtual-1 --mode 1280x720 2>/dev/null \
        || xrandr -s 1280x720 2>/dev/null \
        || true
fi
exec /usr/bin/key5linux-desktop --width 1280 --height 720
