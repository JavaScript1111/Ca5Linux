#!/usr/bin/env bash
# Lean-OS trim, executed by mkarchiso via arch-chroot AFTER pacstrap and
# BEFORE the squashfs image is created (the script itself is deleted by
# mkarchiso afterwards, so it never ends up inside the ISO).
#
# NoExtract in pacman.conf handles package-level excludes, but its glob
# semantics and line-length limits make long lists unreliable; this
# script enforces the Key5Linux "only what THIS OS needs" contract
# deterministically with plain rm globs.
# NOTE: deliberately NOT set -e: a partially failed trim must not kill the
# whole ISO build - the CI toolchain smoke verifies the outcomes on the
# built rootfs and fails loudly there if something did not apply.
set -u
mark() { echo "::warning::CUSTOMIZE ${1}"; }
mark "start (lean-OS trim entering chroot)"

# --- Key5 trimmed kernel: guarantee the /boot images exist. The mkinitcpio
# pacman hook normally copies vmlinuz into /boot and builds the initramfs
# while pacstrap installs the linux-key5 package, but Path triggers are
# unreliable with hand-rolled package tarballs - do it explicitly.
# Everything this block observes and does is recorded in
# /root/key5-kernel-boot.log, which the ISO build surfaces as error
# annotations if mkarchiso later fails. Runs BEFORE the module trim.
KEY5_BOOTLOG="/root/key5-kernel-boot.log"
{
    echo "modules-dirs: $(ls /usr/lib/modules 2>&1 | tr '\n' ' ')"
    echo "module-dir: $(ls /usr/lib/modules/*-key5 2>&1 | head -n 10 | tr '\n' ' ')"
    echo "boot-before: $(ls /boot 2>&1 | tr '\n' ' ')"
    echo "mkinitcpio: $(command -v mkinitcpio 2>&1)"
    echo "preset: $(ls /etc/mkinitcpio.d 2>&1 | tr '\n' ' ')"
} > "${KEY5_BOOTLOG}" 2>&1
KEY5_BOOT_FAILED=0
for kdir in /usr/lib/modules/*-key5; do
    [ -d "${kdir}" ] || continue
    if [ ! -f /boot/vmlinuz-linux-key5 ] && [ -f "${kdir}/vmlinuz" ]; then
        install -Dm644 "${kdir}/vmlinuz" /boot/vmlinuz-linux-key5 \
            || KEY5_BOOT_FAILED=1
    fi
done
if [ ! -f /boot/initramfs-linux-key5.img ]; then
    if command -v mkinitcpio >/dev/null 2>&1 \
        && [ -f /etc/mkinitcpio.d/linux-key5.preset ] \
        && [ -f /boot/vmlinuz-linux-key5 ]; then
        mkinitcpio -p linux-key5 >> "${KEY5_BOOTLOG}" 2>&1 \
            || KEY5_BOOT_FAILED=1
    else
        KEY5_BOOT_FAILED=1
        echo "mkinitcpio-fallback: prerequisites missing" >> "${KEY5_BOOTLOG}"
    fi
fi
{
    echo "boot-after: $(ls /boot 2>&1 | tr '\n' ' ')"
    echo "failed: ${KEY5_BOOT_FAILED}"
} >> "${KEY5_BOOTLOG}" 2>&1
if [ "${KEY5_BOOT_FAILED}" -ne 0 ]; then
    echo "[key5linux] warn: could not ensure /boot images for linux-key5" >&2
fi
ATA_IN_INITRAMFS="$(lsinitcpio /boot/initramfs-linux-key5.img 2>/dev/null | grep -c "ata_piix\|ahci\|sr_mod\|sd_mod" || true)"
ATA_IN_TREE="$(ls /usr/lib/modules/*-key5/kernel/drivers/ata/ 2>&1 | head -n 8 | tr '\n' ' ' || true)"
mark "kernel boot images ensured: initramfs-storage-mods=${ATA_IN_INITRAMFS:-0} tree-ata=[${ATA_IN_TREE:-?}]"

# --- Bluetooth: removed entirely (firmware + kernel stack).
# Realtek BT cannot be separated from their WiFi firmware files - kept.
rm -f /usr/lib/firmware/intel/ibt-*
rm -f /usr/lib/firmware/brcm/BCM*
rm -f /usr/lib/firmware/mediatek/BT_RAM_CODE_* /usr/lib/firmware/mediatek/mt7925/BT_RAM_CODE_*
rm -rf /usr/lib/modules/*/kernel/net/bluetooth /usr/lib/modules/*/kernel/drivers/bluetooth
true  # bluetooth removed

# --- dead kernel subsystems for a 2020s desktop ---
rm -rf /usr/lib/modules/*/kernel/drivers/infiniband \
       /usr/lib/modules/*/kernel/drivers/isdn \
       /usr/lib/modules/*/kernel/drivers/pcmcia \
       /usr/lib/modules/*/kernel/drivers/parport \
       /usr/lib/modules/*/kernel/drivers/staging \
       /usr/lib/modules/*/kernel/drivers/accessibility \
       /usr/lib/modules/*/kernel/drivers/firewire
rm -f /usr/lib/modules/*/kernel/drivers/ata/pata_*
rm -rf /usr/lib/modules/*/kernel/sound/isa \
       /usr/lib/modules/*/kernel/net/hamradio \
       /usr/lib/modules/*/kernel/net/can \
       /usr/lib/modules/*/kernel/net/nfc
true  # dead kernel subsystems removed

# --- server / legacy firmware the desktop never touches ---
rm -rf /usr/lib/firmware/qat_* /usr/lib/firmware/hfi1_* \
       /usr/lib/firmware/isci /usr/lib/firmware/e100 \
       /usr/lib/firmware/bnx2 /usr/lib/firmware/bnx2x \
       /usr/lib/firmware/intel/qat /usr/lib/firmware/intel/catpt
rm -f /usr/lib/firmware/intel/dsp_fw_* /usr/lib/firmware/intel/fw_sst_*
true  # server/legacy firmware removed

# --- pre-2013 Intel WiFi firmware (Centrino era);
# 3160/7260/7265/8265 and every ax/be (WiFi 6/6E/7) family stay ---
rm -f /usr/lib/firmware/iwlwifi-{100,1000,105,135,2000,2030,3945,4965,5000,5150,6000,6000g2a,6000g2b,6050}-*

# --- MediaTek: WiFi-router SoCs (mt798x/mt7996) and ARM Chromebook
# coprocessors (mt81xx) are not PC hardware; laptop WiFi
# (mt7902/7922/7961/7925/7927) stays ---
rm -rf /usr/lib/firmware/mediatek/mt7915* /usr/lib/firmware/mediatek/mt7916* \
       /usr/lib/firmware/mediatek/mt798* /usr/lib/firmware/mediatek/mt7996* \
       /usr/lib/firmware/mediatek/mt81* /usr/lib/firmware/mediatek/sof*
true  # old wifi + mediatek blobs removed

# --- C11/x86_64-only toolchain: gcc C++ headers, gdb's libcc1, and
# clang's cross-architecture builtin headers (arm/riscv/s390/ppc/
# hexagon/... plus cuda/hip/opencl/hlsl) are dead weight here ---
rm -rf /usr/include/c++
rm -f /usr/lib/gcc/*/libcc1*
rm -f /usr/lib/clang/*/include/{arm_*,arm64_*,riscv_*,s390*,ppc_*,hexagon*,larch*,lsx*,lasx*,velintr*,vecintr*,altivec*,hvx_*,msa.h,htmintr*,htmxlintr*,nvptx*,amdgpu*,amdhsa*,wasm_simd*,opencl-c*,hlsl*,cuda_wrappers*,ppc_wrappers*,zos_wrappers*,openmp_wrappers*,llvm_libc_wrappers*,llvm_offload_wrappers*,__clang_cuda_*,__clang_gpu_*,__clang_hip_*,__clang_spirv_*}
true  # toolchain trimmed

# --- regenerate module metadata for the trimmed tree so modules.dep
# does not reference removed .ko files ---
for kdir in /usr/lib/modules/*; do
    [ -d "${kdir}" ] || continue
    depmod -a "$(basename "${kdir}")" || echo "[key5linux] warn: depmod failed for ${kdir}" >&2
done

mark "done (depmod rerun included)"
echo "[key5linux] lean-OS trim (customize_airootfs) applied"
exit 0
