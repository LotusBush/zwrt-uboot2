# 多机型组织与隔离规则（2026-12-20 定稿）

> **构建体系**：统一入口 `scripts/build.sh <model>`、全机型回归 `scripts/build-all.sh`、
> 机型注册表 `scripts/lib/models.sh`、加新机型 SOP 与故障排查见 [BUILD-SYSTEM.md](BUILD-SYSTEM.md)，
> 构建前置与发布门槛见 [BUILD.md](BUILD.md)，普通用户操作见 [USER-GUIDE.md](USER-GUIDE.md)。

## 结论（先看这个）

本项目体量小，机型之间**引导方式、Web 恢复、分区写入逻辑都不同**，没有值得抽取的"公共框架"：

- SG350H（ZX279133）：原厂 U-Boot 按 `others` 的 `BootImageNum` 选槽；loader 在 0x200000；
  Web 恢复写 loader/kernel1/UBI（`ubiconcat0` + `ubiconcat1`）。
- G7615（ZX279132）：原厂 U-Boot 按 u-boot 分区内的明文 env 块（0x280000）的 `bootcmd` 控制；
  loader 在 others 分区尾部空白区（0x320000 起，页 0 保留 BootImageNum 文本，kernel1 不动）；
  loader 引导 kernel 分区（0x7700000）的 ZWRT FIT（conf@132SG）；Web 恢复的分区写入逻辑另写。

所以：**不做公共框架抽取**。每个机型一套自包含实现；新机型复制一套骨架，再按本机型改。
唯一共用的是上游 U-Boot 本体，以及 Kconfig/Makefile 的**注册行**（只加行，不改别的机型逻辑）。

**SG350H 现有文件一律不动**：`board/star/sg350h/`、`arch/arm/mach-zx279133/`、
`drivers/net/zx279133/`、`arch/arm/dts/zx279133-star-sg350h.dts`、`configs/sg350h_ram_defconfig`、
`include/configs/sg350h*.h`、`drivers/mtd/nand/raw/denali*`、`drivers/gpio/gpio-zx279133.c`、
`drivers/serial/serial_zx279133.c`。

## 一机型一套（U-Boot 树内）

| 类别 | SG350H（已实现，不动） | G7615（开发中，新增） |
|---|---|---|
| arch 符号 | `ARCH_ZX279133` | `ARCH_ZX279132` |
| target 符号 | `TARGET_SG350H` | `TARGET_G7615` |
| SoC 目录 | `arch/arm/mach-zx279133/` | `arch/arm/mach-zx279132/` |
| 板级目录 | `board/star/sg350h/` | `board/zte/g7615/` |
| DTS | `arch/arm/dts/zx279133-star-sg350h.dts` | `arch/arm/dts/zx279132-zte-g7615.dts` |
| defconfig | `configs/sg350h_ram_defconfig` | `configs/g7615_ram_defconfig` |
| 配置头 | `include/configs/sg350h.h`、`sg350h-nppt.h` | `include/configs/g7615.h`、`g7615-nppt.h` |
| 驱动 | `drivers/net/zx279133/`、`drivers/mtd/nand/raw/denali*` 等 | `drivers/net/zx279132/`、SFC SPI-NAND 等（G7615 自己的文件/符号） |
| 构建目录 | 独立 `O=` | 独立 `O=`（如 `micro-build-g7615`） |
| 产物 | `sg350h_micro_ram.uImage`、`sg350h_loader_slot.bin` | `g7615_micro_ram.uImage`、`g7615_loader_slot.bin` |

### 允许出现在共享文件里的改动：只有注册行

- `arch/arm/Kconfig`：新增 `config ARCH_ZX279132`（`select ARM64`、`DM`、`OF_CONTROL`）
- `arch/arm/Makefile`：新增 `machine-$(CONFIG_ARCH_ZX279132) += zx279132`
- `arch/arm/mach-zx279132/Kconfig`：`if ARCH_ZX279132` → `config TARGET_G7615` → `source "board/zte/g7615/Kconfig"` → `endif`
- `arch/arm/dts/Makefile`：`dtb-$(CONFIG_TARGET_G7615) += zx279132-zte-g7615.dtb`
- `drivers/*/Kconfig`、`drivers/*/Makefile`：G7615 自己的 CONFIG 符号和 obj 行
- `arch/arm/lib/psci-dt.c`、`arch/arm/cpu/armv8/start.S`、`arch/arm/include/asm/macro.h`、`net/lwip/httpd.c`、
  `lib/lwip/.../httpd.c` 等已存在的 ZX/lwIP 通用补丁原样复用（它们不含机型逻辑）

## 每机型板级目录分工

```
board/zte/g7615/
├── Kconfig              # SYS_BOARD/VENDOR/SOC/SYS_CONFIG_NAME 默认值（g7615/zte/zx279132/g7615）
├── Makefile
├── g7615.c              # board init / ft_board_setup / 内存映射 / 板级资源
├── boot_menu.c          # G7615 自己的引导：env 控制 → kernel1 前 2M loader → kernel2 FIT
├── psci.c zx_reset.c    # 从 SG350H 复制后按 G7615 改（需要动就复制一份，不共享）
└── failsafe/            # Web 恢复：G7615 自己的分区表/UBI/loader 写入/sysupgrade 校验/page
```

## 外层仓库（zwrt-uboot2）

```
src/drivers/sg350h/uboot-glue/    # SG350H overlay（原有，不动）
src/drivers/g7615/uboot-glue/     # G7615 overlay（新增，与 U-Boot 树路径一一对应）
docs/MODELS.md                    # 本文
docs/G7615.md                     # G7615 事实与开发记录
```

## 加新机型流程

1. 复制最近的一套骨架到新路径：新 board 目录、新 mach 目录、新 DTS、新 defconfig、新配置头、新驱动文件/符号。
2. 全局替换型号符号（`sg350h→<model>`、`zx279133→<soc>`），补注册行。
3. 按真机备份/DTS 填 `layout.c`、`desc.c`、`board.c`，用独立 `O=` 编译。
4. 回归门槛：另一机型照常编译 `EXIT=0`、产物名不变。
