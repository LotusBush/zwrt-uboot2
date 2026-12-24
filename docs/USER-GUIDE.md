# 使用手册（G7615 新框架 loader）

## 启动与进入

1. 原厂 U-Boot（或它的 env `bootcmd`）把 NAND `0x320000` 的 loader 加载并 `bootm` 起来。
   调试时可临时用 TFTP 内存启动（不刷 NAND）：
   ```
   tftp 0x88000000 g7615_loader.uImage
   bootm 0x88000000
   ```
2. loader 启动后写 env 模板（保活），显示 5 秒倒计时菜单：
   ```
     G7615 CT Boot Menu
     ========================================
     > [0] Boot system
       [1] Web recovery   (HTTP upload)
       [2] Command line   (U-Boot shell)
       [3] Reboot
     ========================================
     Booting system in 5 s  (press any key to stop)
     Hold RESET 2s for Web recovery
   ```
3. 操作：
   - 5 秒内不操作 → 自动引导 `[0]`（FIT@`0x7700000`）。
   - 按任意键 → 停止倒计时，方向键移动，ENTER 或数字 0-3 选择。
   - **倒计时中按住机身后 RESET 键 2 秒** → 直接进入 Web 恢复模式。
   - `[0]` 时若 `0x7700000` 无有效 FIT，会自动进入 Web 恢复模式。

## Web 恢复模式

- 网线接任一个 LAN 口，浏览器打开 **http://192.168.0.1/**（本机需在同一网段，静态 IP 即可）。
- 进入时面板 12 颗 LED 全员闪烁 5 秒，随后仅电源灯常亮、其余熄灭。
- 机型显示：`G7615 CT`（按 OEM kernel 信息自动识别 CT/CMCC/HX5）。
- 页面功能（原 page.html + protocol 3 API）：
  - **更新 U-Boot**：把 loader（`loader.uImage`）写入 loader 槽 `0x320000`（整槽擦除，
    最多 1920KB）并重写 `0x280000` 明文 env 模板；只动这两处，原厂系统/校准不动。
  - **刷写固件**：上传 ZWRT sysupgrade `.bin`（tar 内 kernel+root）→ 动态读固件 DTB 的
    `kernel`/`linux,ubi` 分区写入并重建 UBI（rootfs + rootfs_data）；写前经 DTB
    `read-only` 门控 + 保守硬边界 `0x7700000..0xff00000`。
  - **UBI 管理**：显示卷（名称/已用/容量/动态或静态）、附加、重建（整区擦除重格式化）。
    UBI 区域按当前固件 DTB 的 `linux,ubi` 分区动态确定（保守布局 = `0x7f00000` 128M）。
  - **备份/还原**：MTD 或 UBI 卷备份；MTD 还原按分区写。
  - **整片恢复**：上传原厂 256MiB 全量备份，只回写 DTB 可写分区（kernel+ubi），只读分区整块跳过。
  - **启动与重启**：启动系统 / 重启 / 返回串口（退出 Web 回菜单）。

## 刷入 loader 到 NAND（首次/升级）

三种方式任选其一：

1. **原厂 Linux 下用 `zx27913x-uboot2-tools`（推荐）**：Web 页上传 `g7615_loader.uImage`（或 Windows 一键助手，
   自动识别 `g7615v1`）。工具写 others 槽 `0x320000`（`others` 内 offset 0x20000，1.9 MiB）并整块写
   `0x280000` 的 128 KiB env 模板，逐块读回校验。原厂 4.19 内核上 `/dev/mtdblockN` 写会 EPERM，
   工具会自动走 `/dev/mtdN` 字符节点写并用字符节点读回（细节见 tools 仓库 `docs/MODELS.md`）。
2. **loader Web 恢复模式** →「更新 U-Boot」上传 `g7615_loader.uImage`（只写 0x320000 + 0x280000）。
3. **原厂 U-Boot 控制台**（TTL）：
   `tftp 0x88000000 g7615_loader.uImage` / `nand erase 0x320000 0x1e0000` /
   `nand write 0x88000000 0x320000 0xaa800` / 重启。

写入后原厂 env 的 `bootcmd` 指向本 loader（`mw.l 0x8c000000 0; nand read 0x8e000000 0x320000 0xaa800; bootm 0x8e000000; ...; run bootcmd_orig`）；重启即进菜单。

## 红线（不得绕过）

- 只有 `kernel@0x7700000`(8M) 与 `ubi@0x7f00000`(128M) 可写（另有 loader 槽 + env 块）。
  其余分区（u-boot/others/parameter tags/wlan/usercfg/preplugin/oem_kernel1/2/bbt_reserved）
  一律只读，保证 env 覆写失败或断电时原厂系统仍能免拆机回退。详见 FLASH_GATE.md。


## SKD848（ZX279131，env 引导模式，已实机验证 2026-12-24）

- 镜像：`skd848_loader_env.bin`（legacy uImage，Image Name `SKD848 loader`，当前 104140 B）。
- 写入位置：others（mtd7）+0x100000 = 物理 `0x4300000`，1 MiB 槽；env 在 mtd1+0x180000（单块 128 KiB）。
- 原厂 U-Boot 命令：`nand erase 0x4300000 0x100000` / `nand write 0x88000000 0x4300000 0x100000`；
  env 改 `bootcmd=nand read 0x88000000 0x4300000 0x100000; bootm 0x88000000`。
- RAM 测试（不改 NAND）：原厂 U-Boot `setenv serverip 192.168.1.100; tftpboot 0x93000000 skd848_loader_env.bin` → `bootm 0x93000000`（命令名 `tftpboot`）。
- Web 恢复入口 http://192.168.0.1/（同 SG350H 页面）；`[0] Boot system` 引导 kernel1 0x2200000 FIT。
