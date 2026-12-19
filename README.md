# zwrt-uboot2 — SG350H (ZX279133) 第三方 U-Boot 微系统

原厂 U-Boot（`mtd1 boot`，加密封闭，不可动）→ **zwrt-uboot2**（设备上的第二个 U-Boot）。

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

## 功能

- **TTL 启动菜单**（5 秒倒计时）：`0 Boot system` / `1 Web recovery` / `2 Command line` / `3 Reboot`
- **Web 恢复**（HTTP + DHCP，`http://192.168.0.1/`）：上传 ZWRT sysupgrade、上传 U-Boot loader、备份、UBI 重建
- **复位键**（gpio0.0，低有效）：按住 2 秒进入 Web 恢复；9 个面板灯全闪 5 秒提示，闪完交还 LED 给硬件
- **TFTP / DHCP / HTTP**：lwIP 网络栈
- **sysupgrade**：先完整校验（机型 `BOARD=star_sg350h`、ZTE slot 头、FIT magic/CRC、DTB tag、root `hsqs`、容量），校验通过才擦写
- **U-Boot 自身更新**：只写 loader 分区（mt3 前 2 MiB），不碰 kernel1 与 UBI
- **UBI concat**：`ubiconcat0` + `ubiconcat1` 拼接为 209 MiB 的 `ubi`

## 分区布局

| 分区 | 偏移 | 大小 | 用途 |
|---|---|---|---|
| boot | 0x0 | 2 MiB | 原厂 U-Boot（只读，不写） |
| loader | 0x200000 | 2 MiB | **zwrt-uboot2**（原 mt3 前 2 MiB） |
| ubiconcat0 | 0x400000 | 30 MiB | UBI 第一段 |
| kernel1 | 0x2200000 | 32 MiB | ZWRT FIT 内核槽（Boot system 读固定偏移 **0x3200000** = 原厂 mtd6） |
| others | 0x4200000 | 6 MiB | BootImageNum=0 |
| parameter tags | 0x4800000 | 4 MiB | 参数标签 |
| ubiconcat1 | 0x4c00000 | 0xb300000 | UBI 第二段 |
| GN25L95_datas | 0xff00000 | 1 MiB | 光模块校准 |
| ubi（concat） | 0xd100000 | 209 MiB | ubiconcat0 + ubiconcat1 |

## 启动链

```
原厂 zxboot (boot, 加密, 不动)
  └─ loader (mt3 前 2 MiB) = zwrt-uboot2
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

## 构建

见 [docs/BUILD.md](docs/BUILD.md)。

## 目录

```
src/drivers/sg350h/uboot-glue/   叠加到上游 U-Boot 2026.07 的板级/驱动源码
docs/                            架构 / 启动链 / 构建
```

## 来源与致谢

- 底座：U-Boot 2026.07 上游。
- HTTP 框架与 Web 界面（lwIP httpd / httpd-dhcp、Web failsafe 恢复页框架与 `page.html`、session/recovery/storage 等结构）
  取自 [lyq1996/rtl9617c-uboot](https://github.com/lyq1996/rtl9617c-uboot)，按 SG350H 的 SoC、分区布局与刷机流程适配改写。
- SG350H 驱动（串口/GPIO/pinctrl/NAND/MDIO/NPPT 网络）按 ZWRT 内核驱动源码移植；sysupgrade / UBI / 菜单逻辑为本项目自写。

## 许可

GPL-2.0（继承 U-Boot 与 ZWRT 源码）
