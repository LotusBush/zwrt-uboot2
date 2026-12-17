# zwrt-uboot 架构设计（2026-12-17 定稿）

## 定位
用"极致精简的 ZWRT Linux"当底层系统，上面跑自建软件层，"模拟"标准第三方 u-boot 的
引导+恢复能力（TTL 菜单 / tftp / web 刷机 / dhcp / 命令行），最终放在 SG350H 的 kernel0，
由原厂 zxboot（加密不可动）引导；进去后由本系统全权接管：重建 UBI、刷自编译 ZWRT，最后 boot 到 UBI 系统起始地址。全程 BootImageNum=0，不切槽。

## 两层架构
```
zx-uboot
├── 软件层 (software/)         —— 删除 LuCI，自建：
│   ├── 极致 TTL 菜单           （串口启动菜单：进系统/web刷机/命令行）
│   ├── tftp 服务               （u-boot 必备：接收/发送镜像）
│   ├── dhcp 服务               （给对端分配地址）
│   ├── web 刷机页              （仿标准 u-boot 风格，参考 sg350h-bootweb/web）
│   └── 刷写/分区管理 CLI        （mtd/nandwrite/重建 UBI）
└── 底层系统 (system/)          —— ZWRT Linux 极致精简：
    ├── 内核：只留 基本网络(内部 GE lan2/3/4) + NAND 写盘 + 串口 + tmpfs
    │         去掉：PON/NPU offload/WiFi/VPN/USB海量存储/加密加速等
    └── rootfs：busybox + 网络工具 + mtd/nandwrite/ubiformat + 自建软件层
```

## 设计原则（严谨，避免重复踩坑）
- **底层网络驱动直接用 ZWRT 现成的**（SG350H 已验证完美运行），不重写 U-Boot 底层。
- **内核 / rootfs 极致精简**：目标把 kernel0 镜像压到最小，把 32MiB kernel0 槽的余量让给 UBI。
- **zxboot 镜像契约**（必须逐字段对，否则不引导）：
  - 480B(0x1e0) 厂商头 magic `99999999 44444444 55555555 aaaaaaaa` + 标准 FIT
  - FIT: kernel-1(load/entry=0x80200000) + initrd-1 + fdt-1, config=`conf@00080002`
  - 封装: `scripts/mkits.sh -a 0x80200000 -e 0x80200000 -c conf@00080002` → `mkimage -f`
    → `zte-onu-mkfw.py --slot-size 0x2000000`（注意 -a/-e 必须带 0x 前缀）
- **上一版失败教训**：在完整 OpenWrt 上删包（19.7→16.7MiB）不算精简，仍带整套 LuCI；
  且删包误伤导致 `/init` error -2 panic。本版从零构建最小系统，不用删包法。

## 实现路线（待细化）
1. system/: 基于 ZWRT 构建系统，做一个 minimal target（精简内核 config + 最小 rootfs）
2. software/: 移植/重写 TTL 菜单 + web 刷机页 + tftp/dhcp 服务
3. src/: 打包脚本（cpio → FIT → zxboot 头），产物 = kernel0 镜像
4. 验证：tftp bootm（不写 NAND）→ TTL 菜单/web/网络 → 再谈写 kernel0

## 参考
- `reference/sg350h-bootweb/`：web UI + 刷机后端（C），仿其页面风格
- `reference/uboot-2025.01/`：标准 u-boot 命令/协议层参考
- `../openwrt/ZWRT-mainline/`：底层系统基石（网络/闪存驱动源码）
