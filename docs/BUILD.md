# 构建（统一体系）

> 2026-12-21 定稿。一机型一套自包含 overlay + 统一脚本 + 全机型回归门槛。
> 任何机型改动后必须跑 `scripts/build-all.sh`，两机型同时 EXIT=0 才算过。

## 前置

- 上游 U-Boot 2026.07 源码树：`micro/u-boot/`（本地完整树，gitignored）
- 工具链：`aarch64-openwrt-linux-gcc` 14.3（OpenWrt toolchain）
  - 默认路径：`/home/work/zx21973x/Project/openwrt/ZWRT-mainline/staging_dir`
  - 可用环境变量 `ZXT_TOOLCHAIN_ROOT` 覆盖
- PPU 镜像：`zx279133-npu.bin`（来自 ZWRT 固件树），默认路径见 `scripts/lib/models.sh`
  - 可用 `ZXT_PPU_FILE` 覆盖
- 工作目录：`/home/work/zx21973x/temp`（`ZXT_WORK`），产物目录 `ZXT_FIRMWARE`

## 一键构建与回归

```sh
# 单个机型（含同步 overlay、注册行守卫、编译、打包）
scripts/build.sh sg350h
scripts/build.sh g7615

# 全机型回归门槛（发布前必做）：任一机型失败即整体失败
scripts/build-all.sh

# 发布带时间戳的 release 到 $ZXT_FIRMWARE
scripts/build.sh g7615 --release
```

产物：
- `ZXT_WORK/out-<model>/<image>`（如 `out-g7615/g7615_micro_ram.uImage`）
- `ZXT_WORK/out-<model>/SHA256SUMS`
- `--release` 时复制到 `$ZXT_FIRMWARE/<model>-<image_name>-<YYYYMMDD>/`

## 目录结构（一机型一套）

```
src/drivers/
├── sg350h/uboot-glue/    # SG350H overlay（自包含，路径与 U-Boot 树一一对应）
└── g7615/uboot-glue/     # G7615 overlay（自包含）
scripts/
├── lib/models.sh        # 机型注册表（唯一需要为新机型加一行的地方）
├── build.sh             # 统一入口：<model> [--release]
└── build-all.sh         # 全机型回归
docs/
├── MODELS.md            # 多机型隔离规则
├── ARCHITECTURE.md / BOOT-CHAIN.md
├── BUILD.md             # 本文
├── BUILD-SYSTEM.md      # 体系设计、加新机型流程、故障排查
├── USER-GUIDE.md        # 使用手册（各机型启动/菜单/Web 命令）
├── G7615.md / G7615-NETWORK-REWRITE-LESSON.md
└── FIRST-FLASH.md / CHANGELOG.md
```

## 注册行守卫（防止一个机型破坏另一个）

`build.sh` 在同步 overlay 后、编译前强制检查以下注册行都存在：

- `drivers/net/Makefile`：`zx279133`、`zx279132_imw`
- `drivers/net/Kconfig`：`zx279133`、`zx279132_imw`
- `arch/arm/Kconfig`：`ARCH_ZX279132`、`ARCH_ZX279133`

缺任一行立即失败，避免"改 G7615 把 SG350H 编译搞坏"这类事故。
共享文件只允许加注册行，绝不允许改另一机型的板级/驱动逻辑（见 `MODELS.md`）。

## 各机型参数（注册表）

| 机型 | SoC | defconfig | 加载地址 | 镜像名 | PPU 变量 |
|---|---|---|---|---|---|
| SG350H | ZX279133 | `sg350h_ram_defconfig` | `0x93000000` | `sg350h_micro_ram.uImage` | `SG350H_PPU_FILE` |
| G7615 | ZX279132 | `g7615_ram_defconfig` | `0x93000000`（uImage load/entry；TFTP 目标另用 `0x88000000`） | `g7615_micro_ram.uImage` | `G7615_PPU_FILE` |

## 写入版 loader 与 ZWRT 固件（机型专属）

### SG350H

- loader slot：`mkimage -f loader.its loader.fit` → `zte-onu-mkfw.py` 封 ZTE slot（详见旧版 BUILD 流程，仍有效）。
- ZWRT 固件：官方版会覆盖 loader，必须用改过 DTS 的自编译版（见 `BOOT-CHAIN.md`）。

### G7615

- 控制入口：u-boot 分区明文 env 块（0x280000，128 KiB，CRC32 LE）；只改这块，其余不动。
- 引导：kernel2 固定偏移 `0x04700000` 的 raw 64-bit FIT → `bootm 0x88000000#conf@132SG`（硬约束，见 `G7615.md`）。
- loader slot / env 工具 / Web 恢复：G7615 专属，按 `G7615.md` 分区布局另写（进行中）。

## 发布前校验清单

1. `scripts/build-all.sh` → `REGRESSION OK`
2. 新代码在 `build_dir/u-boot.bin` 可见（对比字节，仅时间戳差异可接受）
3. 镜像 sha256 与上一版不同
4. 加载地址不在 DTS `reserved-memory` 内（G7615 禁用 `0x93000000`）
5. 实机 TFTP 出现 `done` + `Bytes transferred`，`bootm` 进入 `ZXIC>` 或菜单
