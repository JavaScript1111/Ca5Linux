#!/usr/bin/env bash
# Regenerate key5linux/gpu/key5gpu64_spirv.h from the GLSL sources in
# key5linux/gpu/shaders using glslangValidator (glslang-tools).
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
GPU_DIR="$(cd "${SCRIPT_DIR}/../gpu" && pwd)"

command -v glslangValidator >/dev/null 2>&1 || {
    echo "[ERROR] glslangValidator not found (install glslang-tools)." >&2
    exit 1
}

TMP_SPV="$(mktemp -d)"
trap 'rm -rf "${TMP_SPV}"' EXIT

SHADERS="bg.vert bg.frag ui.vert ui.frag resolve.frag"
for s in ${SHADERS}; do
    glslangValidator -V --target-env vulkan1.0 -o "${TMP_SPV}/${s}.spv" "${GPU_DIR}/shaders/${s}"
done

python3 - "${TMP_SPV}" "${GPU_DIR}" <<'PY'
import struct
import sys
from pathlib import Path

tmp_spv = Path(sys.argv[1])
gpu_dir = Path(sys.argv[2])

names = ["bg.vert", "bg.frag", "ui.vert", "ui.frag", "resolve.frag"]
out = []
out.append("/* SPDX-License-Identifier: GPL-2.0-or-later */")
out.append("/*")
out.append(" * Precompiled SPIR-V shaders for the Key5GPU-64 Vulkan backend.")
out.append(" *")
out.append(" * Generated from the GLSL sources in key5linux/gpu/shaders by glslangValidator")
out.append(" * (--target-env vulkan1.0). Regenerate with:  make -C key5linux spirv")
out.append(" * (requires glslangValidator / glslang-tools on the host).")
out.append(" * DO NOT EDIT BY HAND - edit the GLSL sources and regenerate.")
out.append(" */")
out.append("#ifndef KEY5GPU64_SPIRV_H")
out.append("#define KEY5GPU64_SPIRV_H")
out.append("")
out.append("#include <stdint.h>")
out.append("")
for n in names:
    data = (tmp_spv / f"{n}.spv").read_bytes()
    magic, version = struct.unpack_from("<II", data, 0)
    assert magic == 0x07230203, f"bad SPIR-V magic in {n}"
    assert version == 0x00010000, f"unexpected SPIR-V version in {n}"
    words = struct.unpack("<%dI" % (len(data) // 4), data)
    ident = "k_spv_" + n.replace(".", "_")
    out.append(f"static const uint32_t {ident}[] = {{")
    for i in range(0, len(words), 8):
        row = ", ".join(f"0x{w:08x}u" for w in words[i:i + 8])
        out.append(f"    {row},")
    out.append("};")
    out.append("")
out.append("#endif /* KEY5GPU64_SPIRV_H */")
out.append("")
(gpu_dir / "key5gpu64_spirv.h").write_text("\n".join(out), encoding="utf-8")
print(f"[spirv] wrote {gpu_dir}/key5gpu64_spirv.h")
PY
