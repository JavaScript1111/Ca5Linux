#!/usr/bin/env bash
# Build bootable Key5Linux (Arch Linux base + ObsinOS-style native desktop) ISO & IMG
# Preserves all Linux Kernel (GPL-2.0) and Arch Linux copyrights and licenses.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "${SCRIPT_DIR}/../.." && pwd)"

if [ "$(id -u)" -ne 0 ]; then
    echo "[ERROR] build_archiso.sh must run as root (e.g. inside privileged archlinux:latest container)." >&2
    exit 1
fi

echo "[1/7] Preparing Arch Linux keyring and archiso build tools..."
if [ ! -d /etc/pacman.d/gnupg/private-keys-v1.d ]; then
    pacman-key --init
    pacman-key --populate archlinux
fi
pacman -Syu --noconfirm --needed \
    archiso grub syslinux mtools dosfstools xorriso squashfs-tools libisoburn edk2-ovmf python gcc

PROFILE_DIR="/tmp/key5-archiso-profile"
WORK_DIR="/tmp/key5-archiso-work"
OUT_DIR="/tmp/key5-archiso-out"
rm -rf "${PROFILE_DIR}" "${WORK_DIR}" "${OUT_DIR}"
mkdir -p "${OUT_DIR}"

echo "[2/7] Cloning upstream Arch Linux releng profile..."
cp -a /usr/share/archiso/configs/releng "${PROFILE_DIR}"

echo "[3/7] Applying Key5Linux identity while preserving Linux & Arch Linux copyrights..."
python3 - "${PROFILE_DIR}/profiledef.sh" <<'PY'
import pathlib, re, sys

path = pathlib.Path(sys.argv[1])
text = path.read_text(encoding="utf-8")
text = re.sub(r'^iso_name=.*$', 'iso_name="key5linux"', text, flags=re.M)
text = re.sub(r'^iso_label=.*$', 'iso_label="KEY5_$(date --date="@${SOURCE_DATE_EPOCH:-$(date +%s)}" +%Y%m)"', text, flags=re.M)
text = re.sub(r'^iso_publisher=.*$', 'iso_publisher="Key5Linux (based on Arch Linux & Linux Kernel)"', text, flags=re.M)
text = re.sub(r'^iso_application=.*$', 'iso_application="Key5Linux Live/Rescue OS"', text, flags=re.M)

perms_block = (
    '  ["/usr/bin/key5linux-desktop"]="0:0:755"\n'
    '  ["/usr/bin/key5linux-session"]="0:0:755"\n'
    '  ["/usr/lib/key5linux/libkey5gpu64.so"]="0:0:755"\n'
    '  ["/root/.xinitrc"]="0:0:755"\n'
)
if 'file_permissions=(' in text:
    text = text.replace('file_permissions=(', 'file_permissions=(\n' + perms_block, 1)
else:
    text += '\nfile_permissions=(\n' + perms_block + ')\n'
path.write_text(text, encoding="utf-8")
PY

echo "[4/7] Resolving and appending Key5Linux desktop packages..."
while IFS= read -r line; do
    pkg="${line%%#*}"
    pkg="$(echo "${pkg}" | xargs)"
    [ -z "${pkg}" ] && continue
    if pacman -Si "${pkg}" >/dev/null 2>&1; then
        echo "${pkg}" >> "${PROFILE_DIR}/packages.x86_64"
    else
        echo "[WARN] Optional package '${pkg}' not found in mirror; skipping."
    fi
done < "${REPO_ROOT}/key5linux/packages.x86_64"
sort -u -o "${PROFILE_DIR}/packages.x86_64" "${PROFILE_DIR}/packages.x86_64"

echo "[5/7] Installing Key5Linux desktop suite, assets, and Linux/Arch copyright files into airootfs..."
cp -a "${REPO_ROOT}/key5linux/airootfs/." "${PROFILE_DIR}/airootfs/"
ln -sf ../usr/lib/os-release "${PROFILE_DIR}/airootfs/etc/os-release"

mkdir -p "${PROFILE_DIR}/airootfs/usr/lib/key5linux/key5linux"
cp -a "${REPO_ROOT}/key5linux/__init__.py" "${PROFILE_DIR}/airootfs/usr/lib/key5linux/key5linux/"
cp -a "${REPO_ROOT}/key5linux/desktop" "${PROFILE_DIR}/airootfs/usr/lib/key5linux/key5linux/"
cp -a "${REPO_ROOT}/key5linux/gpu" "${PROFILE_DIR}/airootfs/usr/lib/key5linux/key5linux/"

echo "      Compiling native Key5GPU-64 engine (libkey5gpu64.so, 64-bit RGBA16F / RGBA16)..."
gcc -std=c11 -O3 -msse4.1 -ftree-vectorize -fPIC -shared -pthread -Wall -Wextra -Werror \
    "${REPO_ROOT}/key5linux/gpu/key5gpu64.c" \
    -o "${PROFILE_DIR}/airootfs/usr/lib/key5linux/libkey5gpu64.so" -ldl -lm

mkdir -p "${PROFILE_DIR}/airootfs/usr/share/key5linux"
cp -a "${REPO_ROOT}/key5linux/assets" "${PROFILE_DIR}/airootfs/usr/share/key5linux/"

mkdir -p "${PROFILE_DIR}/airootfs/usr/share/licenses/key5linux"
for lic in COPYRIGHTS.md COPYING CREDITS; do
    if [ -f "${REPO_ROOT}/${lic}" ]; then
        cp -a "${REPO_ROOT}/${lic}" "${PROFILE_DIR}/airootfs/usr/share/licenses/key5linux/"
    fi
done

if [ -f "${PROFILE_DIR}/airootfs/root/.zlogin" ]; then
    printf '\n# Auto-launch Key5Linux graphical desktop on tty1\nsource /etc/profile.d/zz-key5linux-autostart.sh\n' \
        >> "${PROFILE_DIR}/airootfs/root/.zlogin"
fi

# Configure Arch Linux NetworkManager as the unified Ethernet DHCP + Wi-Fi manager on boot
mkdir -p "${PROFILE_DIR}/airootfs/etc/systemd/system/multi-user.target.wants" \
         "${PROFILE_DIR}/airootfs/etc/NetworkManager/conf.d"
ln -sf /usr/lib/systemd/system/NetworkManager.service \
    "${PROFILE_DIR}/airootfs/etc/systemd/system/multi-user.target.wants/NetworkManager.service"
ln -sf /usr/lib/systemd/system/systemd-resolved.service \
    "${PROFILE_DIR}/airootfs/etc/systemd/system/multi-user.target.wants/systemd-resolved.service"
rm -f "${PROFILE_DIR}/airootfs/etc/systemd/system/multi-user.target.wants/systemd-networkd.service" \
      "${PROFILE_DIR}/airootfs/etc/systemd/system/sockets.target.wants/systemd-networkd.socket" \
      "${PROFILE_DIR}/airootfs/etc/systemd/system/network-online.target.wants/systemd-networkd-wait-online.service"
cat > "${PROFILE_DIR}/airootfs/etc/NetworkManager/conf.d/10-key5linux.conf" <<'EOF'
[main]
dhcp=internal
dns=default
EOF

# Rebrand bootloader menu titles (preserving license headers) and add serial + VGA console
python3 - "${PROFILE_DIR}" <<'PY'
import pathlib, re, sys

root = pathlib.Path(sys.argv[1])
for folder in ("efiboot", "grub", "syslinux"):
    d = root / folder
    if not d.is_dir():
        continue
    for cfg in d.rglob("*"):
        if not cfg.is_file():
            continue
        try:
            txt = cfg.read_text(encoding="utf-8")
        except Exception:
            continue
        orig = txt
        # Replace menu/display titles while keeping SPDX/copyright comments untouched
        lines = []
        for ln in txt.splitlines(keepends=True):
            if ln.lstrip().startswith("#"):
                lines.append(ln)
            else:
                updated = ln.replace("Arch Linux", "Key5Linux")
                if ("archisobasedir=" in updated) and ("console=ttyS0" not in updated):
                    updated = updated.rstrip("\r\n") + " console=ttyS0,115200 console=tty0\n"
                lines.append(updated)
        txt = "".join(lines)
        txt = re.sub(r'^timeout\s+\d+', 'timeout 3', txt, flags=re.M)
        txt = re.sub(r'^TIMEOUT\s+\d+', 'TIMEOUT 30', txt, flags=re.M)
        txt = re.sub(r'^set timeout=\d+', 'set timeout=3', txt, flags=re.M)
        if txt != orig:
            cfg.write_text(txt, encoding="utf-8")
PY

echo "[6/7] Running mkarchiso to build Key5Linux ISO..."
mkarchiso -v -w "${WORK_DIR}" -o "${OUT_DIR}" "${PROFILE_DIR}"

BUILT_ISO="$(ls -1 "${OUT_DIR}"/key5linux-*.iso | head -n 1)"
if [ -z "${BUILT_ISO}" ] || [ ! -f "${BUILT_ISO}" ]; then
    echo "[ERROR] Expected key5linux-*.iso in ${OUT_DIR}, none found." >&2
    exit 1
fi

cp -f "${BUILT_ISO}" "${REPO_ROOT}/key5linux.iso"
rm -rf "${WORK_DIR}" "${OUT_DIR}" "${PROFILE_DIR}"

echo "[7/7] Creating sector-aligned hybrid bootable disk image key5linux.img..."
cp -f "${REPO_ROOT}/key5linux.iso" "${REPO_ROOT}/key5linux.img"
truncate -s %4M "${REPO_ROOT}/key5linux.img"

ls -lh "${REPO_ROOT}/key5linux.iso" "${REPO_ROOT}/key5linux.img"
echo "[OK] Built bootable Key5Linux images: key5linux.iso and key5linux.img"
