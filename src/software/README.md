# 软件层（web failsafe 移植计划）

## 参考：rtl9617c-uboot `board/realtek/failsafe`（U-Boot 2026 + lwIP）
文件：page.html(56KB) / service.c(23KB) / session.c(17KB) / recovery.c / storage.c /
backup.c / fip.c / led.c / failsafe.c / desc.h / failsafe.h / storage.h / service.h / session.h / recovery.h
网络栈：`net/lwip/{httpd.c,httpd-dhcp.c,dhcp.c,tftp.c,dns.c,wget.c}`，需 `CONFIG_NET_LWIP` + `CMD_HTTPD`。
当前 micro `.config` 是 `NET_LEGACY`，需切到 `NET_LWIP`。

## 需要为 zx279133 实现的平台接口（替换 realtek 版）
- `rtk_board_desc()`：name/version/ports + 灯、reset 键（gpio0.0 低有效）
- `rtk_recovery_layout()`：分区/卷（我们的布局：boot mtd1 不动、kernel0=mtd3 精简系统、kernel1=mtd6 ZWRT FIT、others=mtd7、ubi）
- `rtk_boot_layout()`：ubi_part / firmware_volume / overlay_volume
- `rtk_board_reset_held()/rtk_board_reset_latch()/rtk_board_failsafe_spy()`：用 DM_GPIO 读 gpio0.0
- 灯：rtk_board_leds* / rtk_board_boot_beat/leds（可用 GPIO LED 简化或留空）
- 存储：rtk_mtd_read/write、rtk_ubi_*（U-Boot 有 CMD_UBI / ubi 命令，或用 mtd/nand 直接读写）
- 启动/刷写：rtk_install_boot / rtk_fip_parse / rtk_loader_parse 等 → 换 ZTE 0x99999999 槽格式（480B 头 + FIT）

## 步骤
1. 开 `CONFIG_NET_LWIP=y` + `CONFIG_CMD_HTTPD=y`，确认 lwIP httpd 在 sg350h 上能编过
2. 新建 `board/star/sg350h/failsafe/`：拷 page.html + service/session/recovery 逻辑，写 zx279133 平台层
3. defconfig 加 `CONFIG_RTK_WEB_FAILSAFE=y` 等
4. 编译 → RAM 验证：起 web 192.168.1.1
