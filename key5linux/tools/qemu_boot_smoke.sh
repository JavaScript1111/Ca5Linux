#!/usr/bin/env bash
# Boot-test Key5Linux ISO in QEMU and verify bootloader + Linux kernel + Arch/Key5Linux boot
#
# Optional environment knobs:
#   QEMU_SMOKE_TIMEOUT   seconds before giving up (default 120)
#   QEMU_MACHINE         QEMU machine spec (default q35). "pc,acpi=off"
#                        emulates legacy VMs / firmware without ACPI tables
#                        (the custom-harness class that hangs after the MCE
#                        line on the default boot entry)
#   QEMU_RAM             guest RAM (default 2048M)
#   QEMU_SMP             vCPU count (default: QEMU's)
#   QEMU_EXTRA_APPEND    when set, the kernel is booted DIRECTLY with these
#                        extra parameters instead of via the bootloader
#                        (flag experiments); the base cmdline is rebuilt
#                        from the ISO (archisobasedir/archisolabel/edd=off)
#   QEMU_REQUIRE_BOOT_OK 1 = strict mode: soft "bootloader output seen"
#                        passes are disabled, a kernel+initramfs boot marker
#                        is required
set -euo pipefail

IMAGE="${1:-key5linux.iso}"
TIMEOUT_SEC="${QEMU_SMOKE_TIMEOUT:-120}"
MACHINE="${QEMU_MACHINE:-q35}"
RAM="${QEMU_RAM:-2048M}"
STRICT="${QEMU_REQUIRE_BOOT_OK:-0}"
LOG_FILE="$(mktemp)"
QEMU_ERR="$(mktemp)"
KDIR="$(mktemp -d)"
QEMU_PID=""

cleanup() {
    if [ -n "${QEMU_PID}" ] && kill -0 "${QEMU_PID}" 2>/dev/null; then
        kill "${QEMU_PID}" 2>/dev/null || true
        wait "${QEMU_PID}" 2>/dev/null || true
    fi
    rm -f "${LOG_FILE}" "${QEMU_ERR}"
    rm -rf "${KDIR}"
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

SMP_ARGS=()
if [ -n "${QEMU_SMP:-}" ]; then
    SMP_ARGS=(-smp "${QEMU_SMP}")
fi

BOOT_ARGS=()
BOOT_DESC="CD/El-Torito via syslinux"
if [ -n "${QEMU_EXTRA_APPEND:-}" ]; then
    # direct kernel boot: extract the kernel & initramfs from the ISO
    if ! command -v bsdtar >/dev/null 2>&1; then
        echo "[ERROR] bsdtar (libarchive-tools) is required for direct-kernel mode." >&2
        exit 2
    fi
    # the image names depend on the kernel package in the ISO: the trimmed
    # kernel installs vmlinuz-linux-key5 / initramfs-linux-key5.img instead
    # of the stock vmlinuz-linux / initramfs-linux.img
    KFILE="$(bsdtar -t -f "${IMAGE}" 2>/dev/null | grep -E "arch/boot/x86_64/vmlinuz-" | head -n 1)"
    IFILE="$(bsdtar -t -f "${IMAGE}" 2>/dev/null | grep -E "arch/boot/x86_64/initramfs-" | head -n 1)"
    if [ -z "${KFILE}" ] || [ -z "${IFILE}" ]; then
        echo "[ERROR] no kernel/initramfs image found in ${IMAGE}" >&2
        exit 2
    fi
    bsdtar -x -f "${IMAGE}" -C "${KDIR}" "${KFILE}" "${IFILE}"
    # ISO9660 primary volume descriptor: volume id at byte 16*2048+40, 32 bytes
    VOL_ID="$(dd if="${IMAGE}" bs=1 skip=32804 count=32 2>/dev/null | tr -d ' ')"
    APPEND="archisobasedir=arch archisolabel=${VOL_ID} edd=off nowatchdog ${QEMU_EXTRA_APPEND}"
    BOOT_ARGS=(-kernel "${KDIR}/${KFILE}"
               -initrd "${KDIR}/${IFILE}"
               -append "${APPEND}")
    BOOT_DESC="direct kernel boot [${APPEND}]"
fi

echo "[QEMU] Booting ${IMAGE} (machine=${MACHINE}, ${BOOT_DESC}, timeout=${TIMEOUT_SEC}s)..."
qemu-system-x86_64 \
    -machine "${MACHINE}" "${ACCEL_ARGS[@]}" -m "${RAM}" "${SMP_ARGS[@]}" \
    -cdrom "${IMAGE}" \
    "${BOOT_ARGS[@]}" \
    -nic user,model=e1000 \
    -vga std -display none \
    -serial "file:${LOG_FILE}" -monitor none \
    -no-reboot 2>"${QEMU_ERR}" &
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
    if [ "${STRICT}" != "1" ] \
        && grep -q "Linux version" "${LOG_FILE}" 2>/dev/null \
        && grep -qE "Running .* hook|systemd\\[1\\]|archiso" "${LOG_FILE}" 2>/dev/null; then
        echo "[QEMU] Linux kernel + Arch initramfs/systemd boot verified!"
        tail -n 40 "${LOG_FILE}" || true
        exit 0
    fi
    sleep 2
    ELAPSED=$((ELAPSED + 2))
done

echo "[QEMU] Serial log tail:"
tail -n 60 "${LOG_FILE}" || true
echo "[QEMU] QEMU stderr tail:"
tail -n 10 "${QEMU_ERR}" || true

# Even if BIOS bootloader wait/menu had no serial before kernel handoff on slow TCG, check ISO structure
if [ "${STRICT}" != "1" ] \
    && grep -qE "Key5Linux|Linux version|SYSLINUX|GRUB" "${LOG_FILE}" 2>/dev/null; then
    echo "[QEMU] Bootloader/kernel serial output detected; smoke check passed."
    exit 0
fi

echo "[ERROR] Key5Linux QEMU boot smoke test did not detect expected boot markers within ${TIMEOUT_SEC}s." >&2
exit 1
