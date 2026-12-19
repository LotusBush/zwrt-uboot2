# zwrt-uboot2 架构（2026-12-19 定稿）

## 定位

原厂 U-Boot（mtd1 boot）加密封闭、不可改；本项目的 **zwrt-uboot2** 是设备上的第二个 U-Boot：
裸机 U-Boot 2026.07 框架 + ZWRT 驱动源码移植，负责引导 ZWRT 与 Web 恢复/刷机。

## 底座与移植

- 上游 U-Boot 2026.07；`src/drivers/sg350h/uboot-glue/` 是要叠加的文件（板级、驱动、配置）。
- 驱动层按 ZWRT 内核 patch 源码移植（不是从零反编译）：

| 模块 | 来源 | 文件 |
|---|---|---|
| 串口 | patch 220 pl011 | drivers/serial/ |
| GPIO | patch 120（5 bank，16 位） | drivers/gpio/gpio-zx279133.c |
| pinctrl | patch 110（mux 表 + gpio-ranges） | board/star/sg350h/failsafe/zx_shim.c |
| NAND | patch 262 Denali / PIO + 自动 ECC | drivers/mtd/nand/raw/denali*.c |
| MDIO | patch 260 zx279051 PHY | drivers/net/zx279133/mdio.c |
| 网络 | patch 330/340/350/360 等 NPPT 数据通路 | drivers/net/zx279133/*（ge/idm/nppt/route/smac/…） |
| PSCI | ARMv8 PSCI | arch/arm/lib/psci-dt.c |

## 软件层（board/star/sg350h/）

- `boot_menu.c` — 启动菜单（5s 倒计时、RESET 检测、Boot system / Web recovery / Command line / Reboot）
- `failsafe/` — Web 恢复与刷机：

| 文件 | 职责 |
|---|---|
| `service.c` | httpd app 回调 + job + API |
| `recovery.c` | 写 loader（`rtk_install_boot`）、UBI attach |
| `sysupgrade.c` | 解析 ZWRT tar；校验前置；kernel→kernel1、root→ubi:rootfs |
| `storage.c` / `session.c` | 上传会话、MTD 写入（逐擦除块） |
| `backup.c` | 全量备份（跳过 boot/loader） |
| `layout.c` | 分区/卷名布局 |
| `page.html` | Web 页面 |
| `led.c` / `desc.c` | 面板灯状态机、复位键 |
| `zx_shim.c` | ZX 平台 GPIO/pinctrl/PINMUX 适配（单 pin 驱动，跨 bank） |

- 网络栈：U-Boot lwIP（httpd + dhcp server）+ `net/lwip/httpd.c`

## 关键设计点

- 镜像 ≤ 2 MiB：裸机 u-boot，非 Linux。
- 引导只认固定偏移：kernel1 = 原厂 mtd6（0x3200000），不依赖分区表。
- sysupgrade 先完整校验再擦写；kernel/root 按擦除块补齐 0xff。
- 写 loader 仅 mt3 前 2 MiB（0x200000..0x400000），UBI（0x400000 起）不碰。
- 面板灯：9 个（power/pon/los/4×LAN/usb1/usb2），跨 4 个 GPIO bank；
  复位进 Web 时全闪 5 秒，闪完恢复原 pinmux 并只清方向位（交还硬件）。
