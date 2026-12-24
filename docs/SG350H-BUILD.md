# SG350H 双引导模式编译与维护说明

本文是 SG350H（ZX279133，第三方 ZTE 设备）loader 的**编译/刷写/切换维护手册**。
两种引导模式共用同一套源码树 `src/sg350h/`，用编译开关 `ENV_BOOT` 选择；每次改代码后按本文命令编译即可，不要在别的目录手工拼凑命令。

## 1. 两种模式对照

| 项目 | kernel 槽模式（默认） | env 引导模式 |
|---|---|---|
| 编译开关 | 无（`ENV_BOOT=0`） | `ENV_BOOT=1`（定义 `-DSG350H_ENV_BOOT`） |
| 构建命令 | `scripts/build.sh sg350h`（发布加 `--publish`） | `scripts/build.sh sg350h --env`（发布加 `--publish`） |
| 树内直编 | `cd src/sg350h && make -j8` | `cd src/sg350h && make -j8 ENV_BOOT=1` |
| 产物（写入版） | `sg350h_loader_slot.bin`（ZTE slot：0x1e0 厂商头 + FIT） | `sg350h_loader_env.bin`（U-Boot legacy uImage） |
| 产物（RAM 测试版） | `loader.uImage`（legacy uImage，用于旧 U-Boot `tftp` + `bootm`） | 同左（`loader.uImage`，内容与 env 版 uImage 相同） |
| 发布目录 | `/home/work/firmware/sg350h-loader-full/`（自用） | `/home/work/firmware/sg350h-loader-env/`（**公开发布版**） |
| loader 存放位置 | kernel0 前 2 MiB：`0x200000..0x400000`（块 16..31） | others(mtd7) 空白区：`0x4300000..0x4400000`（1 MiB，块 536..543） |
| 引导方式 | 原厂 zxboot 读 others `BootImageNum=0` → 引导 kernel0 槽内 ZTE slot FIT | 原厂 zxboot 执行 env `bootcmd`：`nand read 0x88000000 0x4300000 0x100000; bootm 0x88000000` → 引导 mt7 里的 uImage |
| env 处理 | 检查 `bootcmd`，**不是 `zxboot` 就主动改写回 `zxboot`**（只改 bootcmd 并重算 env CRC），然后写槽 | 每次 Web 更新 U-Boot 都把 `bootcmd` 写成上面的 `nand read ...; bootm ...` |

> 对外发布只发布 **env 引导模式**（`sg350h_loader_env.bin` / `loader.uImage`）：它不改原厂 U-Boot/env/分区布局之外的东西，官方 ZWRT 固件无需改 DTS 可直接刷。kernel 槽模式为自用：官方固件的 DTS 会把 `0x200000` 起划给 UBI，启动后覆盖 loader 槽，必须改 DTS 保留 kernel0 前 2 MiB 才能用，所以不对外发布。

两种模式共用的事实：

- 内核系统仍固定是 kernel1 `0x2200000`（32 MiB）里的 ZTE slot FIT（ZWRT）；`[0] Boot system` 读它并引导进入 ZWRT，两种模式相同。
- Web 恢复地址 `http://192.168.0.1/`、上传协议（protocol 3）、页面 `page.html` 共用。
- NAND 写入只允许白名单块：env 区（块 12..15）、当前模式的 loader 区、kernel1、两段 UBI concat；其余（boot 前 1.5 MiB、others 第 0 块、parameter tags、GN25L95 等）一律 `REFUSE`。
- `ram`/`loader.uImage` 只用于旧框架 U-Boot 或 zxboot 控制台的 `tftp`/`bootm` 测试；写入版由 `更新 U-Boot` 上传（kernel 模式传 `sg350h_loader_slot.bin`，env 模式传 `sg350h_loader_env.bin`）。

## 2. 编译前置

- 工具链：`/home/work/zx21973x/Project/openwrt/ZWRT-mainline/staging_dir/toolchain-aarch64_cortex-a53_gcc-14.3.0_musl/bin`（`aarch64-openwrt-linux-musl-gcc`）。
- `mkimage`：`/home/work/zx21973x/Project/openwrt/ZWRT-mainline/staging_dir/host/bin/mkimage`（kernel 槽模式打包 ZTE slot FIT 用；env 模式只打 legacy uImage，用 `mkimage_standalone.py` 自带封装，不需要 FIT）。
- `dtc`：仓库自带 `tools/dtc/dtc`（DTC 1.7.2，x86_64，glibc），Makefile 默认 `DTC_DIR=$(abspath ../../tools/dtc)`；kernel 槽模式打包 `sg350h.dtb` 用。可用 `DTC_DIR=<别的dtc目录>` 覆盖。
- PPU 微码：`ppu_image.S` 绝对路径引用 `/home/work/zx21973x/Project/openwrt/ZWRT-mainline/package/firmware/zte/flies/zx279133-npu.bin`（103456 B），缺失会链接失败。
- 交叉编译宏：`-DSOC_ZX279133 -DSG350H`；env 模式额外 `-DSG350H_ENV_BOOT`；链接地址/入口均为 `0x93000000`。

### 构建脚本与发布

```bash
cd /home/work/zx21973x/Project/uboot/zx27913x-uboot2
scripts/build.sh sg350h --publish          # 默认 kernel 槽模式，发布到 sg350h-loader-full/
scripts/build.sh sg350h --env --publish    # env 引导模式，发布到 sg350h-loader-env/
scripts/build-all.sh                       # 回归构建所有机型（默认模式）
```

`scripts/build.sh` 每次都会先 `make clean`；如果在 `src/sg350h/` 树内手工切换模式，直接用 `make -j8` / `make -j8 ENV_BOOT=1` 即可——Makefile 用 `.mode` 记录上次模式，模式变化会自动清理旧 `.o`（`CFLAGS` 改变不会触发 make 依赖，必须清理，否则会链接出混合模式镜像）。
**注意：** `make` 不带 `ENV_BOOT=1` 默认是 kernel 槽模式，不要忘记参数。

### 产物与命名

| 模式 | 写入版文件 | 说明 |
|---|---|---|
| kernel 槽 | `src/sg350h/sg350h_loader_slot.bin` | 0x1e0 厂商头（magic 99999999…、0x54 fit_total、0x58 fit_size、0x5c=0x1e0、0x60 fit_crc、0x110 header_crc）+ FIT（kernel-1=loader.bin raw，load/entry 0x93000000；fdt-1=sg350h.dtb 8144 B） |
| env | `src/sg350h/sg350h_loader_env.bin` | U-Boot legacy uImage（magic 0x27051956，load/entry 0x93000000），可直接被 zxboot `bootm` 引导 |

`sg350h.dtb` 是从旧框架 SG350H slot 的 fdt-1 原样提取的（8144 B），改 DTS 需重新生成并确保 FIT 内 fdt-1 与之一致。

## 3. env 区格式（env 模式及 kernel 模式自动修正 bootcmd 共用）

实机依据：`/home/work/tmp/zx27913x/sg350h/mtd1.img` 备份与设备 `printenv`。

- 位置：`mtd1 + 0x180000`（NAND 块 12 起），总大小 **512 KiB（0x80000，块 12..15）**。
- 布局：前 4 字节为**小端 CRC32**，覆盖后面全部 `0x7FFFC`（524284）字节；正文从 +4 开始是 NUL 分隔的 `key=value`，最后以双 NUL 结束，剩余全部补 `0x00`。
- 已验证原厂备份：`crc32(mtd1[0x180004 : 0x200000]) == le32(mtd1[0x180000:0x180004])`。
- 原厂 `bootcmd` 值为 `zxboot`（zxboot 的 U-Boot 专用命令，负责按 `BootImageNum` 选槽并引导）；第三方设备 env **无加密/无保护校验**，改 `bootcmd` 后重启不会被恢复。
- env 模式写入的 bootcmd：
  `nand read 0x88000000 0x4300000 0x100000; bootm 0x88000000`
- 写 env 的流程（`hw.c sg350h_env_set_bootcmd()`）：读 512 KiB → 校验 CRC → 扫描 NUL 分隔条目，只替换 `bootcmd=` 的值（没有则追加）→ 清空其余区域 → 重算 CRC → 擦块 12..15 → 写 256 页 → 逐页读回比对。任何一步失败都会报错并中止。
- 只读查询（`hw.c sg350h_env_get_bootcmd()`）：读 512 KiB 并校验 CRC，返回 bootcmd 文本；不写 flash。

## 4. 各模式下「更新 U-Boot」的行为（webapi.c do_commit op=uboot）

### kernel 槽模式（`loader_zte_slot=1, loader_env_boot=0`）

1. `sg350h_env_get_bootcmd()` 读取 env 的 bootcmd（CRC 错误直接拒绝，不写任何东西）。
2. 不是 `zxboot`：调用 `sg350h_env_set_bootcmd("zxboot")` 主动修正回原厂值（日志 `[ENV] bootcmd "..." -> zxboot`），再继续。
3. `validate_sg350h_slot()` 校验上传文件：`0x99999999…` magic、`0x5c=0x1e0`、`0x110` header CRC、FIT magic `d00dfeed`、`fit_crc`、长度 ≤ `loader_max`(2 MiB)。
4. `flash_loader()` 擦除 `loader_phys=0x200000`、`loader_max=2 MiB`（块 16..31）共 16 块，写上传字节（尾部按页补 `0xFF`），逐页读回比对。
5. 不写 `BootImageNum`、不写 kernel1/UBI/校准。

### env 引导模式（`loader_zte_slot=0, loader_env_boot=1`）

1. `validate_legacy_uimage()` 校验：64 字节头、magic `0x27051956`、`ih_size`(偏移 12 大端) 非 0 且 `64+ih_size <= 文件长度`。
2. `flash_loader()` 擦除 `loader_phys=0x4300000`、`loader_max=1 MiB`（块 536..543）并写入（尾部页补 `0xFF`），逐页读回比对。
3. `sg350h_env_set_bootcmd(SG350H_ENV_BOOTCMD)` 写入 `nand read 0x88000000 0x4300000 0x100000; bootm 0x88000000`（只动 bootcmd，重算全 env CRC + 读回校验）。
4. 不改 `BootImageNum`、不写 kernel0 槽、不写 kernel1/UBI/校准。others 第 0 块（BootImageNum 文本）位于 `0x4200000`，loader 区从 `0x4300000`（+1 MiB）开始，互不重叠。

页面提示文案由 `/api/info` 的 `"boot_mode":"kernel"|"env"` 控制；改页面后必须重新生成 `page_data.h`（见 §6）。

## 5. 模式切换与恢复

- **kernel 槽模式 → env 模式**：用 env 模式 RAM 版（`sg350h_loader_env.bin` / `loader.uImage`）通过旧 U-Boot 或 zxboot 控制台 `tftp`+`bootm` 起来，在 Web「更新 U-Boot」上传 `sg350h_loader_env.bin`；它会写 mt7 并把 env bootcmd 改成 `nand read...`。重启即由 env 引导。
- **env 模式 → kernel 槽模式**：用 kernel 槽版 loader（当前运行的是 env 模式 loader 时，先在它 Web 页面无法写槽——它是 env 编译；需要从 zxboot 控制台 `tftp` 启动 kernel 槽版 RAM `loader.uImage` 再进 Web）执行一次「更新 U-Boot」上传 `sg350h_loader_slot.bin`：它会自动把 env bootcmd 修正回 `zxboot` 并写回 kernel0 槽，重启回到槽引导。
  也可以在 zxboot 控制台手工 `setenv bootcmd zxboot; saveenv` 后重启（配合已写好的 slot）。
- 两种模式下 zxboot 控制台始终可用（上电 `bootdelay=1` 可按任意键停 autoboot），最坏情况可在控制台手工 `nand read`/`bootm` 或 `tftp` 修回。

## 6. 常见坑（维护必读）

1. **切换 `ENV_BOOT` 必须重新编译所有 .o**：Makefile 用 `.mode` 自动清理，但不要绕过 Makefile 直接复用旧对象；发布一律用 `scripts/build.sh`。
2. **`page.html` 没有自动生成规则**：改完 `src/sg350h/page.html` 必须重新 gzip 生成 `page_data.h`（camel：`python3 -c` 用 gzip mtime=0 生成 `PAGE_HTML_GZ_LEN` + 数组），否则烧进去的还是旧页面。当前做法：改完 page.html 后用脚本重写 `page_data.h`（见 git 历史里的生成方式），或检查 `PAGE_HTML_GZ_LEN` 变化。
3. **MMU/EL**：RAM 版由 U-Boot `bootm` 进入 EL3 且 U-Boot 的 MMU 已开，`loader_mmu_enable()` 检测 `SCTLR.M` 后直接沿用其页表（不重建）；槽引导时 zxboot 在 EL1 交权且 MMU 关，才建立恒等映射（L1 1 GiB block：0x0..0x3fffffff Device-nGnRnE、0x80000000..0xbfffffff Normal WB inner-shareable；MAIR=0xff00 即 attr0=Device、attr1=Normal；TCR 39-bit VA / 40-bit PA；SCTLR 开 M/C/I）。**MAIR 字节序写反会把 UART 变成 Normal 可缓存，轮询 TXFF 会死循环**。
4. **NAND 写页必须走 Denali 32-bit DMA**（MAP10 四步 setup，等 `DMA_CMD_COMP`/`INT_ACT`）；MAP01 PIO 在这颗控制器上会“假成功”。写 loader/env 后都必须逐页读回校验。
5. **非 EL3 入口禁止读写 EL3 寄存器**（`SCR_EL3`/`VBAR_EL3`/`SCTLR_EL3` 等）；`jump_kernel()` 按 `CurrentEL` 分派：EL3 安装自有 PSCI 向量后降 EL1；EL2 走 `boot_kernel_from_el2()` 降 EL1；EL1 直接清 MMU/缓存后 `br` 到 kernel。
6. **env 区 CRC 覆盖整个 512 KiB**（0x7FFFC 字节，含零填充），不是只算文本长度；只改 CRC 字段不重算全区域会被 U-Boot 判 CRC 错误。
7. **发布必须带完整文件**：`scripts/build.sh sg350h --publish` 只复制当前模式产物 + `loader.uImage`；env 模式发布目录是 `sg350h-loader-env/`。调试机 `D:\tftp32\` 的 `loader.uImage` 在切换测试模式时要确认是哪个模式的构建（看 sha256）。

## 7. 编译/实机验证清单

- [ ] `scripts/build.sh sg350h`（kernel 槽）与 `scripts/build.sh sg350h --env`（env）都能编译通过、产物存在、sha256 不同。
- [ ] RAM 版（`tftp 0x93000000 loader.uImage` + `bootm 0x93000000`）可进菜单。
- [ ] kernel 槽模式：Web 更新 U-Boot 上传 `sg350h_loader_slot.bin`；env bootcmd 不是 zxboot 时日志出现自动修正；重启进入 loader 菜单；`[0] Boot system` 进入 ZWRT。
- [ ] env 模式：Web 更新 U-Boot 上传 `sg350h_loader_env.bin`；提示 "loader 已写入 mt7 并更新 env bootcmd"；重启由 env 引导进菜单；`[0] Boot system` 进入 ZWRT；`printenv bootcmd` 为 `nand read 0x88000000 0x4300000 0x100000; bootm 0x88000000`。
- [ ] 切回 kernel 槽模式：用 kernel 槽版执行更新 U-Boot，env bootcmd 被改回 `zxboot`，重启由槽引导。
- [ ] 两种模式下 Web 恢复 `http://192.168.0.1/` 可用、ping 稳定、LED 全闪 5 秒、RESET 2 秒进 Web。
