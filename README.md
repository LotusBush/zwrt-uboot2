# zx27913x-uboot2 — SG350H (ZX279133) 第三方 U-Boot 微系统

原厂 U-Boot（`mtd1 boot`，加密封闭，不可动）→ **zx27913x-uboot2**（设备上的第二个 U-Boot）。

基于 **U-Boot 2026.07** 裸机框架，驱动层按 **ZWRT 内核驱动源码**（patches-7.3）移植。
提供 TTL 启动菜单、Web 恢复/刷机、TFTP/DHCP、NAND 读写、sysupgrade、UBI 重建、U-Boot 自身更新。
镜像约 790 KiB（内存版）/ 800 KiB（写入版），远小于 2 MiB 上限。

## 硬件

| 项 | 值 |
|---|---|
| SoC | ZX279133（ZX27913x 系列） |
| 设备 | STAR SG350H（DTS compatible `star,sg350h`） |
| DRAM | 512 MiB |
| NAND | 256 MiB（TSOP48 并行，Denali，4-bit/512B ECC 自动匹配） |
| 网口 | lan2/lan3/lan4 内部 GE（NPPT 数据通路）；lan1 外挂 2.5G PHY 不参与 |

## ⚠️ 固件兼容性（必读）

**ZWRT 官方编译版固件不兼容：刷入后会把我们的 U-Boot（loader）覆盖掉，必须使用修改 DTS 后自编译的 ZWRT 固件。**

- 官方 ZWRT 的设备树把 `0x00200000` 起 32 MiB 整个划给 `ubiconcat0`（`linux,ubi`），
  而我们的 loader 就在 `0x00200000..0x00400000`。刷官方固件后第一次启动，内核 UBI 会把该区当 UBI PEB 擦写，zx27913x-uboot2 丢失。
- **必须自编译（zwrt-mainline）并修改内核 DTS** `target/linux/zte/files/arch/arm64/boot/dts/zte/zx279133-star-sg350h.dts`
  （parallel 与 spi 两套分区都要改）：

| 改动 | 内容 |
|---|---|
| 新增 `loader` 分区 | `partition@200000 { label = "loader"; reg = <0x00200000 0x00200000>; read-only; };` |
| `ubiconcat0` 前移 | `partition@400000`，`reg = <0x00400000 0x01e00000>`（30 MiB） |
| `ubi` concat 分区缩小 | `<0x00000000 0x0d100000>`（原 `0x0d300000`；parallel 与 spi 的 `linux,ubi` 共两处） |
| `spi_ubiconcat0` | 同步改为 `partition@400000` |

改完自编译产出的 `zwrt-sg350h-sysupgrade.bin` 才能经 Web recovery 上传。

## 功能

- **TTL 启动菜单**（5 秒倒计时）：`0 Boot system` / `1 Web recovery` / `2 Command line` / `3 Reboot`
- **Web 恢复**（HTTP + DHCP，`http://192.168.0.1/`）：上传 ZWRT sysupgrade、上传 U-Boot loader、备份、UBI 重建
- **复位键**（gpio0.0，低有效）：按住 2 秒进入 Web 恢复；9 个面板灯全闪 5 秒提示，闪完交还 LED 给硬件
- **TFTP / DHCP / HTTP**：lwIP 网络栈
- **sysupgrade**：先完整校验（机型 `BOARD=star_sg350h`、ZTE slot 头、FIT magic/CRC、DTB tag、root `hsqs`、容量），校验通过才擦写
- **U-Boot 自身更新**：只写 loader 分区（mt3 前 2 MiB），不碰 kernel1 与 UBI
- **UBI concat**：`ubiconcat0` + `ubiconcat1` 拼接为 209 MiB 的 `ubi`
- **启动失败自动进 Web recovery**：倒计时自动 Boot system（含首次在原厂固件刷入 zx27913x-uboot2、还没刷 ZWRT 系统时）若失败，直接启动 Web recovery（`http://192.168.0.1/`），不再停在菜单等按键

## 分区布局

| 分区 | 偏移 | 大小 | 用途 |
|---|---|---|---|
| boot | 0x0 | 2 MiB | 原厂 U-Boot（只读，不写） |
| loader | 0x200000 | 2 MiB | **zx27913x-uboot2**（原 mt3 前 2 MiB） |
| ubiconcat0 | 0x400000 | 30 MiB | UBI 第一段 |
| kernel1 | 0x2200000 | 32 MiB | ZWRT FIT 内核槽（Boot system 读固定偏移 0x2200000，与 DTS 一致） |
| others | 0x4200000 | 6 MiB | BootImageNum=0 |
| parameter tags | 0x4800000 | 4 MiB | 参数标签 |
| ubiconcat1 | 0x4c00000 | 0xb300000 | UBI 第二段 |
| GN25L95_datas | 0xff00000 | 1 MiB | 光模块校准 |
| ubi（concat） | 0xd100000 | 209 MiB | ubiconcat0 + ubiconcat1 |

## 启动链

```
原厂 zxboot (boot, 加密, 不动)
  └─ loader (mt3 前 2 MiB) = zx27913x-uboot2
        ├─ 5 秒倒计时 → Boot system → 读 kernel1 FIT → bootm → ZWRT
        ├─ 任意键 → 菜单 / 命令行
        └─ 按住复位 2 秒 → Web recovery
```

## 镜像（v1.0）

| 文件 | 类型 | 用法 |
|---|---|---|
| `sg350h_micro_ram.uImage` | **内存版** | tftpboot 到 RAM 后 `bootm` 运行，不写 flash |
| `sg350h_loader_slot.bin` | **写入版** | 在 Web recovery 上传，写入 loader 分区（mt3 前 2 MiB） |

### 内存版

串口命令行：

```
setenv ipaddr 192.168.0.1
setenv netmask 255.255.255.0
setenv serverip 192.168.0.100
tftpboot 0x93000000 sg350h_micro_ram.uImage
bootm 0x93000000
```

### 写入版

按住复位 2 秒进 Web recovery → 打开 `http://192.168.0.1/` → 更新 U-Boot → 上传 `sg350h_loader_slot.bin`。
写入后回读校验。

## 免拆机刷入（原厂固件 → zwrt-uboot2）

不用 TTL、不拆机：在**原厂固件 Linux** 下运行配套工具 [zx27913x-uboot2-tools](https://github.com/LotusBush/zx27913x-uboot2-tools)，
自动识别机型 → Web 备份 → 写入本仓库的 `sg350h_loader_slot.bin` 到物理 0x200000（原厂 kernel0 前 2 MiB）。

1. 电脑从 [zx27913x-uboot2-tools Release](https://github.com/LotusBush/zx27913x-uboot2-tools/releases/tag/v1.0.0)
   下载 `zx27913x-uboot-tools`（原厂设备通常无外网，用 **U 盘**或 **TFTP** 传到设备 `/tmp/zx`）；
2. 原厂 Linux（root）执行：

```sh
chmod +x /tmp/zx && /tmp/zx          # 自动识别 SG350H + 打开 http://<设备IP>:3333/
```

浏览器打开 `http://<设备IP>:3333/`：
1. **① 备份**：逐分区下载保存（建议全部）→ 下一步；
2. **② 刷入 U-Boot**：上传 `sg350h_loader_slot.bin` → 输入 `FLASH` → 开始刷写；
   工具会校验 ZTE slot+FIT、读取并按需原地改写 `BootImageNum=0`（无需上传 mt7）、按 128 KiB 块擦写并逐块读回；
3. 重启：由原厂 U-Boot 加载 0x200000 的 zx27913x-uboot2 → 菜单 / Web recovery。

详细图文步骤、回滚方式见 [docs/FIRST-FLASH.md](docs/FIRST-FLASH.md)。
工具仓库：<https://github.com/LotusBush/zx27913x-uboot2-tools>（GitHub / Gitea `jieme/zx27913x-uboot2-tools`，v1.0.0）。

## 构建

见 [docs/BUILD.md](docs/BUILD.md)。

## 目录

```
src/drivers/sg350h/uboot-glue/   叠加到上游 U-Boot 2026.07 的 SG350H 板级/驱动源码
src/drivers/g7615/uboot-glue/    G7615 板级/驱动源码（开发中）
docs/                            架构 / 启动链 / 构建 / 多机型规则（MODELS.md）/ G7615（G7615.md）
```

## 来源与致谢

- 底座：U-Boot 2026.07 上游。
- HTTP 框架与 Web 界面（lwIP httpd / httpd-dhcp、Web failsafe 恢复页框架与 `page.html`、session/recovery/storage 等结构）
  取自 [lyq1996/rtl9617c-uboot](https://github.com/lyq1996/rtl9617c-uboot)，按 SG350H 的 SoC、分区布局与刷机流程适配改写。
- SG350H 驱动（串口/GPIO/pinctrl/NAND/MDIO/NPPT 网络）按 ZWRT 内核驱动源码移植；sysupgrade / UBI / 菜单逻辑为本项目自写。

## 许可

GPL-2.0（继承 U-Boot 与 ZWRT 源码）
