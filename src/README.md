# zwrt-uboot2 源码叠加层

裸机 U-Boot 2026.07 框架 + ZWRT 驱动源码移植；目标镜像 ≤ 2 MiB。

## 结构

- `src/drivers/sg350h/uboot-glue/`：叠加到 U-Boot 源码树的全部板级/驱动/软件文件（逐路径拷贝入 `micro/u-boot/`）
  - `arch/arm/` SoC 与 DTS
  - `board/star/sg350h/` 启动菜单、PPU
  - `board/star/sg350h/failsafe/` Web failsafe / 恢复 / sysupgrade / UBI / LED
  - `drivers/{net/zx279133,mtd/nand/raw,gpio,serial}/` 硬件驱动
- `micro/u-boot/`：完整 U-Boot 2026.07 源码树（gitignore，本地构建用）
- 每台设备（后续 G7615 等）分区与 Web 流程均不同，需按设备重新适配（底层到应用）。

## 来源与致谢

- HTTP 框架与 Web 界面取自 [lyq1996/rtl9617c-uboot](https://github.com/lyq1996/rtl9617c-uboot)（lwIP httpd/httpd-dhcp、failsafe 恢复页与 session/recovery/storage 框架、page.html），
  按 SG350H 的 SoC、分区与刷机流程适配改写。
- NAND/网口/串口/GPIO 驱动按 ZWRT 内核驱动源码（patches-7.3）移植。
- U-Boot 2026.07 上游。
