# ZX27913x 独立引导框架（standalone loader）

面向 ZTE ZX27913x（ARM64 Cortex-A53）光猫的裸机 standalone 引导/恢复框架：
**不用 U-Boot**（无 DM/env/cmd/shell），被原厂 U-Boot 的 `bootm` 加载后自己完成
FIT 解析 → gzip 解压内核 → 跳转引导 ZWRT；带 5 秒倒计时菜单、Web 恢复（原 page.html +
protocol 3 API）、UBI 管理/重建、动态 sysupgrade、备份/整片选择性恢复。

## 多机型组织

一个机型 = 一套**自包含**实现，互不共享板级/驱动代码：

| 机型 | SoC | 目录 | 状态 |
|---|---|---|---|
| G7615 CT（G7615 第一代电信版） | ZX279132 | `src/g7615/` | 实机验证 |
| SG350H | ZX279133 | `src/sg350h/` | 已实机验证；公开发布 env 引导模式（`sg350h_loader_env.bin`），kernel 槽模式自用不发布 |

`src/<model>/` 内含自己的 Makefile、start.S、驱动(hw)、fit、解压、菜单、Web、UBI。
唯一的全局注册点是 `scripts/lib/models.sh`（机型注册表）。

```
src/<model>/          机型自包含源码树
scripts/build.sh      统一构建入口：scripts/build.sh <model> [--publish]
scripts/build-all.sh  全机型回归：任一机型失败即整体失败
scripts/lib/models.sh 机型注册表（加机型只加一段）
docs/                 架构、机型规则、构建体系、使用手册、机型事实
```

## 构建

```bash
scripts/build.sh g7615            # 编译并打印镜像大小/SHA256
scripts/build.sh sg350h           # 编译 SG350H
scripts/build.sh sg350h --publish       # 发布到 /home/work/firmware/sg350h-loader-full/
scripts/build.sh sg350h --env --publish # env 引导版（公开发布版），发布到 sg350h-loader-env/
scripts/build.sh g7615 --publish  # 额外发布到 /home/work/firmware/g7615-loader-full/
scripts/build-all.sh              # 回归：编译全部注册机型
```

## 文档

- [docs/MODELS.md](docs/MODELS.md) — 多机型隔离规则与加机型 SOP
- [docs/BUILD-SYSTEM.md](docs/BUILD-SYSTEM.md) — 构建体系设计
- [docs/BUILD.md](docs/BUILD.md) — 编译前置、命令、门槛
- [docs/USER-GUIDE.md](docs/USER-GUIDE.md) — 用户操作手册（菜单/Web 恢复/刷写/备份）
- [docs/G7615.md](docs/G7615.md) — G7615 机型事实（布局/引导链/硬件）
- [docs/SG350H.md](docs/SG350H.md) — SG350H 机型事实（布局/引导链/硬件）
- [docs/SG350H-BUILD.md](docs/SG350H-BUILD.md) — SG350H 双引导模式（kernel 槽 / env）编译与维护说明
- [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) — 框架分层与内核交接
- [docs/FLASH_GATE.md](docs/FLASH_GATE.md) — 刷写门控与退路红线
