# 多机型组织与隔离规则（2026-12-22 定稿）

> 构建入口与回归见 [BUILD-SYSTEM.md](BUILD-SYSTEM.md)、[BUILD.md](BUILD.md)；
> 用户操作见 [USER-GUIDE.md](USER-GUIDE.md)。

## 结论（先看这个）

一个机型一套**自包含**实现，机型之间不共享板级/驱动代码、不抽"公共框架"：

- G7615（ZX279132）：原厂 U-Boot 由明文 env 块（`0x280000`）的 `bootcmd` 控制；
  loader 槽在 `others` 分区尾部空白区（`0x320000` 起 8M 槽内保留）；保守布局只允许写
  `kernel@0x7700000`(8M) + `ubi@0x7f00000`(128M)；Web 恢复动态读固件 DTB 的 `linux,ubi`。
- SG350H（ZX279133，第三方 SDK 设备，无 env 控制、无签名/分区 CRC）：原厂 zxboot 读 `others` 的
  `BootImageNum=0`（A 槽 kernel0）→ 扫描 kernel0 分区找 ZTE slot 头（0x99999999 + 0x1e0 + FIT）直接引导。
  loader 槽 = kernel0 前 2M（0x200000，2M），写入版为 ZTE slot 封装的 FIT（`sg350h_loader_slot.bin`）；
  kernel1 0x2200000；UBI = ubiconcat0 0x400000 30M + ubiconcat1 0x4c00000 179M（0xd100000 / 1672 blocks）。
  不写 mtd1/env/BootImageNum。详见 [SG350H.md](SG350H.md)。
- SKD848（ZX279131，第三方 SDK 设备，SPI-NAND，512 MiB DRAM）：仅 **kernel 槽模式** —— 原厂 zxboot
  按 `others` 的 `BootImageNum=0` 扫 kernel0（0x200000）的 ZTE slot 头（131 格式，CRC@0x118）+ FIT
  引导 loader（load/entry 0x93000000）；loader 槽 = kernel0 前 2 MiB（0x200000），系统 FIT 在
  kernel1 0x2200000+0x1e0；UBI = ubiconcat0 0x400000 30M + ubiconcat1 0x4c00000 176M（1648 blocks）。
  不写 env（env 模式已证明行不通，代码已删）。**已实机验证**（2026-12-25：网络/页面/复位键进 Web/
  重启/11 脚 LED/256 MiB 整片恢复并原厂 U-Boot 完整启动 Linux 4.1.25+），详见 [SKD848.md](SKD848.md)。

所以：**不做公共框架抽取**。每个机型复制一套骨架（`src/<model>/`）再按本机型改。
唯一共用的是 `scripts/`（构建入口/注册表）与文档；注册行只加不改别的机型。

## 目录与所有权

| 路径 | 所有权 | 规则 |
|---|---|---|
| `src/<model>/` | 机型私有 | 可任意改（自包含：Makefile/start.S/hw/fit/解压/菜单/web/ubi） |
| `scripts/lib/models.sh` | 全局注册 | 加机型 = 加一段 case |
| `scripts/build.sh` / `build-all.sh` | 全局 | 只按注册表调度，不含机型逻辑 |
| `docs/<MODEL>.md` | 机型文档 | 机型事实/布局/坑 |
| `docs/MODELS.md` | 全局规则 | 改前先读 |

## 机型对照

| 类别 | G7615（已实现，已实机验证） | SG350H（已实现，已实机验证） | SKD848（已实现，已实机验证） |
|---|---|---|
| SoC | ZX279132 | ZX279133 | ZX279131 |
| 源码目录 | `src/g7615/` | `src/sg350h/` | `src/skd848/` |
| 自己的 Makefile | `src/g7615/Makefile`（`-DSOC_ZX279132`） | `src/sg350h/Makefile`（`-DSOC_ZX279133`） | `src/skd848/Makefile`（`-DSOC_ZX279131 -DSKD848`） |
| 镜像 | `loader.uImage`（uImage 封装 standalone，load/entry 0x93000000） | 同（load/entry 0x93000000） | 同（load/entry 0x93000000） |
| 发布目录 | `/home/work/firmware/g7615-loader-full/` | `/home/work/firmware/sg350h-loader-full/`（kernel 槽模式）、`sg350h-loader-env/`（env 引导模式） | `/home/work/firmware/skd848-loader-full/` |
| 产物 | `loader.uImage` | kernel 槽：`sg350h_loader_slot.bin`；env 模式：`sg350h_loader_env.bin`；均含 `loader.uImage`（RAM 测试） | `skd848_loader_slot.bin`（ZTE slot 头 0x1e0 + FIT，写 kernel0 前 2M）+ `loader.uImage`（RAM 测试） |

## 加新机型 SOP

1. 复制最近的一套到 `src/<new>/`（整棵目录，含 Makefile/stub/zlib）。
2. 改该机型私有文件：`board.c`（name/FIT 位置/env 块/loader 槽）、`hw.h/hw.c`
   （SoC 引脚、分区表、网卡底层）、`main.c` 菜单文案、`mkimage_standalone.py` 的
   Image Name、Makefile 的 `-DSOC_*` 与镜像名。
3. 在 `scripts/lib/models.sh` 的 `model_get()` 加一段 case（name/soc/srcdir/image/
   image_name/loadaddr/publish），并在 `model_list()` 加机型名。
4. 写 `docs/<MODEL>.md`（分区布局、引导链、硬约束、灯/按键、验证记录）。
5. 跑 `scripts/build-all.sh`：新机型 + 所有旧机型必须同时 EXIT=0、SHA 独立。
6. 实机验证（TFTP/bootm 进入菜单 → Web）；验证记录写进 `docs/<MODEL>.md`。

## 故障排查

| 现象 | 根因 | 处理 |
|---|---|---|
| 改 A 机型后 B 机型编译失败 | 改动跑进了 B 的树或共享脚本 | 只改 `src/<A>/`；跑 `build-all.sh` 定位 |
| `unknown model` | `models.sh` 没注册 | 在 `model_get()`/`model_list()` 加段 |
| 镜像 SHA 和上次一样但改了代码 | 没重新编译/看错 model | 看 `build.sh` 输出路径 `src/<model>/...` |
| 新机型网络不通 | SoC 不同，直接抄别机型驱动 | 照该机型 DTS/参考项目改写底层（见 G7615 教训） |
