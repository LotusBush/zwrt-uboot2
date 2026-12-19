# 启动链与分区

## 启动链

```
原厂 zxboot (mtd1 boot / 0x0, 2 MiB, 加密, 永远不写)
  └─ 读 kernel0 槽（0x200000 起 2 MiB 之类）→ 发现我们的 loader（ZTE slot 头 + FIT）
        └─ zwrt-uboot2 (loader 分区, 0x200000, 2 MiB)
              ├─ 5 秒倒计时（任意键停菜单）
              ├─ 按住复位 2 秒 → Web recovery（HTTP）
              ├─ Boot system → 读 kernel1 FIT（固定 0x2200000）→ bootm → ZWRT
              ├─ Command line → U-Boot 命令行
              └─ Reboot
```

## 分区布局

| 分区 | 偏移 | 大小 | 用途 |
|---|---|---|---|
| boot | 0x0 | 2 MiB | 原厂 U-Boot（只读） |
| loader | 0x200000 | 2 MiB | zwrt-uboot2（mt3 前 2 MiB） |
| ubiconcat0 | 0x400000 | 30 MiB | UBI 第一段 |
| kernel1 | 0x2200000 | 32 MiB | ZWRT FIT 内核槽（Boot system 读 0x2200000） |
| others | 0x4200000 | 6 MiB | BootImageNum=0 |
| parameter tags | 0x4800000 | 4 MiB | 参数标签 |
| ubiconcat1 | 0x4c00000 | 0xb300000 | UBI 第二段 |
| GN25L95_datas | 0xff00000 | 1 MiB | 光模块校准 |
| ubi（concat） | 0xd100000 | 209 MiB | ubiconcat0 + ubiconcat1 |

> 原厂布局: mtd1 boot 2M / mtd2 parameter 4M / mtd3 kernel0 32M / mtd4 middleware 4M /
> mtd5 usercfg 8M / mtd6 kernel1 32M（原厂布局 @0x3200000；ZWRT 布局 kernel1 @0x2200000）/ mtd7 others 6M / mtd8..mtd14 …
> ZWRT 布局把 kernel0 余量等并成 ubiconcat0/ubiconcat1（UBI）。
> Boot system 读 kernel1 用固定偏移 0x2200000（与 ZWRT-mainline DTS 的 kernel1 分区一致）。

## 启动流程细节

1. **倒计时 5 秒**（`zx_boot_menu`）
   - 任意键 → 停倒计时，进入菜单（上下键 + 回车 / 直接按数字）
   - 无按键 → 自动 `Boot system`
2. **复位键**
   - gpio0.0，低有效；按住 ≥ 2 秒（`ZX_RESET_HOLD_MS`）→ 直接进入 Web recovery
   - 进入 Web recovery 前：9 个面板灯全闪 5 秒（每 200ms 亮/灭交替）
   - 5 秒后：非电源灯恢复原 pinmux 并清方向位（交还 PHY/硬件）；电源灯保持常亮
3. **Boot system**（`zx_boot_system`）
   - 读 kernel1 固定偏移 0x2200000 第一页
   - 校验 ZTE slot 头 `99999999 44444444 55555555 aaaaaaaa` + FIT magic `d00dfeed` @0x1e0
   - `fdt_totalsize` → 分块读 FIT 到 RAM → `bootm` → ZWRT
4. **Web recovery**（`zx_mode_web` → `rtk_web_failsafe_start`）
   - DHCP server：192.168.0.100–192.168.0.199，本机 192.168.0.1
   - 页面功能：sysupgrade 上传、U-Boot loader 上传、备份、UBI 管理

## ⚠️ ZWRT 固件兼容性

**ZWRT 官方编译版不兼容，刷入后会覆写我们的 U-Boot（loader）。**
官方 DTS 把 `0x200000` 起 32 MiB 视为 `ubiconcat0`（UBI），启动后内核 UBI 会擦写 `0x200000..0x400000` 的 loader。
必须使用改过 DTS 的自编译固件：

- 新增 `partition@200000 { label = "loader"; reg = <0x00200000 0x00200000>; read-only; };`
- `ubiconcat0` 改 `partition@400000`、`reg = <0x00400000 0x01e00000>`（30 MiB）
- `ubi` 的 `linux,ubi` reg 由 `<0x00000000 0x0d300000>` 改为 `<0x00000000 0x0d100000>`（parallel + spi 两处）
- `spi_ubiconcat0` 同样改 `@400000`

（DTS 路径：`target/linux/zte/files/arch/arm64/boot/dts/zte/zx279133-star-sg350h.dts`）

## 刷写安全

- sysupgrade 必须全校验通过才擦写：`CONTROL` 里 `BOARD=star_sg350h`、kernel slot 头/FIT/CRC/DTB tag、root `hsqs`、容量
- 写入按擦除块逐块写，kernel/root 补 0xff 对齐
- 更新 U-Boot 只写 loader（0x200000..0x400000），不碰 kernel1 / UBI
