#!/bin/bash
# Reproduce the zx-uboot minimal kernel0 image from ZWRT base.
# Run on the ubuntu-make node. See docs/BUILD.md.
set -eu
ROOT=/home/work/zx21973x
BASE="$ROOT/Project/openwrt/ZWRT"
SYS="$ROOT/Project/uboot/zwrt-uboot/system"
FEEDSRC="$ROOT/Project/openwrt/ZWRT-mainline/feeds"

echo "[1/6] create independent build tree from ZWRT base"
mkdir -p "$SYS"
if [ ! -f "$SYS/Makefile" ]; then
  (cd "$BASE" && tar --exclude=.git --exclude=dl --exclude=staging_dir --exclude=build_dir -cf - .) | (cd "$SYS" && tar -xf -)
fi
[ -d "$FEEDSRC" ] && { rm -rf "$SYS/feeds"; cp -a "$FEEDSRC" "$SYS/feeds"; }

echo "[2/6] apply default-package strips (regenerate defconfig, NOT .config edits)"
cd "$SYS"
# generic tweak: filter luci/passwall at point of consumption
python3 - <<'PY'
p='include/target.mk'; s=open(p).read(); m='DEFAULT_PACKAGES += $(DEFAULT_PACKAGES.tweak)'
if 'filter luci%' not in s:
    s=s.replace(m,'DEFAULT_PACKAGES.tweak := $(filter-out $(filter luci% passwall% default-settings%,$(DEFAULT_PACKAGES.tweak)),$(DEFAULT_PACKAGES.tweak))\n'+m,1)
    open(p,'w').write(s)
PY
# subtarget minimal defaults
python3 - <<'PY'
p='target/linux/zte/zx279133/target.mk'; s=open(p).read()
a=s.index('DEFAULT_PACKAGES +='); b=s.index('\ndefine Target/Description')
s=s[:a]+'# Minimal defaults for zx-uboot: basic network + flash only.\nDEFAULT_PACKAGES += \\\n\tkmod-nft-core \\\n\tkmod-nft-bridge \\\n\tip-bridge \\\n\tethtool\n'+s[b:]
open(p,'w').write(s)
PY
# device common packages: strip PON/luci/VPN block
python3 - <<'PY'
p='target/linux/zte/image/pon-onus.mk'; s=open(p).read(); L=s.split('\n')
i=next(k for k,l in enumerate(L) if l.startswith('ZTE_ONU_COMMON_PACKAGES :='))
j=i
while j<len(L) and L[j].rstrip().endswith('\\'): j+=1
L[i:j+1]=['ZTE_ONU_COMMON_PACKAGES := \\','\tkmod-nft-core kmod-nft-bridge \\','\tip-bridge ethtool']
open(p,'w').write('\n'.join(L))
PY
# reachable GNU mirror first
python3 - <<'PY'
import json
p='scripts/projectsmirrors.json'; d=json.load(open(p)); g=d['@GNU']
pre=['https://ftp.gnu.org/gnu','https://ftpmirror.gnu.org']
d['@GNU']=[x for x in pre if x in g]+[x for x in g if x not in pre]
open(p,'w').write(json.dumps(d,indent='\t')+'\n')
PY

echo "[3/6] seed minimal config (SG350H + GE + flash + web + zx-uboot)"
cat > .config <<'SEED'
CONFIG_TARGET_zte=y
CONFIG_TARGET_zx279133=y
CONFIG_TARGET_zte_zx279133_DEVICE_star_sg350h=y
CONFIG_TARGET_DEVICE_zte_zx279133_DEVICE_star_sg350h=y
CONFIG_TARGET_ROOTFS_INITRAMFS=y
CONFIG_TARGET_INITRAMFS_COMPRESSION_GZIP=y
CONFIG_PACKAGE_zx-uboot=y
CONFIG_PACKAGE_busybox=y
CONFIG_PACKAGE_mtd=y
CONFIG_PACKAGE_nand-utils=y
CONFIG_PACKAGE_ubi-utils=y
CONFIG_PACKAGE_uhttpd=y
CONFIG_PACKAGE_dnsmasq=y
CONFIG_PACKAGE_dropbear=y
CONFIG_PACKAGE_kmod-zte-direct-ge=y
CONFIG_KERNEL_KEXEC=y
CONFIG_PACKAGE_kexec-tools=y
SEED
rm -rf tmp
make defconfig > /home/work/zx21973x/temp/rebuild-defconfig.log 2>&1
# verify
[ "$(grep -c '^CONFIG_PACKAGE_luci.*=y$' .config)" = 0 ] || { echo 'FAIL: luci=y'; exit 1; }
[ "$(grep -c '^CONFIG_PACKAGE_zx-uboot=y$' .config)" = 1 ] || { echo 'FAIL: zx-uboot'; exit 1; }
[ "$(grep -c '^CONFIG_PACKAGE_kmod-zte-direct-ge=y$' .config)" = 1 ] || { echo 'FAIL: GE driver'; exit 1; }

# restore package definition into build tree (source of truth: package-src/)
mkdir -p "$SYS/package/zx-uboot/files/www/cgi-bin"
cp "$ROOT/Project/uboot/zwrt-uboot/package-src/zx-uboot/Makefile" "$SYS/package/zx-uboot/Makefile"
cp "$ROOT/Project/uboot/zwrt-uboot/package-src/zx-uboot/files/www/index.html" "$SYS/package/zx-uboot/files/www/index.html"
cp "$ROOT/Project/uboot/zwrt-uboot/package-src/zx-uboot/files/www/cgi-bin/recovery" "$SYS/package/zx-uboot/files/www/cgi-bin/recovery"
chmod +x "$SYS/package/zx-uboot/files/www/cgi-bin/recovery"

# preinit overrides (source of truth: package-src/base-files-overrides/)
for f in 30_failsafe_wait 79_zx_boot_zwrt 98_zx_recovery_web 99_10_failsafe_login; do
  cp "$ROOT/Project/uboot/zwrt-uboot/package-src/base-files-overrides/lib/preinit/$f" "$SYS/package/base-files/files/lib/preinit/$f"
done

echo "[4/6] archive package files -> software/rootfs (source of truth is package/zx-uboot/files)"
SW="$ROOT/Project/uboot/zwrt-uboot/software/rootfs"
mkdir -p "$SW/www/cgi-bin"
cp "$SYS/package/zx-uboot/files/www/index.html" "$SW/www/index.html"
cp "$SYS/package/zx-uboot/files/www/cgi-bin/recovery" "$SW/www/cgi-bin/recovery"
rm -f "$SW/sbin/zxmenu" "$SW/etc/profile.d/99-zxmenu.sh"

echo "[5/6] full build"
make -j50

echo "[6/6] done - image in bin/targets/zte/zx279133/"
ls -lh bin/targets/zte/zx279133/*initramfs.itb
