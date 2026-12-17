# zwrt-uboot 极简镜像构建与打包

## 目录职责
- `system/`  — 从 ZWRT 基石复制的独立 OpenWrt 构建树（本地工作树，不进 git，可 `scripts/rebuild.sh` 重建）
- `software/rootfs/` — 软件层源码（TTL 菜单 / web / CGI），进 git
- `scripts/rebuild.sh` — 一键重建极简构建树并编译
- `scripts/kernel-trim.sh` — 裁剪内核 config-7.3（关 BPF/KVM/WLAN/JFFS2 等，保 NAND/NET/串口）

## 一键重建
```
bash /home/work/zx21973x/Project/uboot/zwrt-uboot/scripts/rebuild.sh
```
产物：`system/bin/targets/zte/zx279133/immortalwrt-zte-zx279133-star_sg350h-initramfs.itb`

## 关键约束（血泪教训）
1. 绝不在 `ZWRT-mainline`（固件编译分支）里裁剪；它在独立 `system/` 树做。
2. luci/passwall 必须从 `*_PACKAGES` 源头剥掉后 `make defconfig`；改 `.config` 无效。
3. 剥掉 PON 依赖块后必须显式补 `CONFIG_PACKAGE_kmod-zte-direct-ge=y`（内部 GE 唯一 LAN 驱动）。
4. zx-uboot package 绝不覆盖 `/etc/inittab`（与 base-files 冲突），用 `/etc/profile.d/99-zxmenu.sh`。
5. 分区定位一律按名字从 `/proc/mtd` 查 mtdN，不硬编码（原厂 15 分区 / ZWRT 布局编号不同）。
6. 下载源：把 `https://ftp.gnu.org/gnu` 放 `scripts/projectsmirrors.json` 的 @GNU 首位，否则卡死国内镜像。

## 打包 kernel0 镜像（套 zxboot 480B 厂商头）
```
M=system/target/linux/zte/mkfw/zte-onu-mkfw.py
ITB=system/bin/targets/zte/zx279133/immortalwrt-zte-zx279133-star_sg350h-initramfs.itb
python3 $M "$ITB" OUT.bin --dummy-rootfs --slot-size 0x2000000 \
  -v V0.1-zxuboot -p "STAR SG350H zx-uboot recovery"
```
校验：`xxd -l 16 OUT.bin` = `99999999 44444444 55555555 aaaaaaaa`；`xxd -s 0x1e0 -l 8` = `d00dfeed`。

## 发布
目录：`/home/work/firmware/zx27913x/uboot/<北京时间>/`；nginx 8090 root=`/home/work/firmware`，
HTTP 路径 `http://10.16.1.10:8090/zx27913x/uboot/<北京时间>/<file>`。

## kexec 跳转 ZWRT（do_boot）
- 极简系统像 uboot 一样加载 kernel1 的 ZWRT FIT：`kexec -l <FIT>` + `kexec -e`。
- seed 必须同时有 `CONFIG_KERNEL_KEXEC=y` 和 `CONFIG_PACKAGE_kexec-tools=y`；只写后者会因
  `PACKAGE_kexec-tools depends on KERNEL_KEXEC` 被静默丢弃（defconfig 后 grep 确认为准）。
- ZWRT FIT config 无 bootargs，但 ZWRT 内核 `CONFIG_CMDLINE_FORCE=y` 强制用内置 cmdline +
  FIT 带 initrd-1 挂 UBI rootfs，所以 kexec -l 不需 --command-line。
- kernel1 FIT 从 +0x1e0 起（480B 厂商头），`dd bs=480 skip=1` 剥头后 kexec。
