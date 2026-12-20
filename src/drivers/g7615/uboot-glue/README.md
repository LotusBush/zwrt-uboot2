# G7615 (ZX279132) — zwrt-uboot2 overlay

与 `micro/u-boot/`（U-Boot 2026.07 源码树）路径一一对应的整机叠加层：逐文件拷贝/新增即可。
SG350H 的文件保持原样，本目录只含 G7615 自己的文件。

## 内容

- `board/zte/g7615/`：G7615 板级与整套框架（从 SG350H 复制后按 G7615 改）
  - `g7615.c`（board init / ft_board_setup / 内存布局）、`boot_menu.c`、`psci.c`、`zx_reset.c`
  - `failsafe/`：Web 恢复（分区写入逻辑将按 G7615 改写，目前为骨架复制）
- `arch/arm/mach-zx279132/`：G7615 SoC 目录（Kconfig/Makefile/soc.c）
- `arch/arm/dts/zx279132-zte-g7615.dts`
- `drivers/serial/serial_zx279132.c`、`drivers/gpio/gpio-zx279132.c`
- `configs/g7615_ram_defconfig`
- `drivers/net/zx279132/`：G7615（ZX279132）直连 GE 网络驱动（nppt/route/se/tm-core/idm-ring/mcode/ge/smac/mdio；由 zx279133 复制后做 132 适配）
- `include/configs/g7615.h`、`g7615-nppt.h`

## 共享文件注册行

`shared-edits.patch` 里是对 U-Boot 共享文件的**纯新增行**（arch/arm/Kconfig、arch/arm/Makefile、
arch/arm/dts/Makefile、drivers/serial/{Kconfig,Makefile}、drivers/gpio/{Kconfig,Makefile}），
不含对 SG350H 逻辑的修改。构建前需应用到 `micro/u-boot/`。

## 构建

```
sh /home/work/zx21973x/Project/uboot/zx27913x-uboot2/scripts/build-g7615.sh   # 同步 G7615 overlay 后构建；O=/home/work/zx21973x/temp/micro-build-g7615
```

骨架阶段（仅 UART/GPIO/WDT/PSCI）已验证 `EXIT=0`；SG350H 回归编译 `EXIT=0`。
