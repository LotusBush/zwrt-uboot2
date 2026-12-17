# zx-uboot 微系统（裸机 u-boot 框架，目标镜像 ≤ 2MB）

## 架构（用户定稿 2026-12-17）
- **软件层 `software/`**：u-boot 通用命令/网络协议 + web 界面（lwIP httpd）+ tftp/dhcp + 分区/刷机/恢复。
  参考标准第三方 u-boot：`rtl9617c-uboot`（U-Boot 2026 + `board/realtek/failsafe` web failsafe：page.html/service.c/session.c/recovery.c/storage.c/backup.c/fip.c + `net/lwip/{httpd.c,httpd-dhcp.c,tftp.c,dhcp.c}`）与 `an758x uboot`（`board/airoha/an7581`）。
- **驱动层 `drivers/<设备>/`**：每设备独立体系（sg350h / f7005m3 / g7615），按 ZWRT 驱动源码重写（裸机，不移植 Linux 内核）。
- 不是 Linux：arm64 Linux 内核 gzip 就 7MB+，压不进 2MB；u-boot 裸机固件通常 200–500KB。

## 底座
- 采用 U-Boot 2026 系（rtl9617c-uboot 同款）作为软件层底座：自带 lwIP raw httpd + failsafe 恢复页框架；
- 驱动层从零写 SG350H（ZX279133）：pl011 串口 → 时钟/GPIO/pinctrl → denali NAND → NPPT/direct-ge 网络（lan2/3/4）。

## 大小预算
- 发布前校验 `u-boot.bin` ≤ 2MB（strip、关闭未用命令/驱动、单板 defconfig）。
