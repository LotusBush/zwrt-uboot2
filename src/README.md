# zx-uboot 微系统（从 0 构建）

架构（用户定稿，2026-12-17）：
- 软件层 `software/`：tftp / web / dhcp / 分区管理 / 刷机 / 引导 —— 参考提示词里 an758x、rtl9617c 标准第三方 u-boot 框架的功能与界面。
- 驱动层 `drivers/<设备>/`：每个设备独立体系，驱动知识来自 ZWRT 驱动源码。
  - `sg350h/`  (ZX279133)
  - `f7005m3/`
  - `g7615/`   (ZX279132)

旧线（ZWRT 精简魔改）已废弃，保留在 `system/`、`software/`、`package-src/` 仅作参考。
