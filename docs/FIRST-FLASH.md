# 免拆机刷入 zwrt-uboot2（原厂固件，使用 zx27913x-uboot2-tools）

适用：**原厂固件未刷过任何第三方 U-Boot 的 SG350H（ZX279133）**。不用 TTL、不用编程器，
在原厂 Linux 里跑配套工具 `zx27913x-uboot2-tools`，通过 Web 页面备份 + 写入 `sg350h_loader_slot.bin`。

> 工具仓库：<https://github.com/LotusBush/zx27913x-uboot2-tools>（Gitea：`jieme/zx27913x-uboot2-tools`）
> 工具当前版本 v1.0.0，SG350H 原厂固件实测通过。

## 原理

- 原厂 `mtd1 boot`（0..2 MiB，加密的原厂 U-Boot）**始终不写**。
- zwrt-uboot2 写入物理 **0x200000 起 2 MiB**（原厂分区表里是 `kernel0` / mt3 的前 2 MiB）。
- 原厂 U-Boot 启动时检查 `others`（mt7）开头的 `BootImageNum=`：必须为 0（A 槽 kernel0）才会加载该槽。
  工具会在写 U-Boot 前读取它，非 0 就原地改写为 `0x00000000`（只改 8 位十六进制值，其它字节保留），无需上传 mt7 镜像。
- 写入前校验镜像格式（ZTE slot 头 + FIT），按 128 KiB 块擦除写入并逐块读回校验。

## 步骤

### 1. 把工具传到设备

原厂固件设备通常没有外网，先在电脑上从 Release / Gitea 下载静态二进制 `zx27913x-uboot-tools`
（单文件，无依赖，aarch64 musl），再用 **U 盘**或 **TFTP** 传进设备：

- **U 盘**：文件拷到 U 盘 → 插到设备 → 挂载后拷到 `/tmp`（如 `cp /mnt/usb/zx27913x-uboot-tools /tmp/zx`，挂载点以实际为准）；
- **TFTP**：电脑开 TFTP 服务（目录放该文件），设备上拉取（示例：`tftp -g -r zx27913x-uboot-tools -l /tmp/zx <电脑IP>`；设备若无 tftp 客户端则用 U 盘）。

```sh
chmod +x /tmp/zx
```

### 2. 自动识别 + 启动 Web

```sh
/tmp/zx
```

终端应显示（识别只看保留分区的物理地址+大小，不看分区数量/顺序）：

```
机型 ZTE ZXHN SG350H (ZX279133) … 闪存 256 MiB … 内核 4.19.136
保留分区 地址+大小 特征命中 5/5（boot@0 kernel1@0x2200000 others@0x4200000 parameter tags@0x4800000 GN25L95@0xff00000）✓
serving sg350h on http://0.0.0.0:3333/  (staging /var/tmp/zx-stage)
```

### 3. 浏览器打开 `http://<设备IP>:3333/`

默认在 **① 备份** 页：

- 逐分区点「下载」保存（建议全部；`boot`、`kernel0`、`others`、`parameter tags` 等）。
- 这是唯一回滚保险，备份完成后再点 **下一步**。

### 4. 刷入 U-Boot

在 **② 刷入 U-Boot** 页：

1. 「U-Boot 镜像」选择 **`sg350h_loader_slot.bin`**（本仓库 Release v1.0 资产）；
2. 确认词输入 `FLASH`；
3. 点「开始刷写」。

日志会依次显示：

```
U-Boot 镜像校验通过（819680 字节：ZTE slot 0x99999999 + FIT）
读取 mt7 BootImageNum = 0x00000000（要求 0x00000000）✓   # 非 0 时自动原地改为 0
… 擦除 0x200000 起 2 MiB → 写入 → 逐块读回校验 …
```

### 5. 重启进入 zwrt-uboot2

重启后由原厂 U-Boot 加载 `0x200000` 的 zwrt-uboot2（5 秒倒计时菜单）。
按住复位 2 秒可进 Web recovery `http://192.168.0.1/`，再在「固件升级」里上传**自编译的 ZWRT**
`zwrt-sg350h-sysupgrade.bin`（官方 ZWRT 固件会覆盖 loader，必须用修改 DTS 的自编译固件，见 README）。

## 回滚（恢复原厂）

- 如有 256 MiB 全量备份：进 zwrt-uboot2 的 Web recovery →「闪存管理」→「整片恢复」上传该 256 MiB 镜像。
  它只跳过前 2 MiB（`mtd1 boot` 原厂 U-Boot），其余 254 MiB 按原物理偏移写回，重启即回到原厂固件。
- 若只是不想用 zwrt-uboot2、还在原厂固件下：备份里的 `kernel0` 分区可写回物理 0x200000 即可。

## 注意

- 需要在原厂 Linux 上有 root 权限（访问 `/dev/mtd*`、`/sys/class/mtd`）。
- 目标分区若被设备 DTS 标为 read-only（无 `MTD_WRITEABLE`），内核会拒绝写打开，工具会明确报错；
  原厂固件与 ZWRT 官方固件的 kernel0 可写。
- 工具不依赖原厂具体内核版本（4.1+ 通用 MTD 接口）；SG350H 原厂 4.19.136 实测通过。
