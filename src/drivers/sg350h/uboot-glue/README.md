# SG350H 板级/驱动叠加层（zwrt-uboot2）

本目录是叠加到 **U-Boot 2026.07** 源码树（`micro/u-boot/`）的板级与驱动文件，路径与 U-Boot 树一一对应，逐文件拷贝覆盖/新增即可。

## 内容

- `arch/arm/dts/zx279133-star-sg350h.dts`：SG350H 设备树（分区、LED、网口、NAND）
- `arch/arm/mach-zx279133/`、`board/star/sg350h/`：SoC 初始化、PSCI、PPU 镜像、启动菜单（`boot_menu.c`）
- `board/star/sg350h/failsafe/`：Web failsafe / 恢复与刷机（service、recovery、sysupgrade、storage、session、layout、backup、desc、led、zx_shim、page.html）
- `drivers/mtd/nand/raw/denali*.{c,h}`：Denali NAND（PIO，逐字节 INDEX_ADDR 读）
- `drivers/net/zx279133/`：NPPT 数据通路网络驱动（ge/idm/idm-ring/nppt/route/smac/se/tm/mcode/mdio）
- `drivers/gpio/gpio-zx279133.c`、`drivers/serial/serial_zx279133.c`
- `configs/sg350h_ram_defconfig`、`include/configs/sg350h*.h`

## 来源与致谢

- 底座：U-Boot 2026.07。
- HTTP 框架与 Web 界面（lwIP httpd / httpd-dhcp、failsafe 服务的整体框架与 `page.html`、session/recovery/storage 等 Web 恢复刷机结构）
  取自 [lyq1996/rtl9617c-uboot](https://github.com/lyq1996/rtl9617c-uboot)，
  在其基础上按 SG350H 的 SoC、分区布局与刷机流程做了适配与改写。
- SG350H 驱动部分按 ZWRT 内核驱动源码（patches-7.3）移植；分区/刷机/sysupgrade 逻辑为本项目自写。
