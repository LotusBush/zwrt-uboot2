# zwrt-uboot2 架构（2026-12-19 定稿）

## 定位

原厂 U-Boot（mtd1 boot）加密封闭、不可改；本项目的 **zwrt-uboot2** 是设备上的第二个 U-Boot：
裸机 U-Boot 2026.07 框架 + ZWRT 驱动源码移植，负责引导 ZWRT 与 Web 恢复/刷机。

## 来源与致谢

- HTTP 框架与 Web 界面取自 [lyq1996/rtl9617c-uboot](https://github.com/lyq1996/rtl9617c-uboot)：
  lwIP httpd / httpd-dhcp、Web failsafe（恢复页）框架、`page.html` 以及 session/recovery/storage 等 Web 恢复刷机结构均基于该项目，
  本项目按 SG350H 的 SoC 驱动、分区布局与刷机语义做了适配与改写。
- SG350H 硬件驱动（pl011 串口、GPIO/pinctrl、Denali NAND、MDIO、NPPT 网络）按 ZWRT 内核驱动源码（patches-7.3）移植。
- 启动菜单、sysupgrade 校验/写入、UBI、布局等为本项目自写。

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
- 引导只认固定偏移：kernel1 = 0x2200000（ZWRT 布局 DTS 一致），不依赖分区表。
- sysupgrade 先完整校验再擦写；kernel/root 按擦除块补齐 0xff。
- 写 loader 仅 mt3 前 2 MiB（0x200000..0x400000），UBI（0x400000 起）不碰。
- 面板灯：9 个（power/pon/los/4×LAN/usb1/usb2），跨 4 个 GPIO bank；
  复位进 Web 时全闪 5 秒，闪完恢复原 pinmux 并只清方向位（交还硬件）。

## 设计沿革（为什么不是"精简 Linux 当 U-Boot"）

最初设想（原架构图）：`zx-uboot = 软件层（删 luci、ttl 菜单、tftp/web/dhcp 等 u-boot 必备软件） + 底层系统（ZWRT Linux 极致精简）`。
实际开发验证：**这套套用不了**——每个设备的分区架构不一样、web 逻辑也不一样，Linux 精简路线把一套
板级/分区/Web 实现硬塞进另一个设备不可行。

定稿改为：**U-Boot 2026.07 裸机框架 + 按 ZWRT 内核驱动源码逐模块移植**（串口/GPIO/pinctrl/NAND/MDIO/NPPT 网络/PSCI），
软件层自己写（boot_menu / failsafe web / sysupgrade / recovery / layout / led）。
每台设备都需要"底层到应用量身定制"：后续 G7615 等设备要全部重新适配（分区、Web 流程、驱动参数各写各的），
不能直接复用 SG350H 的板级文件。

## 多机型

G7615 等后续机型的目录组织与隔离规则见 [MODELS.md](MODELS.md)；G7615 开发记录见 [G7615.md](G7615.md)。
