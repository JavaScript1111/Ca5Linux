#!/usr/bin/env bash
# Build the trimmed Key5Linux kernel package ("linux-key5") from the upstream
# Linux source, starting from the current Arch Linux kernel configuration
# and applying key5linux/kernel/config.fragment (merge_config.sh + olddefconfig).
#
# Runs INSIDE an archlinux:latest docker container (the CI runner has full
# network access - kernel.org + gitlab.archlinux.org). Output: a pacman
# package + repo database in the given output directory, which build_archiso.sh
# consumes through a local [key5] file:// repository.
#
# Usage: build_kernel.sh <output-dir>   (default: /out)
#
# The Linux Kernel stays GPL-2.0 (COPYING is shipped in
# /usr/share/licenses/linux-key5/); Arch Linux packaging conventions
# (usr/lib/modules/<kver>/pkgbase + mkinitcpio preset) are preserved so the
# stock mkinitcpio pacman hook builds the initramfs for this kernel too.
set -euo pipefail

OUT_DIR="${1:-/out}"
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
FRAGMENT="${SCRIPT_DIR}/../kernel/config.fragment"

mark() { echo "::warning::KERNEL $*"; }
die()  { echo "::error::KERNEL $*"; exit 1; }

[ -f "${FRAGMENT}" ] || die "config fragment not found: ${FRAGMENT}"
mkdir -p "${OUT_DIR}"

# ---------------------------------------------------------------- tools ----
pacman -Sy --noconfirm --needed base-devel bc cpio zstd xz curl ccache >/dev/null 2>&1

# transparent ccache (Arch's ccache ships /usr/lib/ccache/bin wrappers)
if [ -d /usr/lib/ccache/bin ]; then
    export PATH="/usr/lib/ccache/bin:${PATH}"
    fi

# ------------------------------------------------------- distro version ----
# Distro versions look like "7.3.6.arch1-2" (upstream.archN-pkgrel);
# kernel.org tarballs are named after the upstream part only.
PKGVER="$(pacman -Si linux | awk '/^Version/{print $3; exit}')"
[ -n "${PKGVER}" ] || die "could not determine the distro kernel version"
KV="$(printf '%s' "${PKGVER}" | cut -d- -f1 | sed 's/\.arch[0-9]*$//')"
mark "base distro kernel: ${PKGVER} -> upstream ${KV}"

# idempotency: a matching package from a previous run ends the job early
if compgen -G "${OUT_DIR}/linux-key5-${KV}-*.pkg.tar.zst" >/dev/null \
   && [ -f "${OUT_DIR}/key5.db.tar.gz" ]; then
    mark "linux-key5-${KV} package already present in ${OUT_DIR}, nothing to do"
    exit 0
fi

# ----------------------------------------------------------- sources -------
WORK="$(mktemp -d /tmp/key5-kernel.XXXXXX)"
cd "${WORK}"
if ! curl -fL --retry 3 -o linux.tar.xz \
        "https://cdn.kernel.org/pub/linux/kernel/v${KV%%.*}.x/linux-${KV}.tar.xz"; then
    # fall back to the raw pre-suffix version (e.g. 7.3.6.arch1 -> 7.3.6)
    KV_FALLBACK="$(printf '%s' "${PKGVER}" | cut -d- -f1)"
    if [ "${KV_FALLBACK}" != "${KV}" ] \
       && curl -fL --retry 3 -o linux.tar.xz \
            "https://cdn.kernel.org/pub/linux/kernel/v${KV_FALLBACK%%.*}.x/linux-${KV_FALLBACK}.tar.xz"; then
        KV="${KV_FALLBACK}"
        mark "using upstream version ${KV} instead"
    else
        die "kernel.org download failed for linux-${KV}"
    fi
fi
# The packaging repo keeps the x86_64 config as config.x86_64; the tag equals
# the distro package version (e.g. 7.3.6.arch1-2), so try the exact tag first
# and fall back to the tip of the default branch.
for CFG_URL in \
    "https://gitlab.archlinux.org/archlinux/packaging/packages/linux/-/raw/${PKGVER}/config.x86_64" \
    "https://gitlab.archlinux.org/archlinux/packaging/packages/linux/-/raw/main/config.x86_64" \
    "https://gitlab.archlinux.org/archlinux/packaging/packages/linux/-/raw/master/config.x86_64"; do
    if curl -fL --retry 3 -o arch-config "${CFG_URL}"; then
        echo "config source: ${CFG_URL}"
        break
    fi
done
[ -s arch-config ] || die "could not fetch the Arch kernel config"
tar -xJf linux.tar.xz
cd "linux-${KV}"

# ------------------------------------------------------------- config ------
mark "merging the Key5 cut list into the Arch config"
./scripts/kconfig/merge_config.sh -m "${WORK}/arch-config" "${FRAGMENT}" \
    > "${WORK}/merge.log" 2>&1 || { cat "${WORK}/merge.log"; die "merge_config failed"; }
make olddefconfig >/dev/null
# merge_config leaves a temp file behind
rm -f "${WORK}/arch-config.merged" 2>/dev/null || true

# hard guarantees: anything the OS actually uses MUST survive the merge
ok() { grep -Eq "^CONFIG_${1}=(y|m)$" .config || die "CONFIG_${1} was cut - the OS needs it"; }
for sym in VT UNIX98_PTYS TTY SERIAL_8250 SERIAL_8250_CONSOLE FRAMEBUFFER_CONSOLE \
           EXT4_FS VFAT_FS FAT_FS ISO9660_FS SQUASHFS SQUASHFS_ZSTD \
           OVERLAY_FS BLK_DEV_LOOP DEVTMPFS TMPFS \
           SCSI BLK_DEV_SD BLK_DEV_SR ATA SATA_AHCI ATA_PIIX BLK_DEV_NVME \
           VIRTIO VIRTIO_PCI VIRTIO_BLK VIRTIO_NET \
           NETDEVICES E1000 E1000E R8169 \
           USB USB_XHCI_HCD USB_STORAGE USB_HID HID_GENERIC INPUT_EVDEV \
           DRM DRM_I915 DRM_AMDGPU DRM_NOUVEAU DRM_VIRTIO_GPU \
           SND SND_HDA_INTEL SND_USB_AUDIO \
           BLK_DEV_MD BLK_DEV_DM THERMAL ACPI; do
    ok "${sym}"
done
mark "config verified: all OS-critical options survived the cut"

# ------------------------------------------------------------- build -------
mark "compiling (this is the slow part)"
make -j"$(nproc)"
RELEASE="$(make kernelrelease)"
mark "built kernel release: ${RELEASE}"

# ------------------------------------------------------------ package ------
PKG="${WORK}/pkg"
MODDIR="${PKG}/usr/lib/modules/${RELEASE}"
# NOTE: INSTALL_MOD_PATH must include /usr: modules_install installs to
# <INSTALL_MOD_PATH>/lib/modules/<release>, and the package layout (and
# Arch convention) is usr/lib/modules/<release>. Getting this wrong ships
# a package with no modules at all - everything silently falls back to
# the built-in drivers and machines needing modular drivers (e.g. PIIX
# IDE) cannot find their boot medium.
make INSTALL_MOD_PATH="${PKG}/usr" modules_install >/dev/null
rm -f "${MODDIR}/build" "${MODDIR}/source"        # CI-absolute symlinks
install -D -m 0644 System.map "${MODDIR}/System.map"
install -D -m 0644 .config    "${MODDIR}/config"
install -D -m 0644 arch/x86/boot/bzImage "${MODDIR}/vmlinuz"
echo "linux-key5" > "${MODDIR}/pkgbase"

# mkinitcpio preset (auto-generation would work too - ship it explicitly)
install -D -m 0644 /dev/null "${PKG}/etc/mkinitcpio.d/linux-key5.preset"
cat > "${PKG}/etc/mkinitcpio.d/linux-key5.preset" <<PRESET_EOF
# mkinitcpio preset file for the 'linux-key5' package (Key5Linux trimmed kernel).
# The file-path form of ALL_kver makes mkinitcpio's libalpm script copy the
# kernel image from /usr/lib/modules/${RELEASE}/vmlinuz to /boot/vmlinuz-linux-key5,
# which is exactly where archiso picks it up from.
ALL_kver='/boot/vmlinuz-linux-key5'
PRESETS=('default')
default_image='/boot/initramfs-linux-key5.img'
PRESET_EOF

# the kernel's license (GPL-2.0) ships with the package
install -D -m 0644 COPYING "${PKG}/usr/share/licenses/linux-key5/COPYING"

SIZE="$(du -sb "${PKG}" | cut -f1)"
cat > "${PKG}/.PKGINFO" <<PKGINFO_EOF
pkgname = linux-key5
pkgbase = linux-key5
pkgver = ${KV}-1
pkgdesc = The Linux Kernel and modules, trimmed for Key5Linux (Arch Linux base config)
url = https://kernel.org/
builddate = $(date -u +%s)
packager = Key5Linux CI (based on Arch Linux packaging)
size = ${SIZE}
arch = x86_64
license = GPL-2.0-only WITH Linux-syscall-note
provides = linux
PKGINFO_EOF

# Build the package tarball the way makepkg does: entries WITHOUT a
# leading "./" (pacman's Path triggers - e.g. the mkinitcpio install
# hook watching usr/lib/modules/*/vmlinuz - match clean paths only) and
# with a .MTREE metadata record like every official Arch package.
( cd "${PKG}" && bsdtar -cf .MTREE --format=mtree \
      --options='!all,use-set,type,uid,gid,mode,time,size,mtime,md5,sha256,link' \
      .PKGINFO etc usr ) || rm -f "${PKG}/.MTREE"
PKG_CONTENTS=(.PKGINFO etc usr)
if [ -f "${PKG}/.MTREE" ]; then
    PKG_CONTENTS=(.PKGINFO .MTREE etc usr)
fi
PKGFILE="${OUT_DIR}/linux-key5-${KV}-1-x86_64.pkg.tar.zst"
( cd "${PKG}" && tar --zstd -cf "${PKGFILE}" "${PKG_CONTENTS[@]}" )
NMODS="$(find "${PKG}/usr/lib/modules/${RELEASE}/kernel" -name '*.ko*' 2>/dev/null | wc -l)"
mark "package built: $(basename "${PKGFILE}") ($(du -h "${PKGFILE}" | cut -f1)) mtree=$([ -f "${PKG}/.MTREE" ] && echo yes || echo no) modules=${NMODS}"

( cd "${OUT_DIR}" && repo-add key5.db.tar.gz "$(basename "${PKGFILE}")" >/dev/null )
mark "repo database: ${OUT_DIR}/key5.db.tar.gz"

VM="$(du -h "${MODDIR}/vmlinuz" | cut -f1)"
MM="$(du -sh "${MODDIR}/kernel" 2>/dev/null | cut -f1 || echo 0)"
mark "vmlinuz=${VM} modules=${MM} release=${RELEASE}"

# keep the last build log out of the package dir but drop it in OUT_DIR
cp .config "${OUT_DIR}/linux-key5-${KV}.config" 2>/dev/null || true

rm -rf "${WORK}"
mark "done"
