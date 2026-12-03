#!/usr/bin/bash
# Apply Key5Linux release branding after Arch-owned release files are installed.
set -euo pipefail

branding_dir="/usr/share/key5linux/distro"

install -Dm0644 "${branding_dir}/os-release" /usr/lib/os-release
ln -sfn ../usr/lib/os-release /etc/os-release
install -Dm0644 "${branding_dir}/lsb-release" /etc/lsb-release
