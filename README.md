# zwrt-uboot — ZWRT 精简魔改"模拟 u-boot"系统

目标：用极致精简的 ZWRT Linux 做底层系统，替换/等价第三方 u-boot 角色。
SG350H (ZX279133)，kernel0 引导，最终可用于替换原厂封闭 u-boot 的引导+恢复能力。

## 架构
```
zx-uboot
├─ 软件层：删除 LuCI；自建极致 TTL 菜单 + tftp/web/dhcp 等 u-boot 必备软件
└─ 底层系统：zwrt linux 极致精简（只留基本网络 + 写盘能力）
```

## 目录
- `system/`  底层系统：精简 ZWRT Linux 内核 + rootfs 构建
- `software/` 软件层：TTL 菜单、web 刷机页(仿 u-boot)、tftp/dhcp
- `docs/`    设计/刷机契约/分区布局
- `src/`     源码与打包脚本

## 基石
- `../openwrt/ZWRT/`        官方上游基石线
- `../openwrt/ZWRT-mainline/` 我们的分支
