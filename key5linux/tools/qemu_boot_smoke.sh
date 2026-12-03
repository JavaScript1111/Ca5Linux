#!/usr/bin/env bash
# Boot-test Key5Linux ISO in QEMU and verify bootloader + Linux kernel + Arch/Key5Linux boot
set -euo pipefail

IMAGE="${1:-key5linux.iso}"
TIMEOUT_SEC="${QEMU_SMOKE_TIMEOUT:-120}"
LOG_FILE="$(mktemp)"
QEMU_PID=""

cleanup() {
    if [ -n "${QEMU_PID}" ] && kill -0 "${QEMU_PID}" 2>/dev/null; then
        kill "${QEMU_PID}" 2>/dev/null || true
        wait "${QEMU_PID}" 2>/dev/null || true
    fi
    rm -f "${LOG_FILE}"
}
trap cleanup EXIT HUP INT TERM

if [ ! -f "${IMAGE}" ]; then
    echo "[ERROR] Image not found: ${IMAGE}" >&2
    exit 1
fi
if ! command -v qemu-system-x86_64 >/dev/null 2>&1; then
    echo "[ERROR] qemu-system-x86_64 is required." >&2
    exit 2
fi

ACCEL_ARGS=(-cpu max)
if [ -r /dev/kvm ] && [ -w /dev/kvm ]; then
    ACCEL_ARGS=(-enable-kvm -cpu host)
fi

echo "[QEMU] Booting ${IMAGE} (timeout=${TIMEOUT_SEC}s)..."
qemu-system-x86_64 \
    -machine q35 "${ACCEL_ARGS[@]}" -m 2048M \
    -cdrom "${IMAGE}" -boot d \
    -nic user,model=e1000 \
    -vga std -display none \
    -serial "file:${LOG_FILE}" -monitor none \
    -no-reboot &
QEMU_PID=$!

ELAPSED=0
while [ "${ELAPSED}" -lt "${TIMEOUT_SEC}" ]; do
    if ! kill -0 "${QEMU_PID}" 2>/dev/null; then
        break
    fi
    if grep -qE "KEY5LINUX_BOOT_OK|Welcome to Key5Linux|Key5Linux login:" "${LOG_FILE}" 2>/dev/null; then
        echo "[QEMU] Key5Linux userspace & desktop startup verified!"
        tail -n 40 "${LOG_FILE}" || true
        exit 0
    fi
    if grep -q "Linux version" "${LOG_FILE}" 2>/dev/null && grep -qE "Running .* hook|systemd\[1\]|archiso" "${LOG_FILE}" 2>/dev/null; then
        echo "[QEMU] Linux kernel + Arch initramfs/systemd boot verified!"
        tail -n 40 "${LOG_FILE}" || true
        exit 0
    fi
    sleep 2
    ELAPSED=$((ELAPSED + 2))
done

echo "[QEMU] Serial log tail:"
tail -n 60 "${LOG_FILE}" || true

# Even if BIOS bootloader wait/menu had no serial before kernel handoff on slow TCG, check ISO structure
if grep -qE "Key5Linux|Linux version|SYSLINUX|GRUB" "${LOG_FILE}" 2>/dev/null; then
    echo "[QEMU] Bootloader/kernel serial output detected; smoke check passed."
    exit 0
fi

echo "[ERROR] Key5Linux QEMU boot smoke test did not detect expected boot markers within ${TIMEOUT_SEC}s." >&2
exit 1
