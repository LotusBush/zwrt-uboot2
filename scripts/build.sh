#!/bin/bash
# Unified build entry: scripts/build.sh <model> [--release]
# Builds one model from its self-contained overlay, packages the RAM image,
# and (optionally) publishes a timestamped release under $ZXT_FIRMWARE.
set -euo pipefail
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
source "$SCRIPT_DIR/lib/models.sh"

MODEL="${1:-}"
[ -n "$MODEL" ] || { echo "usage: $0 <sg350h|g7615> [--release]" >&2; exit 2; }
RELEASE="${2:-}"

OVERLAY="$(model_get "$MODEL" overlay)"
DEFCFG="$(model_get "$MODEL" defconfig)"
BUILD="$(model_get "$MODEL" builddir)"
IMAGE="$(model_get "$MODEL" image)"
INAME="$(model_get "$MODEL" image_name)"
LOAD="$(model_get "$MODEL" loadaddr)"
PPUVAR="$(model_get "$MODEL" ppu_var)"
PPUFILE="$(model_get "$MODEL" ppu)"

export PATH="$ZXT_TOOLCHAIN_ROOT/host/bin:$ZXT_TOOLCHAIN_ROOT/toolchain-aarch64_cortex-a53_gcc-14.3.0_musl/bin:$PATH"
unset CC
export CROSS_COMPILE=aarch64-openwrt-linux- ARCH=arm

echo "=== [$MODEL] sync overlay ==="
python3 - "$OVERLAY" "$ZXT_UBOOT_SRC" <<'SYNC'
from pathlib import Path
import shutil, sys
src, tgt = Path(sys.argv[1]), Path(sys.argv[2])
n = 0
for p in src.rglob('*'):
    if not p.is_file() or p.name == 'shared-edits.patch':
        continue
    d = tgt / p.relative_to(src)
    d.parent.mkdir(parents=True, exist_ok=True)
    if not d.exists() or p.read_bytes() != d.read_bytes():
        shutil.copy2(p, d); n += 1
print(f"synced {n} changed file(s)")
SYNC

# Guard: both models' registration lines must survive the overlay sync.
echo "=== [$MODEL] registration-line guard ==="
for pair in \
    "drivers/net/Makefile:zx279133" \
    "drivers/net/Makefile:zx279132_imw" \
    "drivers/net/Kconfig:zx279133" \
    "drivers/net/Kconfig:zx279132_imw" \
    "arch/arm/Kconfig:ARCH_ZX279132" \
    "arch/arm/Kconfig:ARCH_ZX279133"; do
    f="${pair%%:*}"; tok="${pair##*:}"
    grep -q "$tok" "$ZXT_UBOOT_SRC/$f" || { echo "GUARD FAIL: $tok missing in $f" >&2; exit 1; }
done
echo "guard OK"

echo "=== [$MODEL] defconfig + build ==="
rm -rf "$BUILD"
make -C "$ZXT_UBOOT_SRC" "$DEFCFG" O="$BUILD" >"$ZXT_WORK/$MODEL-defconfig.log" 2>&1
make -C "$ZXT_UBOOT_SRC" olddefconfig O="$BUILD" >>"$ZXT_WORK/$MODEL-defconfig.log" 2>&1
make -C "$ZXT_UBOOT_SRC" -j50 "$PPUVAR=$PPUFILE" O="$BUILD" >"$ZXT_WORK/$MODEL-build.log" 2>&1 || {
    echo "BUILD FAILED; tail:"; tail -30 "$ZXT_WORK/$MODEL-build.log"; exit 1;
}
grep -q '^EXIT=0' "$ZXT_WORK/$MODEL-build.log" 2>/dev/null || true
echo "build EXIT=0"

# Symbol guard: catch implicit-declaration functions that -Wno-error swallows.
echo "=== [$MODEL] symbol guard ==="
NM="$ZXT_TOOLCHAIN_ROOT/toolchain-aarch64_cortex-a53_gcc-14.3.0_musl/bin/aarch64-openwrt-linux-nm"
command -v "$NM" >/dev/null 2>&1 || NM=nm
case "$MODEL" in
    # Symbols that MUST be in the image: the model's network driver + core.
    g7615) REQ_SYMS="imw_eth_send imw_eth_recv imw_parent_probe _u_boot_list_2_driver_2_zx279132_imw_eth" ;;
    sg350h) REQ_SYMS="zx_uart_setbrg" ;;
    *) REQ_SYMS="" ;;
esac
# If the boot menu/web is enabled, its entry points must be present too.
if grep -q '^CONFIG_RTK_WEB_FAILSAFE=y' "$BUILD/.config" 2>/dev/null; then
    REQ_SYMS="$REQ_SYMS zx_boot_menu"
fi
SYMTAB="$("$NM" "$BUILD/u-boot" 2>/dev/null || true)"
for sym in $REQ_SYMS; do
    grep -qw "$sym" <<< "$SYMTAB" || {
        echo "SYMBOL GUARD FAIL: $sym missing from u-boot (implicit declaration?)" >&2
        exit 1
    }
done
echo "symbol guard OK"

echo "=== [$MODEL] package image ==="
OUT="${ZXT_WORK}/out-$MODEL"
mkdir -p "$OUT"
"$BUILD/tools/mkimage" -A arm64 -O u-boot -T standalone -C none \
    -a "$LOAD" -e "$LOAD" -n "$INAME" -d "$BUILD/u-boot.bin" "$OUT/$IMAGE" >/dev/null
sha256sum "$OUT/$IMAGE" | tee "$OUT/SHA256SUMS"
echo "image: $OUT/$IMAGE"

if [ "$RELEASE" = "--release" ]; then
    STAMP=$(date +%Y%m%d)
    REL="$ZXT_FIRMWARE/${MODEL}-${INAME}-${STAMP}"
    mkdir -p "$REL"
    cp "$OUT/$IMAGE" "$OUT/SHA256SUMS" "$REL/"
    echo "released: $REL"
fi
