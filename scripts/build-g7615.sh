#!/bin/bash
# DEPRECATED 2026-12-21: use scripts/build.sh g7615 (has registration-line guard
# and is covered by scripts/build-all.sh regression). Kept for reference only.
set -e
export PATH=/home/work/zx21973x/Project/openwrt/ZWRT-mainline/staging_dir/host/bin:/home/work/zx21973x/Project/openwrt/ZWRT-mainline/staging_dir/toolchain-aarch64_cortex-a53_gcc-14.3.0_musl/bin:$PATH
unset CC
export CROSS_COMPILE=aarch64-openwrt-linux-
export ARCH=arm
repo=/home/work/zx21973x/Project/uboot/zx27913x-uboot2
src="$repo/src/drivers/g7615/uboot-glue"
cd "$repo/micro/u-boot" || exit 1
# Sync only G7615-owned overlay files. Shared registrations are already
# applied to this U-Boot checkout and are intentionally not re-patched.
python3 - "$src" <<'SYNC'
from pathlib import Path
import shutil, sys
source = Path(sys.argv[1])
target = Path.cwd()
for path in source.rglob('*'):
    if not path.is_file() or path.name == 'shared-edits.patch':
        continue
    rel = path.relative_to(source)
    dest = target / rel
    if not dest.exists() or path.read_bytes() != dest.read_bytes():
        dest.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(path, dest)
SYNC
[ "$?" -eq 0 ] || exit 1
make g7615_ram_defconfig O=/home/work/zx21973x/temp/micro-build-g7615 > /home/work/zx21973x/temp/g7615-defconfig.log 2>&1 || { echo DEFCONFIG_FAIL; tail -20 /home/work/zx21973x/temp/g7615-defconfig.log; exit 1; }
make olddefconfig O=/home/work/zx21973x/temp/micro-build-g7615 >> /home/work/zx21973x/temp/g7615-defconfig.log 2>&1 || exit 1
make -j50 G7615_PPU_FILE=/home/work/zx21973x/Project/openwrt/ZWRT/package/firmware/zte/flies/zx279133-npu.bin O=/home/work/zx21973x/temp/micro-build-g7615 > /home/work/zx21973x/temp/g7615-build.log 2>&1
echo "EXIT=$?" | tee -a /home/work/zx21973x/temp/g7615-build.log
