# 使用手册（2026-12-21）

本仓库产出的是**设备上的第二个 U-Boot**（原厂 U-Boot 加密不可改，只在原厂启动链里加载我们的 loader）。
每个机型一套自包含镜像与流程，互不通用。

## 镜像清单

| 机型 | 内存版（TFTP 测试用） | 写入版（刷入用） | 下载 |
|---|---|---|---|
| SG350H | `sg350h_micro_ram.uImage` | `sg350h_loader_slot.bin` | GitHub/Gitea Releases |
| G7615 | `g7615_micro_ram.uImage` | `g7615_loader_slot.bin`（开发中） | `http://10.16.1.10:8090/g7615-*/` |

内存版只跑 RAM 不写 flash；写入版刷进 loader 分区（SG350H 0x200000；G7615 kernel1 前 2 MiB 0x1700000）。

## SG350H（ZX279133）

### 内存版测试（原厂 U-Boot 命令行）

```
setenv ipaddr 192.168.0.1
setenv netmask 255.255.255.0
setenv serverip 192.168.0.100
tftpboot 0x93000000 sg350h_micro_ram.uImage
bootm 0x93000000
```

### 启动菜单（5 秒倒计时）

- `0 Boot system` — 读 kernel1 FIT（固定 0x2200000）→ bootm → ZWRT
- `1 Web recovery` — HTTP 恢复页（`http://192.168.0.1/`）
- `2 Command line` — U-Boot 命令行
- `3 Reboot`
- 任意键停倒计时；上下键 + 回车 / 数字 0-3 直选；按住复位键 2 秒直达 Web recovery。
- Boot system 失败自动进 Web recovery（首次刷入、还没刷 ZWRT 系统时）。

### Web recovery

DHCP 自动分配 192.168.0.100-199，本机 192.168.0.1。浏览器打开 `http://192.168.0.1/`：
上传 ZWRT sysupgrade（**必须自编译版**，官方版会覆盖 loader，见 `BOOT-CHAIN.md`）、上传 U-Boot loader、备份、UBI 重建。

### 免拆机刷入

原厂 Linux 下运行 `zx27913x-uboot2-tools`（见 `FIRST-FLASH.md`）。

## G7615（ZX279132）

### 内存版测试（原厂 U-Boot 命令行）

```
setenv ipaddr 192.168.0.1
setenv serverip 192.168.0.100
tftp 0x88000000 g7615_micro_ram.uImage
bootm 0x88000000
```

注意：**TFTP 目标用 `0x88000000`**（后者 `0x93000000` 是 DTS `woe_reserved` 保留区，会报
`TFTP error: trying to overwrite reserved memory`）。但 **uImage 的 load/entry 是 `0x93000000`**，
`bootm` 会自动把程序搬到那里执行，不要改。原厂 U-Boot 只有 `tftp`，没有 `tftpboot`。

成功标志：`done` + `Bytes transferred = 417208 (65db8 hex)`，约 1.8 MiB/s，进入 `ZXIC>`。

### 启动菜单（5 秒倒计时）

- `0 Boot system` — 读 kernel2 固定偏移 `0x04700000` 的 raw 64-bit FIT 到 `0x88000000`，
  `bootm 0x88000000#conf@132SG`（硬约束，见 `G7615.md`）
- `1 Web recovery` — HTTP 恢复（开发中）
- `2 Command line` — U-Boot 命令行
- `3 Reboot`
- 按住复位键 2 秒直达 Web recovery。

### 硬约束（不可改）

1. **必须 64-bit FIT + `#conf@132SG`**：G7615 原厂 U-Boot 忽略 `#address-cells=<1>`，强制 64-bit 读 load/entry；
   混用其他 ZX279133 机型的 FIT 会触发 `do_sync exception`。
2. **env 块控制**：原厂 U-Boot 控制入口是 u-boot 分区明文 env 块（0x280000，128 KiB，CRC32 LE），
   只允许改这块；u-boot 分区其余字节绝不碰。
3. **NAND 是 SFC SPI-NAND**（不是 SG350H 的并行 Denali）。

### 写入版与工具（进行中）

loader slot 打包、env 块改写工具、G7615 分区 Web 恢复流程按 `G7615.md` 布局另写（开发中）。

## 通用原则

- 用户只执行测试；助手负责镜像、推送调试机、给完整可复制命令。
- 网络是否通以 TFTP `done` + `Bytes transferred` 为准，不看"外面能 ping 进来"（U-Boot 网络调用时才启动）。
- 网段固定 `192.168.0.1`（设备）/ `192.168.0.100`（TFTP 服务器）。
- 发布前必须通过 `scripts/build-all.sh` 全机型回归（见 `BUILD.md`）。
