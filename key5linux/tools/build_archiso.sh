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
    archiso syslinux mtools dosfstools xorriso squashfs-tools python gcc sdl2

PROFILE_DIR="/tmp/key5-archiso-profile"
WORK_DIR="/tmp/key5-archiso-work"
OUT_DIR="/tmp/key5-archiso-out"
rm -rf "${PROFILE_DIR}" "${WORK_DIR}" "${OUT_DIR}"
mkdir -p "${OUT_DIR}"

echo "[2/7] Cloning upstream Arch Linux releng profile..."
cp -a /usr/share/archiso/configs/releng "${PROFILE_DIR}"

# Size trim inside the ISO rootfs: keep only en/ru/kk locales (Kazakh, Russian,
# English), drop man pages, /usr/share/doc and the Python stdlib test/idle
# suites - the live desktop never reads them. NoExtract patterns are evaluated
# by pacman from last to first, so the negations below re-include the kept
# locale directories. /usr/share/licenses is not touched (license rule).
# NOTE: the directive must live inside the [options] section - appending it at
# EOF would drop it into the [extra] repo section where pacman ignores it.
python3 - "${PROFILE_DIR}/pacman.conf" <<'PYINS'
import pathlib
import sys

path = pathlib.Path(sys.argv[1])
text = path.read_text(encoding="utf-8")
line = (
    "NoExtract = usr/share/locale/* !usr/share/locale/C* !usr/share/locale/en* "
    "!usr/share/locale/ru* !usr/share/locale/kk* usr/share/man/* usr/share/doc/* "
    "usr/lib/girepository-1.0/* usr/share/gir-1.0/* usr/share/gtk-doc/* "
    "usr/share/vala/* "
    "usr/lib/python3*/test/* usr/lib/python3*/idlelib/* "
    "usr/lib/python3*/turtledemo/* usr/lib/python3*/ensurepip/* "
    # Toolchain trim: the desktop only needs clang / clang++ / lld plus the
    # compiler-rt builtins & crt objects for x86_64. Everything else the
    # clang+llvm+gcc packages pull in - analysis tools (c-index-test,
    # libclang.so, clang-format, scan-build), llvm test drivers (llc, opt,
    # llvm-*, FileCheck, llvm-lit -> python), perl, gcc's cc1/cc1plus/lto1,
    # 32-bit & sanitizer compiler-rt runtimes, cmake/LLVM headers - never
    # runs on the live desktop and only burns ~380 MB. gcc's crt objects,
    # libgcc.a and clang's own /usr/lib/clang/<ver>/include headers stay, so
    # both "clang t.c" (default libgcc) and the desktop's
    # --rtlib=compiler-rt link path keep working. CI chroot-compiles a real
    # program from the built rootfs to guard this list.
    # NOTE: /usr/bin/clang is a symlink to the real versioned driver
    # (clang-23), so the versioned name must be re-included after the
    # broad usr/bin/clang-* tool drop, or the compiler vanishes.
    "usr/bin/clang-* !usr/bin/clang-[0-9]* usr/bin/clangd usr/bin/diagtool "
    "usr/bin/hmaptool usr/bin/amdgpu-arch usr/bin/nvptx-arch usr/bin/offload-arch "
    "usr/bin/analyze-build usr/bin/intercept-build usr/bin/run-clang-tidy* "
    "usr/bin/find-all-symbols usr/bin/c-index-test usr/bin/git-clang-format "
    "usr/bin/scan-build* usr/bin/scan-view* "
    "usr/bin/llvm-* !usr/bin/llvm-symbolizer* usr/bin/FileCheck usr/bin/count "
    "usr/bin/not usr/bin/lit* usr/bin/llc usr/bin/lli* usr/bin/opt usr/bin/dsymutil "
    "usr/bin/obj2yaml usr/bin/yaml2obj usr/bin/yaml-bench usr/bin/sancov usr/bin/sanstats "
    "usr/bin/split-file usr/bin/verify-uselistorder usr/bin/bugpoint usr/bin/macho-dump "
    "usr/bin/UnicodeNameMappingGenerator usr/bin/reduce-chunk-list usr/bin/modularize "
    "usr/bin/pp-trace usr/lib/libclang.so* usr/share/clang/* usr/share/opt-viewer/* "
    "usr/lib/cmake/* "
    # compiler-rt ships three lib layouts (i386-pc-linux-gnu/,
    # x86_64-pc-linux-gnu/ and lib/linux/); keep only the x86_64
    # builtins + crt objects from whichever layout clang's driver
    # resolves, drop every sanitizer/fuzzer/offload runtime
    "usr/lib/clang/*/bin/* usr/lib/clang/*/lib/* "
    "!usr/lib/clang/*/lib/x86_64-pc-linux-gnu/libclang_rt.builtins.a "
    "!usr/lib/clang/*/lib/x86_64-pc-linux-gnu/clang_rt.crtbegin.o "
    "!usr/lib/clang/*/lib/x86_64-pc-linux-gnu/clang_rt.crtend.o "
    "!usr/lib/clang/*/lib/linux/clang_rt.crtbegin-x86_64.o "
    "!usr/lib/clang/*/lib/linux/clang_rt.crtend-x86_64.o "
    "!usr/lib/clang/*/lib/linux/libclang_rt.builtins-x86_64.a "
    "usr/bin/gcc usr/bin/g++ usr/bin/c++ usr/bin/cpp usr/bin/gfortran* "
    "usr/bin/gcc-[0-9]* usr/bin/g++-[0-9]* usr/bin/cpp-[0-9]* usr/bin/gcov* "
    "usr/bin/lto-dump* usr/bin/gcc-ar* usr/bin/gcc-nm* usr/bin/gcc-ranlib* "
    "usr/lib/gcc/*/cc1* usr/lib/gcc/*/f951 usr/lib/gcc/*/lto1 "
    "usr/lib/gcc/*/lto-wrapper usr/lib/gcc/*/plugin/* "
    "!usr/lib/gcc/*/crt* !usr/lib/gcc/*/libgcc.a "
    "usr/bin/python* usr/lib/python3*/* usr/share/python* "
    "usr/bin/perl* usr/lib/perl* usr/share/perl* usr/bin/pod* "
    "usr/include/llvm* usr/include/clang/* "
    # compiler trim, round two: this is a C11-only OS - drop gcc's C++
    # headers, gdb's libcc1 and every cross-architecture clang builtin
    # header (arm/riscv/s390/ppc/hexagon/... plus cuda/hip/opencl/hlsl)
    "usr/include/c++/* usr/lib/gcc/*/libcc1* "
    "usr/lib/clang/*/include/arm_* usr/lib/clang/*/include/arm64_* "
    "usr/lib/clang/*/include/riscv_* usr/lib/clang/*/include/s390* "
    "usr/lib/clang/*/include/ppc_* usr/lib/clang/*/include/hexagon* "
    "usr/lib/clang/*/include/larch* usr/lib/clang/*/include/lsx* "
    "usr/lib/clang/*/include/lasx* usr/lib/clang/*/include/velintr* "
    "usr/lib/clang/*/include/vecintr* usr/lib/clang/*/include/altivec* "
    "usr/lib/clang/*/include/hvx_* usr/lib/clang/*/include/msa.h "
    "usr/lib/clang/*/include/htmintr* usr/lib/clang/*/include/htmxlintr* "
    "usr/lib/clang/*/include/nvptx* usr/lib/clang/*/include/amdgpu* "
    "usr/lib/clang/*/include/amdhsa* usr/lib/clang/*/include/wasm_simd* "
    "usr/lib/clang/*/include/opencl-c* usr/lib/clang/*/include/hlsl* "
    "usr/lib/clang/*/include/cuda_wrappers* usr/lib/clang/*/include/ppc_wrappers* "
    "usr/lib/clang/*/include/zos_wrappers* usr/lib/clang/*/include/openmp_wrappers* "
    "usr/lib/clang/*/include/llvm_libc_wrappers* usr/lib/clang/*/include/llvm_offload_wrappers* "
    "usr/lib/clang/*/include/__clang_cuda_* usr/lib/clang/*/include/__clang_gpu_* "
    "usr/lib/clang/*/include/__clang_hip_* usr/lib/clang/*/include/__clang_spirv_* "
    # Bluetooth is gone completely: firmware blobs (Intel ibt, Broadcom
    # BCM hcd, MediaTek BT_RAM_CODE) - Realtek BT cannot be separated
    # from their WiFi firmware files, so those stay
    "usr/lib/firmware/intel/ibt-* usr/lib/firmware/brcm/BCM* "
    "usr/lib/firmware/mediatek/BT_RAM_CODE_* "
    "usr/lib/firmware/mediatek/mt7925/BT_RAM_CODE_* "
    # server / legacy firmware the desktop never touches
    "usr/lib/firmware/qat_* usr/lib/firmware/intel/qat/* "
    "usr/lib/firmware/hfi1_* usr/lib/firmware/isci/* usr/lib/firmware/e100/* "
    "usr/lib/firmware/bnx2/* usr/lib/firmware/bnx2x/* "
    "usr/lib/firmware/intel/catpt/* usr/lib/firmware/intel/dsp_fw_* "
    "usr/lib/firmware/intel/fw_sst_* "
    # pre-2013 Intel WiFi firmware (Centrino era); 3160/7260/7265/8265
    # and all ax/be (WiFi 6/6E/7) families stay
    "usr/lib/firmware/iwlwifi-100-* usr/lib/firmware/iwlwifi-1000-* "
    "usr/lib/firmware/iwlwifi-105-* usr/lib/firmware/iwlwifi-135-* "
    "usr/lib/firmware/iwlwifi-2000-* usr/lib/firmware/iwlwifi-2030-* "
    "usr/lib/firmware/iwlwifi-3945-* usr/lib/firmware/iwlwifi-4965-* "
    "usr/lib/firmware/iwlwifi-5000-* usr/lib/firmware/iwlwifi-5150-* "
    "usr/lib/firmware/iwlwifi-6000-* usr/lib/firmware/iwlwifi-6000g2a-* "
    "usr/lib/firmware/iwlwifi-6000g2b-* usr/lib/firmware/iwlwifi-6050-* "
    # MediaTek: WiFi-router SoCs (mt798x/mt7996) and ARM Chromebook
    # coprocessors (mt81xx) are not PC hardware; laptop WiFi
    # (mt7902/7922/7961/7925/7927) stays
    "usr/lib/firmware/mediatek/mt7915* usr/lib/firmware/mediatek/mt7916* "
    "usr/lib/firmware/mediatek/mt798* usr/lib/firmware/mediatek/mt7996* "
    "usr/lib/firmware/mediatek/mt81* usr/lib/firmware/mediatek/sof* "
    # dead kernel subsystems for a 2020s desktop: bluetooth stack, RDMA /
    # infiniband, ISDN, PCMCIA, parallel port, firewire, staging,
    # speakup, legacy PATA disks, ISA sound cards, hamradio, CAN, NFC
    "usr/lib/modules/*/kernel/net/bluetooth/* usr/lib/modules/*/kernel/drivers/bluetooth/* "
    "usr/lib/modules/*/kernel/drivers/infiniband/* usr/lib/modules/*/kernel/drivers/isdn/* "
    "usr/lib/modules/*/kernel/drivers/pcmcia/* usr/lib/modules/*/kernel/drivers/parport/* "
    "usr/lib/modules/*/kernel/drivers/staging/* usr/lib/modules/*/kernel/drivers/accessibility/* "
    "usr/lib/modules/*/kernel/drivers/firewire/* usr/lib/modules/*/kernel/drivers/ata/pata_* "
    "usr/lib/modules/*/kernel/sound/isa/* usr/lib/modules/*/kernel/net/hamradio/* "
    "usr/lib/modules/*/kernel/net/can/* usr/lib/modules/*/kernel/net/nfc/*\n"
)
if "NoExtract = usr/share/locale/*" not in text:
    text = text.replace("[options]\n", "[options]\n" + line, 1)
path.write_text(text, encoding="utf-8")
PYINS

# Surface the effective NoExtract line in the CI annotations: it is the
# single knob that keeps the toolchain lean and it is worth eyeballing.
NE_LINE="$(grep -m1 '^NoExtract' "${PROFILE_DIR}/pacman.conf" || true)"
if [ -n "${NE_LINE}" ]; then
    echo "NoExtract trim (${#NE_LINE} chars): ${NE_LINE}"
    echo "::warning::PACMAN NoExtract (first 500): $(printf '%s' "${NE_LINE}" | cut -c1-500)"
    echo "::warning::PACMAN NoExtract (last 500): $(printf '%s' "${NE_LINE}" | rev | cut -c1-500 | rev)"
fi

echo "[3/7] Applying Key5Linux identity while preserving Linux & Arch Linux copyrights..."
python3 - "${PROFILE_DIR}/profiledef.sh" <<'PY'
import pathlib, re, sys

path = pathlib.Path(sys.argv[1])
text = path.read_text(encoding="utf-8")
text = re.sub(r'^iso_name=.*$', 'iso_name="key5linux"', text, flags=re.M)
text = re.sub(r'^iso_label=.*$', 'iso_label="KEY5_$(date --date="@${SOURCE_DATE_EPOCH:-$(date +%s)}" +%Y%m)"', text, flags=re.M)
text = re.sub(r'^iso_publisher=.*$', 'iso_publisher="Key5Linux (based on Arch Linux & Linux Kernel)"', text, flags=re.M)
text = re.sub(r'^iso_application=.*$', 'iso_application="Key5Linux Live/Rescue OS"', text, flags=re.M)

# zstd instead of xz for the squashfs rootfs: several times faster image
# creation (and faster runtime decompression) at a modest size increase.
text = re.sub(r"^airootfs_image_tool_options=.*$",
              "airootfs_image_tool_options=('-comp' 'zstd' '-Xcompression-level' '12' '-b' '1M')",
              text, flags=re.M)

# Drop file_permissions entries for stripped releng helper files
for obsolete in ("/root/.automated_script.sh", "/root/.gnupg",
                 "/usr/local/bin/choose-mirror", "/usr/local/bin/Installation_guide",
                 "/usr/local/bin/livecd-sound"):
    text = re.sub(r'^\s*\["' + re.escape(obsolete) + r'"\]="[^"]*"\n', '', text, flags=re.M)

perms_block = (
    '  ["/usr/bin/key5linux-desktop"]="0:0:755"\n'
    '  ["/usr/bin/key5linux-session"]="0:0:755"\n'
    '  ["/usr/lib/key5linux/apply-branding.sh"]="0:0:755"\n'
    '  ["/usr/lib/key5linux/libkey5gpu64.so"]="0:0:755"\n'
    '  ["/root/.xinitrc"]="0:0:755"\n'
)
if 'file_permissions=(' in text:
    text = text.replace('file_permissions=(', 'file_permissions=(\n' + perms_block, 1)
else:
    text += '\nfile_permissions=(\n' + perms_block + ')\n'
path.write_text(text, encoding="utf-8")
PY

echo "[3/7b] Tuning kernel command line for fast VM & real-hardware boot..."
python3 - "${PROFILE_DIR}" <<'PYTUNE'
import pathlib
import sys

profile = pathlib.Path(sys.argv[1])
# edd=off     : skips the BIOS int13 EDD geometry probe, which on large
#               ISO images / BIOSes without ACPI can stall early boot for
#               tens of seconds (seen on real VM harnesses)
# nowatchdog  : no NMI/soft-lockup watchdog timeouts to wait out in VMs
params = "edd=off nowatchdog"

patched = []
for sub, prefix in (("syslinux", "APPEND "), ("grub", "linux ")):
    d = profile / sub
    if not d.is_dir():
        continue
    for cfg in sorted(d.glob("*.cfg")):
        lines = cfg.read_text(encoding="utf-8").splitlines()
        changed = False
        for i, line in enumerate(lines):
            # grub entries indent their "linux ..." lines inside menuentry
            indent = line[: len(line) - len(line.lstrip())]
            if line.lstrip().startswith(prefix) and params.split()[0] not in line:
                lines[i] = indent + line.lstrip().rstrip() + " " + params
                changed = True
        if changed:
            cfg.write_text("\n".join(lines) + "\n", encoding="utf-8")
            patched.append(f"{sub}/{cfg.name}")
print("kernel cmdline tuned in: " + ", ".join(patched))
PYTUNE

echo "[4/7] Composing minimal Key5Linux package set (base + desktop, no releng rescue toolset)..."
rm -f "${PROFILE_DIR}/packages.x86_64"
for pkg_list in packages.base.x86_64 packages.x86_64; do
    while IFS= read -r line; do
        pkg="${line%%#*}"
        pkg="$(echo "${pkg}" | xargs)"
        [ -z "${pkg}" ] && continue
        if pacman -Si "${pkg}" >/dev/null 2>&1; then
            echo "${pkg}" >> "${PROFILE_DIR}/packages.x86_64"
        else
            echo "[WARN] Optional package '${pkg}' not found in mirror; skipping."
        fi
    done < "${REPO_ROOT}/key5linux/${pkg_list}"
done
sort -u -o "${PROFILE_DIR}/packages.x86_64" "${PROFILE_DIR}/packages.x86_64"

echo "[5/7] Installing Key5Linux desktop suite, assets, and Linux/Arch copyright files into airootfs..."
cp -a "${REPO_ROOT}/key5linux/airootfs/." "${PROFILE_DIR}/airootfs/"

echo "      Stripping upstream releng rescue/live-install helpers that are not part of Key5Linux..."
rm -f "${PROFILE_DIR}/airootfs/root/.automated_script.sh" \
      "${PROFILE_DIR}/airootfs/usr/local/bin/choose-mirror" \
      "${PROFILE_DIR}/airootfs/usr/local/bin/Installation_guide" \
      "${PROFILE_DIR}/airootfs/usr/local/bin/livecd-sound" \
      "${PROFILE_DIR}/airootfs/etc/systemd/system/choose-mirror.service" \
      "${PROFILE_DIR}/airootfs/etc/systemd/system/livecd-talk.service" \
      "${PROFILE_DIR}/airootfs/etc/systemd/system/livecd-alsa-unmuter.service" \
      "${PROFILE_DIR}/airootfs/etc/systemd/system/dbus-org.freedesktop.ModemManager1.service" \
      "${PROFILE_DIR}/airootfs/etc/systemd/system/dbus-org.freedesktop.network1.service"
rm -rf "${PROFILE_DIR}/airootfs/usr/local/share/livecd-sounds" \
       "${PROFILE_DIR}/airootfs/root/.gnupg" \
       "${PROFILE_DIR}/airootfs/etc/ssh" \
       "${PROFILE_DIR}/airootfs/etc/systemd/system/cloud-init.target.wants"
for svc in choose-mirror.service sshd.service ModemManager.service \
           hv_fcopy_daemon.service hv_kvp_daemon.service hv_vss_daemon.service \
           vboxservice.service vmtoolsd.service vmware-vmblock-fuse.service \
           livecd-talk.service; do
    rm -f "${PROFILE_DIR}/airootfs/etc/systemd/system/multi-user.target.wants/${svc}"
done
rm -f "${PROFILE_DIR}/airootfs/etc/systemd/system/sockets.target.wants/pcscd.socket" \
      "${PROFILE_DIR}/airootfs/etc/systemd/system/sound.target.wants/livecd-alsa-unmuter.service"

# Minimal initramfs: local ISO boot only, no releng PXE/netboot hooks (nbd/nfs/http).
# zstd keeps initramfs creation fast (xz -9e dominated early build minutes).
cat > "${PROFILE_DIR}/airootfs/etc/mkinitcpio.conf.d/archiso.conf" <<'HOOKS_EOF'
HOOKS=(base udev microcode modconf memdisk archiso archiso_loop_mnt block filesystems keyboard)
COMPRESSION="zstd"
HOOKS_EOF

mkdir -p "${PROFILE_DIR}/airootfs/usr/lib/key5linux/key5linux"
# Native C11 desktop: engine + shell + SDL front-end compiled as one binary.
# The former python/pygame desktop is gone from the OS image entirely.
mkdir -p "${PROFILE_DIR}/airootfs/usr/bin"
gcc -std=c11 -O3 -msse4.1 -ftree-vectorize -pthread -Wall -Wextra -Wno-unused-function \
    -I"${REPO_ROOT}/key5linux/gpu" -I"${REPO_ROOT}/key5linux/desktop" \
    "${REPO_ROOT}/key5linux/gpu/key5gpu64.c" \
    "${REPO_ROOT}/key5linux/desktop/key5shell.c" \
    "${REPO_ROOT}/key5linux/desktop/key5desktop_main.c" \
    -o "${PROFILE_DIR}/airootfs/usr/bin/key5linux-desktop" \
    -ldl -lm $(sdl2-config --cflags --libs 2>/dev/null || echo -lSDL2)

echo "      Compiling native Key5GPU-64 engine (libkey5gpu64.so, 64-bit RGBA16F / RGBA16)..."
gcc -std=c11 -O3 -msse4.1 -ftree-vectorize -fPIC -shared -pthread -Wall -Wextra -Werror \
    -I"${REPO_ROOT}/key5linux/gpu" \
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

# zsh is gone from the package set (Arch installer identity, ~7 MB): root
# logs into bash, and bash's /etc/profile already sources
# /etc/profile.d/zz-key5linux-autostart.sh which auto-launches the Key5Linux
# desktop on tty1 - no .zlogin indirection needed anymore.
rm -f "${PROFILE_DIR}/airootfs/root/.zlogin" "${PROFILE_DIR}/airootfs/root/.zshrc"
sed -i 's#:/root:/usr/bin/zsh#:/root:/bin/bash#' "${PROFILE_DIR}/airootfs/etc/passwd"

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

# Drop boot menu entries for stripped tools (memtest86+, speech, PXE netboot)
rm -f "${PROFILE_DIR}/efiboot/loader/entries/02-archiso-speech-linux.conf" \
      "${PROFILE_DIR}/efiboot/loader/entries/"03-archiso-memtest86+*.conf \
      "${PROFILE_DIR}/syslinux/archiso_pxe.cfg" \
      "${PROFILE_DIR}/syslinux/archiso_pxe-linux.cfg"

# Rebrand bootloader menu titles (preserving license headers) and add serial + VGA console
python3 - "${PROFILE_DIR}" <<'PY'
import pathlib, re, sys

def drop_label_blocks(text: str, names: set[str]) -> str:
    """Remove syslinux `LABEL <name>` blocks (until the next LABEL) for stripped tools."""
    lines = text.splitlines(keepends=True)
    out, i = [], 0
    while i < len(lines):
        if lines[i].startswith("LABEL "):
            name = lines[i].split(None, 1)[1].strip()
            j = i + 1
            while j < len(lines) and not lines[j].startswith("LABEL "):
                j += 1
            if name in names:
                i = j
                continue
        out.append(lines[i])
        i += 1
    return "".join(out)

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

# Remove boot menu entries of tools no longer shipped in the image
for cfg_name, names in {
    "syslinux.cfg": {"pxe"},
    "archiso_sys-linux.cfg": {"archspeech"},
    "archiso_tail.cfg": {"memtest"},
}.items():
    cfg = root / "syslinux" / cfg_name
    if cfg.is_file():
        cfg.write_text(drop_label_blocks(cfg.read_text(encoding="utf-8"), names), encoding="utf-8")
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
