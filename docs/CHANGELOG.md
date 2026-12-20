# Changelog

## v1.0 — 2026-12-19

首个公开版本（原厂 U-Boot → zwrt-uboot2 全链路打通）。

- 裸机 U-Boot 2026.07 框架 + ZWRT 驱动源码移植（SG350H / ZX279133）
- 启动菜单：Boot system / Web recovery / Command line / Reboot
- Web recovery（HTTP+DHCP）：sysupgrade（zwrt）、U-Boot loader 上传、备份、UBI 重建
- sysupgrade 先校验后擦写；kernel1（0x2200000）+ UBI root（rootfs/rootfs_data）
- U-Boot 自身更新：只写 loader 分区（mt3 前 2 MiB）
- 复位键 2 秒进入 Web recovery；9 个面板灯闪 5 秒提示，闪完交还硬件
- 网络：lan2/lan3/lan4 内部 GE（NPPT）、lwIP httpd/DHCP/TFTP
- Reboot/reset：U-Boot 自身运行在 EL3 无法用 PSCI sysreset，改为直接走 WDT0 硬件复位（使能 WDT0 时钟、topcrm_wdt bit4 复位输出、watchdog 计数）
- Web「启动系统」：补上 `rtk_boot` 命令（调用 kernel1 FIT 引导），修复点击后报 `starting the system failed`
- 提供两种镜像：内存版（RAM 运行）、写入版（loader slot）
- 启动失败（无系统 / 首次在原厂固件刷入后尚无 ZWRT 系统 / FIT 读取或 bootm 失败）直接进入 Web recovery，不用按键
- 闪存管理「整片恢复」：只跳过前 2 MiB（mtd1 boot 原厂 U-Boot），其余 254 MiB 按真实物理偏移写回
  （修复旧版跳过 6 MiB 导致 0x200000 处旧 loader 残留、恢复后仍是旧 U-Boot 的问题）
- 新增免拆机刷入流程：原厂固件下使用配套工具 `zx27913x-uboot2-tools` v1.0.0（Web 备份 + 写入 `sg350h_loader_slot.bin`），见 docs/FIRST-FLASH.md

## 来源与致谢

- HTTP 框架与 Web 界面取自 [lyq1996/rtl9617c-uboot](https://github.com/lyq1996/rtl9617c-uboot)（lwIP httpd / httpd-dhcp、failsafe 恢复页框架、`page.html`），按 SG350H 适配改写。

已知限制：

- **ZWRT 官方编译版固件不兼容**：其 DTS 把 `0x200000` 起 32 MiB 划给 `ubiconcat0`（UBI），刷入后启动会覆写 loader 区（我们的 U-Boot）；必须使用修改 DTS 后自编译的 ZWRT 固件（详见 README / docs/BOOT-CHAIN.md）

- 仅支持 SG350H（ZX279133）
- lan1 外挂 2.5G PHY 不在 U-Boot 中使用（其 LED 亦不参与）
- NAND indexed PIO 逐字节读，FIT 读回约 6-7 秒
