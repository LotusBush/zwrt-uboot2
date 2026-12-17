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

## 启动逻辑（web 框架版，非最终版）
布局（用户定稿）：mtd1 boot(不动) / mtd2 parameter / mtd3 kernel0=精简系统 / ubi / mtd6 kernel1=ZWRT FIT / mtd7 others BootImageNum=0 / mtd14。
- `30_zx_boot_gate`（preinit，自包含不依赖 hook 顺序）：系统加载完 5 秒倒计时；
  RESET（gpio0.0 低有效，gpio sysfs）按住 2 秒 → 起 uhttpd(192.168.1.1:80)，系统继续完整启动，web 常驻。
- 未按 → 找 kernel1 → `dd bs=480 skip=1` 剥厂商头 → `kexec -l`/`kexec -e`（kexec 即 Linux 下的 bootm）。
- 全程带 `ZX-UBOOT:` trace；kexec 失败/kernel1 缺失 → 兜底起 web，boot 继续。
- 不切槽、不改 BootImageNum、不碰 bootcmd。
- 覆盖源：`package-src/base-files-overrides/lib/preinit/{30_zx_boot_gate,99_10_failsafe_login}`。

## 启动门日志判读
- `boot gate: kernel1 mtd dev = mtdX` — 找到/没找到 kernel1
- `FIT extracted from +480: N B` — FIT 提取大小
- `kexec -l ...` / `jumping to ZWRT kernel` — 实际跳转
- `gpiochip present: ... (base ...)` — gpio0 export 失败时打印真实基址

## web 刷机页面
- `http://192.168.1.1/`：设备信息、分区表、固件上传（带进度）、选目标分区、重启。
- CGI（JSON）：info / upload(校验 ZTE 480B 头) / flash(mtd erase + nandwrite, fail-closed) / reboot。
- 菜单（zxmenu / profile.d hook）已全部删除。

## 当前发布（框架版）
- `/home/work/firmware/zx27913x/uboot/2026-12-17-20-04-43/zxuboot-sg350h-kernel0.bin`
- 14028800B，SHA256 `b8b27bf23c261ed5a42eed65b1d53f65ac42649ea3b261428fe11d6e7106ac9e`
