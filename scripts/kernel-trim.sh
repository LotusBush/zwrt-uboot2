#!/bin/bash
# Kernel trim for zwrt-uboot minimal recovery image.
# Disable only self-contained feature blocks at TOP-LEVEL symbols.
# Keeps netfilter core, NAND/MTD, serial, UBI, squashfs, ARM64, OF.
set -eu
SYS=/home/work/zx21973x/Project/uboot/zwrt-uboot/system
C="$SYS/target/linux/zte/zx279133/config-7.3"
BAK="$SYS/target/linux/zte/zx279133/config-7.3.full.bak"
[ -f "$C" ] || { echo "no config-7.3"; exit 1; }
[ -f "$BAK" ] || cp "$C" "$BAK"
python3 - "$C" <<'PY'
import sys
p=sys.argv[1]
dis=set("""BPF BPF_SYSCALL BPF_JIT CGROUP_BPF KVM KVM_COMMON VIRTUALIZATION
WLAN CFG80211 MAC80211 DRM DRM_KMS_HELPER DRM_FBDEV_EMULATION DRM_PANEL DRM_BRIDGE
JFFS2_FS SCSI SCSI_MOD SCSI_LOWLEVEL BT BT_BLUETOOTH NFC IEEE802154 SUNRPC NFS_FS
NFS_V4 CIFS XFS_FS BTRFS_FS FUSE_FS OVERLAY_FS MEDIA_SUPPORT SOUND SND HWMON
THERMAL CPU_FREQ CPU_IDLE CRYPTO_DEV_BTTL WIREGUARD""".split())
keep=('MTD','NAND','UBI','UBIFS','SQUASHFS','SERIAL','NET','PHY','MDIO','OF_','ARM64','ZTE','NETFILTER','NFT','BRIDGE','IPV4','IPV6','BINFMT','BLOCK','EXT4','PROC','SYSFS')
lines=open(p).read().splitlines(); out=[]; changed=0
for l in lines:
    if l.startswith('CONFIG_') and l.endswith('=y'):
        name=l[7:-2]
        if name in dis and not any(name.startswith(k) for k in keep):
            out.append('# CONFIG_%s is not set'%name); changed+=1; continue
    out.append(l)
open(p,'w').write('\n'.join(out)+'\n')
print('disabled %d kernel symbols'%changed)
PY
echo "=== 必保项复查 ==="
for s in MTD_NAND_DENALI MTD_NAND_DENALI_DT SQUASHFS UBI UBIFS SERIAL_8250 NET_CORE ARM64 OF NFTABLES BRIDGE; do
  grep -q "^CONFIG_$s=y$" "$C" && echo "  OK  $s" || echo "  !!! $s MISSING"
done
