# SG350H U-Boot glue（归档自 micro/u-boot）

- 底座：U-Boot 2026（rtl9617c-uboot 树），`micro/u-boot` 为构建树（gitignore）
- 编译：`CROSS_COMPILE=aarch64-openwrt-linux- ARCH=arm`，工具链 = `system/staging_dir/toolchain-aarch64_cortex-a53_gcc-14.3.0_musl`，host 工具 = `system/staging_dir/host/bin`（bison/flex）
- 产物：`u-boot.bin` 268,664 B（含 GPIO 驱动）
- 驱动状态：
  - serial_zx279133.c（pl011 变体：DR@0x04/FR@0x14）— 可用
  - gpio-zx279133.c（DM_GPIO，5 bank 16-bit：DIR 0x00, DATA 0x14, SET 0x18, CLEAR 0x1c）— 已编入
  - NAND denali — 待写（参考 ZWRT patch 262）
  - 网络 NPPT/direct-ge — 待写（参考 ZWRT patch 405 + 320/330）
