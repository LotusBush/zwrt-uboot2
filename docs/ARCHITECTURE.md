# 独立引导框架架构（多机型）

裸机 standalone loader（无 U-Boot DM/env/cmd/shell），约 108KB。被原厂 U-Boot
`bootm` 加载，自己完成 FIT 解析→gzip 解压→跳转引导 ZWRT。

## 多机型目录（2026-12-22 重构）

```
src/<model>/          一机型一套自包含实现（Makefile、start.S、驱动、fit、解压、菜单、Web、UBI）
scripts/lib/models.sh 机型注册表（唯一全局注册点）
scripts/build.sh      统一入口：scripts/build.sh <model> [--publish]
scripts/build-all.sh  全机型回归
docs/<MODEL>.md       机型事实
```

当前 `src/g7615/`（G7615 CT / ZX279132）已实机验证；`src/sg350h/`（SG350H / ZX279133）已实现并编译通过，待实机验证。
机型隔离规则见 [MODELS.md](MODELS.md)，构建体系见 [BUILD-SYSTEM.md](BUILD-SYSTEM.md)。
**机型之间不共享板级/驱动代码**，下层表格的文件均指 `src/<model>/` 下的文件。

## 分层

| 层 | 文件 | 通用性 | 说明 |
|---|---|---|---|
| 骨架 | start.S / boot.ld / Makefile / mkimage_standalone.py | 每机型自带（同构） | 裸机入口、栈、cache 操作、打包 |
| 芯片驱动 | hw.c/hw.h | 每机型私有 | 串口/timer/NAND/GPIO/printf/crc/sha |
| 引导 | fit.c/fit.h | 每机型自带（同构） | FDT 解析 + gzip inflate + 跳转 |
| 解压 | gunzip.c + zlib/ | 每机型自带（同构） | U-Boot zlib 移植，静态内存池 |
| flash 写入 | flash.c/flash.h | 每机型自带（同构） | 整块写模板 + 填 ff（写入逻辑可复用） |
| 菜单/主流程 | main.c | 每机型自带 | 文案/按键按机型 |
| **board 配置** | board.c/board.h | **每机型一份** | 分区/FIT 地址/env 是否存在/模板 |
| **板级驱动** | eth_httpd.c / eth_*.h / psci_*.c/.S / page.html / page_data.h | **每机型一份** | 网卡/HTTP/PSCI/Web 页面 |

## env 块不是通用层（重要）

明文 env 块控制机制**只有中兴自己生产的加密引导设备才有**（如 G7615 OEM，
原厂加密 U-Boot 会读 0x280000 的明文 env 决定 bootcmd）。第三方厂家生产的
中兴设备**没有这个东西**。

- `board.has_env_block = 1`：原厂加密设备，写入 env 模板（G7615）。
- `board.has_env_block = 0`：第三方设备，框架完全跳过 env（`-DBOARD_GENERIC`）。
- 可复用的是 `flash_write_blob()` 这个**写入逻辑**（整块写模板+填ff+CRC内嵌），
  不是 env 块本身的概念。

## 加新机型

不是只改 board.c，而是把整套 `src/<model>/` 复制出来做机型私有实现（见
[MODELS.md](MODELS.md) 的 SOP）：填 board/分区/驱动/网卡/菜单文案/Makefile
`-DSOC_*`，再在 `scripts/lib/models.sh` 注册一段。

## 编译

```
scripts/build.sh g7615 [--publish]     # 统一入口
scripts/build-all.sh                   # 全机型回归
cd src/g7615 && make                   # 机型树内直接编译
```

## 刷写门控与退路红线

详见 [FLASH_GATE.md](FLASH_GATE.md)：仅固件 DTB 中未标 `read-only` 的分区可写
（ZWRT 官方布局仅 `kernel@0x7700000` 8M 与 `ubi@0x7f00000` 128M），其余一律拒写，
保证 env 覆写失败时原厂系统仍可免拆机兜底。

## 内核引导交接（2026-12-22 实机打通）

启动链：原厂 U-Boot → NAND loader 槽 `0x320000`（或 TFTP 内存版）→
FIT@`0x7700000` → 解压内核到 `0x80200000` → EL3(PSCI 常驻)→EL2→EL1
（SG350H 的 `CONFIG_ARMV8_SWITCH_TO_EL1` 方式，内核在 EL1 用 SMC 调我们的 EL3 PSCI）。

要点（踩过的坑）：

- **FDT 必须在 `jump_kernel()` 之前拷贝到 `FDT_LOAD_ADDR(0x83ff4000)`**。曾把
  `fdt` 子镜像的拷贝代码留在 `jump_kernel()` 的 `return` 之后，成了死代码；内核
  `early_init_dt_scan()` 判定 invalid dtb 后会在 `setup_machine_fdt()` 的
  `while (cpu_relax())` 静默死循环（连 `Booting Linux` 都不打印）。
- 早期无输出定位手段：`VBAR_EL1` 装 EL1 专用诊断向量（打印 `esr_el1/elr_el1/far_el1`
  后停机；不能沿用会读 `esr_el3` 的 EL3 向量，那会在 EL1 二次自陷变静默）；
  内核 `head.S`/`start_kernel` 各 `bl` 点可用 64 字节桩替换，桩内 `smc #0`
  到 EL3 调试号 `0x83000002`（`w1`=字符）打印——MMU 打开后 UART 不在 idmap，
  只能走 EL3 打印。
