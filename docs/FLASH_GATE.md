# g7615-loader 刷写门控与退路红线

## 1. 红线：必须留退路

G7615（ZX279132，ZTE 原厂加密引导）的 loader 是靠**覆写原厂 U-Boot 的明文 env 块**
（0x280000，128KiB）来维持自启动的：

```
原厂 BootROM → 原厂加密 U-Boot（CBC decrypt / RSA verify / decry kernel...）
  → 读明文 env → bootcmd → nand read 0x8e000000 0x320000 0xaa800 → bootm 我们的 loader
  → 我们的 loader 引导 ZWRT FIT
```

如果在 `decry kernel...` 阶段到我们的 loader 执行 env 覆写之间**断电**，本次 env
覆写未生效（或原厂 U-Boot 在 decry kernel 阶段把 env 修正还原），下一次启动会
按原厂 bootcmd 进入**原厂系统**。

因此：

- **原厂系统所在的一切分区绝不可被占用、破坏**，否则上述回退会变成"假砖"，
  只能拆机接 TTL 救回。
- 宁可减少 OpenWrt 可用空间，也必须保留原厂系统完整，保证覆写失败时仍可
  **免拆机**重新刷回我们的 loader。
- 这条是硬红线，任何功能（sysupgrade / mtd 还原 / 整片还原 / UBI 重建）都不得绕过。

## 2. ZWRT 官方默认分区（256MiB SPI-NAND）

来源：`ZWRT-mainline/target/linux/zte/files/arch/arm64/boot/dts/zte/zx279132-zte-g7615.dts`

| 分区 | 偏移 | 大小 | 属性 | 说明 |
|---|---|---|---|---|
| u-boot | 0x0000000 | 3M | `read-only` | 原厂加密 U-Boot |
| others | 0x0300000 | 2M | `read-only` | 含 loader 槽 0x320000 |
| parameter tags | 0x0500000 | 2M | `read-only` | 原厂参数标签 |
| wlan | 0x0700000 | 2M | `read-only` | 无线校准 |
| usercfg | 0x0900000 | 8M | `read-only` | 原厂用户配置 |
| preplugin | 0x1100000 | 6M | `read-only` | 原厂预置插件 |
| oem_kernel1 | 0x1700000 | 48M | `read-only` | 原厂内核槽 1 |
| oem_kernel2 | 0x4700000 | 48M | `read-only` | 原厂内核槽 2 |
| **kernel** | **0x07700000** | **8M** | 可写 | 裸 64-bit FIT（`conf@132SG`） |
| **ubi** | **0x07f00000** | **128M** | 可写 | `compatible = "linux,ubi"`，动态 `rootfs` + `rootfs_data` |
| bbt_reserved | 0xff00000 | 1M | `read-only` | 坏块表保留 |

**允许写入的区域只有两个**：`0x7700000` 起 8M（kernel）和 `0x7f00000` 起 128M
（ubi）。其余全部不可动。这样刷完 OpenWrt 后可用空间较少，但原厂系统完整保留。

## 3. 刷入门控实现

### 3.1 规则

按**固件 DTB 的 `read-only` 属性**判定，不写死偏移：

- 解析 DTB `/partitions` 节点下每个 `partition@*` 的 `label`、`reg`、`compatible`、
  `read-only`。
- 一次写入范围 `[off, off+size)` 必须**完全落在某个未标 `read-only` 的分区内**，
  且**与任何 `read-only` 分区无交集**，否则拒绝。
- **保守布局硬边界**：除此之外还强制 `0x7700000 <= off` 且 `off+size <= 0xff00000`，
  即即便某个固件 DTB 漏标 `read-only`，也不可能写到 `0x7700000` 以下的原厂区
  （u-boot/校准/oem_kernel1/2）或 `bbt_reserved`。底层 `is_writable_block()`
  对 ZX279132 也同步收紧到同一区间（外加 env 块与本 loader 槽）。
- DTB 无法解析、分区表为空、范围越界 → **fail closed（一律拒绝）**。

相关代码：

- `src/g7615/ubi_flash.c`：`su_parse_parts()`、`su_gate_range()`、`su_scan_dtb()`
- `src/g7615/webapi.c`：`load_current_dtb()`、`gate_current()`、`find_current_ubi()`

### 3.2 各写入路径的门控来源

| 写入操作 | DTB 来源 | 门控行为 |
|---|---|---|
| `sysupgrade` | **待刷固件** kernel FIT 里的 fdt | 内核槽与 UBI 范围都过 `su_gate_range()`；写 kernel FIT 到内核槽，rootfs 合成 UBI 写 UBI 区 |
| `mtd` 分区还原 | **当前已装固件** kernel FIT 的 fdt | 按分区表偏移/大小过 `gate_current()`；命中只读分区拒绝 |
| `nand` 整片还原 | 当前固件 DTB | 整片 0..256M 必然触碰只读分区，一律拒绝 |
| `ubi-rebuild` | 当前固件 DTB | 从当前 kernel FIT 的 DTB 取 UBI 范围，过 `gate_current()` 后重建；读不到则拒绝 |
| `uboot`（loader 更新） | 不适用 | **唯一例外**：只写 `board.loader_phys..+loader_max`（0x320000 起 1.9M），即我们自己的 loader 槽位；加载失败时原厂 bootcmd 的 `run bootcmd_orig` 仍能进原厂系统 |

### 3.3 动态适配

- **启动（固定地址，不做多槽探测）**：按保守布局固定从 `0x7700000`
  （`board.fit_phys`）读取裸 FIT。启动时先 `fit_has_system()` 检查该地址：
  菜单与 5 秒倒计时照常显示；倒计时结束（或手动选 `[0] Boot system`）读取
  `0x7700000`，若无有效 FIT（magic `d00dfeed` + 大小合法），**不 halt，直接进入
  Web 恢复模式**（`http://192.168.0.1/`）。此前探测 `kernel1`/`kernel2` 的逻辑
  建立在破坏原厂分区的基础上，已取消。
- **sysupgrade**：解析固件 kernel FIT 的 fdt → `compatible="linux,ubi"` 得到 UBI
  范围，`label` 以 `kernel` 开头且非 UBI 的分区得到内核槽；按该布局写入，再过门控。
- **ubi-rebuild**：读当前 kernel FIT 的 DTB 得 UBI 范围，按该范围重建。
- **ram**：上传的镜像直接当 FIT 引导（`fit_boot_ram()`），不写 flash。

刷写/UBI 范围仍按固件 DTB 动态解析（配合 `read-only` 门控），但启动地址固定
`0x7700000`：要换新布局须同步修改 `board.c` 的 `fit_phys`，并把内核 FIT 放在
该地址。

## 4. 退路操作流程

1. 刷机或 env 覆写失败、断电后，若回到原厂系统：原厂分区、校准数据、
   oem_kernel1/2 均完好，直接进原厂 U-Boot / 原厂系统。
2. 在原厂环境下按原厂 U-Boot 命令重新 `tftp` 载入我们的 loader 并写入
   `0x320000`，按 `board` 的 env 模板写入 env 块，即可免拆机恢复。
3. 若 loader 更新失败但 env 正常，原厂 `bootcmd` 中 `bootm 我们的 loader`
   之后仍有 `run bootcmd_orig` 兜底，会继续引导原厂系统。

## 5. 编译与发布

```
cd src && make                          # G7615 OEM（含 env 块控制）
cd src && make CFLAGS="... -DBOARD_GENERIC"   # 第三方设备（无 env 块）
```

镜像 `src/g7615/loader.uImage` 为裸机 standalone（uImage 封装），由原厂 U-Boot 通过
`tftp 0x88000000 ...` + `bootm 0x88000000` 加载运行。

## 6. 依赖与来源

- HTTP/Web 框架与静态页面来自 `https://github.com/lyq1996/rtl9617c-uboot`
  （原 page.html 内嵌于 `src/g7615/page_data.h`，功能由 `/api/*` 实现，协议 3）。
- FIT/DTB 解析与 gzip 解压来自 U-Boot zlib 移植（`src/g7615/zlib/`）。

## 7. Web 恢复模式启动时序（实机验证 2026-12-22）

阶段时间戳实测（G7615 OEM，静态 IP 192.168.0.100，LAN3）：

- loader 启动到 UBI 状态扫描完成：约 641 ms
- LAN3 link up：约 687 ms；eth 初始化完成：690 ms

曾出现偶发 50 秒网络不通：我们这边 690 ms 已就绪，但 Windows 直到 53.5 s
才发出首个 ARP 请求。根因是 OEM U-Boot 留下的 GEPHY 未处于 power-down 时，
本地 PHY 寄存器会提前报 link up，而远端网卡尚未完成自协商。
修复：`zx_eth_hw_init()` 末尾无条件对 4 个 GEPHY 清 PDOWN + 置 BMCR_ANRESTART
（写 0x1200），延时 300 ms 再轮询，强制双方重新完成一次干净的链路训练；
并配合 100 ms PHY 轮询、每轮 TCP 发送泵、link up 时主动发免费 ARP
（192.168.0.1 -> 本 MAC）预热静态 IP 主机的 ARP 缓存。
修复后连续测试两次均快速互通。

注意：`SOC_ZX279132` 的网卡底层实现在 `src/g7615/eth_zx279132_hw.h`，
`src/g7615/eth_httpd.c` 中 `#else` 分支的 `phy_poll_once`/`zx_eth_hw_init`/`eth_tx_send`
不参与编译；Makefile 已加 `HEADERS := $(wildcard *.h)` 依赖，改头文件会自动重编。
