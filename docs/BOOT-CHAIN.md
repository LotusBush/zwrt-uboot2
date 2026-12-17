# SG350H 启动链与刷机流程（用户确认版，2026-12-17）

## 原厂分区布局（15 分区，mtd1 boot 绝对不动）
```
mtd1  boot         2M   原厂 U-Boot（加密，绝不写）
mtd2  parameter    4M   参数标签
mtd3  kernel0     32M   A 槽内核 —— 我们写极简恢复系统（第三方 u-boot 角色）
mtd4  middleware   4M
mtd5  usercfg      8M
mtd6  kernel1     32M   B 槽内核，原厂兜底
mtd7  others       6M   BootImageNum 启动标记（=0）
mtd8..mtd14        ...  wlan/phoneapp/osgi/plugin/GN25L95
```

## 启动链（权威，不要再"切槽/kexec/bootcmd"臆想）
```
原厂 zxboot (mtd1, 加密, 不动)
  └─ BootImageNum=0 → 先试 mtd3/kernel0
        └─ 我们的极简恢复系统（Linux initramfs: 网络 + Web + 分区管理 + 刷写）
              └─ boot 到 UBI 系统起始地址 → 真正的 ZWRT
```
- **BootImageNum 全程 =0，不动**。zxboot 默认先扫 kernel0 的 `0x99999999` FIT，
  合法就引导它（我们的极简系统）。
- **没有"切槽"**：不改 BootImageNum、不改 bootcmd、不 kexec 到 kernel1 FIT。
- 极简系统最终 **boot 到 UBI 系统起始地址**（ZWRT rootfs 在重建后的 UBI 卷里）。
  具体 boot 目标（UBI 卷/地址）按 ZWRT 布局接线，待实现。

## 刷机流程（对齐原厂过渡固件流程）
```
原厂: 写过渡固件到 mtd3 → 中间固件重建 UBI(收集可用空间) → 刷正常 ZWRT
我们: 写精简固件到 mtd3 → 重启进精简(第一次重建 UBI 收集空间) → 刷自编译 ZWRT
```
关键点：第一次进极简系统时要重建 UBI——把 kernel0 余量 + 其他分区拼成 UBI，
和 ZWRT 官方布局一致。重建脚本参考 `05_zte_ubi_overlay_prepare` 及刷机教程里的过渡固件。

## ZWRT 当前分区布局（实机，8 分区 —— 重建 UBI 后）
```
mtd0 boot 2M        (原 mtd1, 加密不动)
mtd2 kernel1 32M    (原 mtd6, 装 ZWRT FIT)
mtd3 others 6M      (原 mtd7, BootImageNum=0)
mtd1/mtd5 ubiconcat0/1 → 拼成 mtd7 ubi 211M (rootfs + rootfs_data)
mtd6 GN25L95_datas
```
注意：重建 UBI 后 kernel0 空间被并入 UBI，但我们保留极简系统在 kernel0 前段，
其余按 ZWRT 官方划分 UBI。

## 镜像契约（已验证部分）
- 480B(0x1e0) 厂商头 magic `99999999 44444444 55555555 aaaaaaaa` + 标准 FIT
- FIT: kernel-1(load/entry=0x80200000) + initrd-1 + fdt-1, config=`conf@00080002`
- 封装: `zte-onu-mkfw.py --slot-size 0x2000000`
- 上一版删包镜像 tftp bootm 已验证内核能起来（Linux 7.3.x 到 Run /init）

## 待实现 / 待确认
- 极简系统如何 boot 到 UBI 系统起始地址：具体 UBI 卷名 / kernel 加载地址 / bootm 参数。
- 第一次进极简系统的 UBI 重建脚本（收集 kernel0 余量 + 其他分区）。
- 这些按 ZWRT 官方过渡固件流程对齐，不臆造。
