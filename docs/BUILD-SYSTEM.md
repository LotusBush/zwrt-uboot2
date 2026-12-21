# 构建体系设计（2026-12-21）

## 为什么要有统一体系

2026-12-21 之前没有统一构建入口：每加机型临时拼脚本，导致
（1）改 G7615 时误删了共享 `net/Kconfig/Makefile` 里的 SG350H 注册行，
（2）`arch/arm/Kconfig` 出现重复 `ARCH_ZX279132` 定义，
（3）SG350H 差点编译不出来。根因是**没有可执行的编译规划与回归门槛**。

定稿体系解决三件事：
- **一机型一套自包含 overlay**：机型间不共享板级/驱动代码，只共享上游 U-Boot 本体 + 注册行。
- **统一入口 + 机型注册表**：`scripts/lib/models.sh` 是唯一注册点；加机型只加一段。
- **强制回归门槛**：`scripts/build-all.sh` 每次编译所有机型，任一失败整体失败。

## 目录与所有权

| 路径 | 所有权 | 规则 |
|---|---|---|
| `src/drivers/<model>/uboot-glue/` | 机型私有 | 可任意改；同步到 `micro/u-boot` 时按路径覆盖 |
| `micro/u-boot/` | 构建目标（本地树） | 共享文件只加注册行；机型私有文件由 overlay 同步 |
| `scripts/lib/models.sh` | 全局注册 | 加机型 = 加一段 case |
| `docs/MODELS.md` | 全局规则 | 隔离纪律，改前先读 |

## 同步机制

`scripts/build.sh` 把机型 overlay 按路径同步到 `micro/u-boot`：

- 若目标文件不存在或内容不同 → 覆盖；相同 → 跳过。
- 跳过 `shared-edits.patch`（手工维护的共享补丁说明文件）。
- 同步后立即跑**注册行守卫**：缺失任一机型的注册行 → 构建中止。

## 加一个新机型（SOP）

1. 复制最近的一套骨架到 `src/drivers/<newmodel>/uboot-glue/`：board 目录、mach 目录、DTS、defconfig、配置头、驱动文件/符号。
2. 全局替换型号符号（`sg350h→<model>`、`zx279133→<soc>`），**只加注册行，不改别的机型逻辑**。
3. 在 `scripts/lib/models.sh` 的 `model_get()` 里加一段 case（name/soc/overlay/defconfig/builddir/image/image_name/loadaddr/ppu/ppu_var），并在 `model_list()` 里加机型名。
4. 在 `scripts/build.sh` 的注册行守卫里加新机型的两个符号（`drivers/net/Makefile` 与 `arch/arm/Kconfig` 各一行）。
5. 写 `docs/<MODEL>.md`：分区布局、引导链、硬约束、驱动来源、参考项目。
6. 跑 `scripts/build-all.sh`：新机型 + 所有旧机型必须同时 EXIT=0。
7. 实机验证：TFTP `done` + `Bytes transferred`，`bootm` 进入提示符；再谈菜单/web。
8. 提交信息写明机型；push 前 `git pull --rebase` 两边（GitHub/Gitea）。

## 故障排查

| 现象 | 根因 | 处理 |
|---|---|---|
| `GUARD FAIL: zx279133 missing in drivers/net/Makefile` | 改 overlay 时删了别的机型注册行 | 按 `MODELS.md` 把 `obj-y += zx279133/` 加回 |
| `ARCH_ZX279132` 重复定义 | 手工层重复添加 | `micro/u-boot/arch/arm/Kconfig` 只留一个 config 段 |
| `TFTP error: trying to overwrite reserved memory` | TFTP 目标地址落在 DTS `reserved-memory` | TFTP 目标换非保留区（G7615 用 `0x88000000`） |
| `Synchronous Abort` 在 `DRAM:` 后、Code 全零 | uImage load/entry 与已验证版本不一致 | load/entry 必须保持 `0x93000000`（G7615），TFTP 目标才用 `0x88000000` |
| 改 A 机型后 B 机型编译失败 | 共享文件被机型私有改动污染 | 跑 `build-all.sh` 定位；只保留注册行 |
| 网络不通但外面能 ping 进来 | U-Boot 网络调用时才启动 | 以 TFTP `done` + `Bytes transferred` 为准 |
| 照 A 机型框架改 B 机型网络不通 | SoC 不同、框架不通用 | 照可跑参考项目从零重写（见 G7615 教训文档） |

## 历史教训（必读）

`docs/G7615-NETWORK-REWRITE-LESSON.md` 记录了本次事故：旧框架改几百次不通，
照 `immortalwrt-wen` 从零重写一次成功。核心纪律：**有可跑参考项目就从零照抄底层，
不要在跑不通的旧框架上无限修补，也不要拿另一台设备的框架来套。**
