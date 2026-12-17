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
极简系统就是 kernel0 的 initramfs，走内核原生标准 boot，`不用 kexec`：
- preinit 阶段（`30_failsafe_wait`）5 秒倒计时，每秒采一次 RESET 键（gpio0.0，低有效）。
- 5 秒内连续按住 RESET 2 秒 → 置 `FAILSAFE=true`，停在 preinit；
  `98_zx_recovery_web` 钩子在 192.168.1.1:80 起 uhttpd，加载 web 刷机页。
- 未按 → FAILSAFE 不成立，preinit 继续走 `80_mount_root` 挂载 UBI 的 rootfs 卷，
  switch_root 进 ZWRT（日志特征：`ubiblock0_0 (rootfs) set to be root filesystem`）。

## web 刷机页面
- 入口：`http://192.168.1.1/`（仅复位键进入的 recovery 模式可见）。
- 页面 `files/www/index.html`：设备信息、分区表、固件上传（带进度）、目标分区选择、重启。
- CGI `files/www/cgi-bin/recovery`（JSON）：`info` / `upload`（校验 ZTE 480B 头 magic）
  / `flash`（mtd erase + nandwrite，写入前二次校验头，fail-closed）/ `reboot`。
- 菜单（zxmenu / profile.d hook）已全部删除。

## 当前发布（框架版）
- 目录 `/home/work/firmware/zx27913x/uboot/2026-12-17-19-42-22/`
- `zxuboot-sg350h-kernel0.bin` 14028800B，SHA256 `5fe05439cd49f238037e5968999b8e26e00ba280e718152ee870b9182ee267ca`
