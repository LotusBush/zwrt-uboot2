# 构建体系设计（2026-12-22）

> 与旧 U-Boot 框架 `zx27913x-uboot2` 的 `scripts/` 同构：机型注册表 + 统一入口 +
> 全机型回归。区别只是这里每个机型是一棵独立的裸机源码树，不需要 overlay 同步。

## 为什么

多机型项目最容易出的问题：改 A 机型时动了共享文件/B 的注册行，导致 B 编译失败；
或者每次编译临时拼命令，没有统一产物命名与回归门槛。所以：

- **一机型一棵自包含树**：`src/<model>/`，机型间零共享代码。
- **唯一注册点**：`scripts/lib/models.sh`（`model_get()` 取字段，`model_list()` 列表）。
- **统一入口**：`scripts/build.sh <model> [--publish]`，只编该机型，打印大小+SHA256。
- **强制回归**：`scripts/build-all.sh` 编译全部机型，任一失败整体失败。

## 目录

| 路径 | 作用 |
|---|---|
| `src/<model>/Makefile` | 机型自己的编译规则（`-DSOC_*`、源码表、mkimage） |
| `scripts/lib/models.sh` | 机型注册表：name/soc/srcdir/image/image_name/loadaddr/publish |
| `scripts/build.sh` | 单机型构建（clean → make → 产物校验 → 可选发布） |
| `scripts/build-all.sh` | 回归：`model_list()` 全部机型逐个 build，失败即退出 |

## 机型注册字段

| key | 示例（g7615） | 说明 |
|---|---|---|
| `name` | `G7615 CT (ZX279132)` | 展示名 |
| `soc` | `ZX279132` | SoC |
| `srcdir` | `$LL_ROOT/src/g7615` | 自包含源码树 |
| `image` | `loader.uImage` | 该树下产物名 |
| `image_name` | `G7615 loader` | uImage Image Name |
| `loadaddr` | `0x93000000` | uImage load/entry |
| `publish` | `g7615-loader-full` | `--publish` 发布子目录（`$LL_FIRMWARE/<publish>/`） |

## 可复现性

同一份源码、同一 toolchain 下 `scripts/build.sh` 连续两次构建 SHA256 一致
（mkimage_standalone.py 不写时间戳）。构建日志写 `${TMPDIR:-/tmp}/loader-build-<model>.log`，
不落到源码树。

## 加机型 / 改动纪律

- 只改 `src/<model>/` 自己的文件；不许为某机型去改 `scripts/` 里别的机型字段。
- 改完必须跑 `scripts/build-all.sh`；提交信息写明机型。
- 发布前核对 `build.sh` 的 SHA 与 `/home/work/firmware/...` 下载一致。
