# G7615 网络驱动重写过程与教训（2026-12-21）

## 结论先行

G7615（ZX279132）的 U-Boot 网络**必须从零照 `immortalwrt-wen` 重写**，
不能套用 SG350H（ZX279133）框架，也不能在旧 ZWRT 框架上反复修补。

本次旧框架改了几百次、反复让用户测试均不通；另一个会话照
`https://github.com/czghzh/immortalwrt-wen` 从零重写，一次成功。
这是事实，必须作为后续设备开发的硬性纪律。

## 正确做法（本次成功路径）

1. **参考项目**：`immortalwrt-wen` 的 in-tree ZX279132 驱动：
   `target/linux/zx279132/files-6.18/drivers/net/ethernet/zte/zx279132_eth.c`
   （约 3100 行）+ `zx279132_eth.h` + `zx279132_np_offload.c`。
2. **新目录**：`src/drivers/g7615/uboot-glue/drivers/net/zx279132_imw/`
   （Kconfig / Makefile / zx279132_imw.c）。完全自包含，只依赖标准头 +
   `configs/g7615-nppt.h`；不引用旧 `zx279132/` 任何文件。
3. **关键根因**：IDM 寄存器必须通过 `nppt + NPPT_IDM_BASE (0x280000)`
   访问（即 `0x19000000 + 0x280000`），**不是** DMA 保留内存
   `G7615_IDM_BASE (0x97400000)`。后者只用于 ring/BP/TX buf。
   写错基址会导致 IDM ring/BP/中断寄存器完全未配置 → 包发不出去。
4. **旧框架处理**：删除 `drivers/net/zx279132/` 下除 `mdio.c` 外的全部文件
   （ge/idm/idm-ring/mcode/route/smac/nppt/tm-lan/tm-core/se/np-runtime/h）。
   `mdio.c` 保留，因为新驱动需要独立 MDIO 总线（`CONFIG_ZX279132_MDIO=y`）。
   `net/Makefile` 只保留 `obj-$(CONFIG_ZX279132_MDIO) += zx279132/mdio.o` +
   `obj-y += zx279132_imw/`；`net/Kconfig` 只 source `zx279132_imw/Kconfig`。
5. **defconfig**：`CONFIG_ZX279132_MDIO=y` + `CONFIG_ZX279132_IMW=y`。

## 构建与验证

- 构建脚本：`scripts/build-g7615.sh`（把 overlay 同步到 `micro/u-boot` 后 make）。
- 成功镜像：`g7615-imw-native-r4-20261221/g7615_micro_ram.uImage`，
  SHA256 `88b18b41e2b925592336fe11b271a77bc73c08a293f8653ac1022a3d70bf1cf4`。
- TFTP 实测（原厂 U-Boot）：
  ```
  setenv ipaddr 192.168.0.1
  setenv serverip 192.168.0.100
  tftp 0x88000000 g7615_micro_ram.uImage
  bootm 0x88000000
  ```
  结果：`done` + `Bytes transferred = 417208 (65db8 hex)`，1.8 MiB/s。

## 坑：加载地址不能用 0x93000000

DTS `reserved-memory` 里 `0x93000000` 是 `woe_reserved`，U-Boot 的 `tftp`
会拒绝覆盖保留内存，报 `TFTP error: trying to overwrite reserved memory...`。
G7615 保留区：`0x8f800000`、`0x91000000`、`0x93000000`、`0x95000000`、
`0x96400000`、`0x97400000`、`0x9ef80000`。**TFTP 下载用 `0x88000000`（非保留区）**。

**关键：TFTP 目标地址 ≠ uImage load/entry 地址**（2026-12-21 血泪教训）：
- TFTP 目标必须是非保留区 `0x88000000`，否则报 `trying to overwrite reserved memory`。
- 但 **uImage 的 load/entry 必须保持 `0x93000000`**（与成功 r2 一致）。`bootm` 会把
  程序从 TFTP 目标搬到 load 地址执行。若把 load/entry 改成 `0x88000000`，bootm 后
  在 `DRAM: 512 MiB` 处 `Synchronous Abort`（Code: 00000000）崩溃——同一份二进制，
  只改 load/entry 就会崩。实测 r2(load=0x93000000) 正常、r5(load=0x88000000) 崩。
- 注意区分：ZWRT 的 kernel2 FIT 是 `bootm 0x88000000#conf@132SG`（FIT 从 0x88000000
  直接引导，这是 ZWRT 文档硬约束），与 U-Boot standalone 镜像的 load/entry 是两回事。

## 给下个设备的纪律

1. 有可跑的参考项目（ZWRT / immortalwrt-wen）时，**从零照抄底层**，
   不要拿另一台设备的框架来套，也不要在跑不通的旧框架上无限修补。
2. 先把网络打通并实测 TFTP `done` + `Bytes transferred`，再谈菜单/web。
3. 编译产物与成功镜像对比：若代码字节一致（仅时间戳差异），说明改动无副作用。
4. 加载地址先查 DTS `reserved-memory`，避开保留区。
5. 网络不通时不要拿"外面能 ping 进来"当证据；U-Boot 网络是调用时才启动。
