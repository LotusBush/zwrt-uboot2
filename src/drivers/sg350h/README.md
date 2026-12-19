# SG350H (ZX279133) 驱动层 — 事实清单（来源：ZWRT 驱动源码 patches-7.3 + DTS）

## 设备标识
- DTS compatible: `star,sg350h` / `zte,sg351-sg350-v1.1` / `zte,zx279133`
- 串口: pl011（`serial@10d0d000`，patch 220 加 zx279133 支持）

## 网络（核心）
- 硬件：NPPT `ethernet@19000000`（`compatible = "zte,zx279133-nppt"`），走 IDM/SE/SSCH 数据通路
- 端口拓扑（patch 405 `zx279133-ge.c`）：
  | 网口 | port reg | port_idx | SMAC | HW port | PHY (MDIO) |
  |------|----------|----------|------|---------|------------|
  | lan1 | 3 | 0 | SMAC3 | 4 | MDIO1 PHY 7 (GPY211C, 2.5G) |
  | lan2 | 2 | 1 | SMAC2 | 3 | MDIO0 PHY 12 |
  | lan3 | 1 | 2 | SMAC1 | 2 | MDIO0 PHY 11 |
  | lan4 | 0 | 3 | SMAC0 | 1 | MDIO0 PHY 10 |
- MDIO: `mdio0@14f01000`、`mdio1@14f02000`（patch 260 加 ZX279133 MDIO 控制器 + ZX279051 PHY）
- PHY 初始化（厂商 phy_zxicge_init）: `phy_write(0x17, 0x2448)`、`phy_write(0x15, 0)`、BMCR 清 PDOWN + ANENABLE + ANRESTART
- 端口驱动通过 `zx279133_lan_service` ops 调 NPPT 核心：sg351_ge_register/open/stop/xmit/link_up/link_down/rx_mode/vlan_update/unregister
- NPPT 核心驱动在 patches：320(接口/头) / 330(datapath: idm/mac/main/netdev/tm) / 340(tables) / 350(host) / 360(qos) / 370(rule-api) / 380(fnoffload) / 390(lan-conduit) — 合计约 2.4 万行
- 参考：arch 内 `zx279133_hw.c` 旧移植（archive/zx27913x-uboot-old）只跑通 PPU/ring 初始化链，ARP 未通；本次按 ZWRT 源重写

## NAND（patch 262）
- `nand-controller@1000000`，compatible `zxic,zx-denali-nand` + `denali,denali-nand-dt`
- reg: `denali_reg` 0x01000000 size 0x80000；`nand_data` 0x01080000 size 0x80000
- 时钟: nand_wclk 25MHz、nand_xclk 100MHz、nand_ecc_clk 100MHz
- 单 bank PIO（`DENALI_CAP_NO_DMA`），ECC 自动匹配 bootloader 4-bit/512B（`denali_zte_adapt_ecc`）
- 分区（DTS fixed-partitions）：boot@0 2M(ro)、loader@0x200000 2M(read-only，zwrt-uboot2)、ubiconcat0@0x400000 30M、kernel1 …（ZWRT 内核 DTS 必须同步该布局，官方版会覆写 loader）

## GPIO / pinctrl
- `gpio0/gpio1/gpio2`（patch 120）；pinctrl（patch 110）
- RESET 键 = gpio0.0，低有效（DTS gpio-keys）

## 来源与参考
- HTTP 框架与 Web 界面取自 [lyq1996/rtl9617c-uboot](https://github.com/lyq1996/rtl9617c-uboot)：`net/lwip/{httpd.c,httpd-dhcp.c,dhcp.c,tftp.c,dns.c,wget.c}` 及 failsafe 恢复页框架 / `page.html`，按 SG350H 适配改写。
- 其他标准第三方 u-boot 参考：an758x uboot（`board/airoha/an7581/*`、`drivers/net/airoha_eth.c`）。
