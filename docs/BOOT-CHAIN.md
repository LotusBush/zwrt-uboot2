# SG350H 启动链与切槽机制（权威：ZWRT DTS + bootweb 真机验证）

## 原厂 zxboot 行为（SG350H DTS zx279133-star-sg350h.dts:205 注释）
- zxboot 先扫 kernel0 (mtd3 区, 原厂布局) 的 `0x99999999` magic。
- 若是合法 0x99999999 FIT → 引导它；遇到 UBI# 则跳过。
- 最终引导 kernel1 @ 0x02200000，**与 BootImageNum 取值无关**（DTS 原话：
  "boots kernel1 regardless of BootImageNum"）。

## 我们的布局（链式引导）
- kernel0 (32MiB @0x200000) = 我们的精简恢复系统，`0x99999999` 头 + FIT，
  load/entry=0x80200000, config=conf@00080002，zxboot 自动引导。
- kernel1 (32MiB @0x2200000) = ZWRT 正式系统。
- kernel0 前段放系统，余量并入 UBI（与 ZWRT zxboot-ubi 划分一致）。

## 进 ZWRT 的切槽方式（待定，需板测）
- 方案1：TTL 菜单选"进系统" → 改 bootcmd 指向 kernel1（bootweb 验证过 fw_setenv 方式）。
- 方案2：破坏/替换 kernel0 的 0x99999999 头让 zxboot 跳过 → 引导 kernel1。
- BootImageNum tag 在 others @+0 是文本 "UpModeInfo=...,BootImageNum=0x00000000,..."，
  bootweb WORKLOG 明确其路径不写 BootImageNum（写它在另一个函数，属安全模式侧）。

## 已验证封装契约
见 ARCHITECTURE.md：0x1e0 头 + FIT，-a/-e 带 0x 前缀，zte-onu-mkfw.py --slot-size 0x2000000。
上一版精简镜像 tftp bootm 已能把内核跑起来（Linux 7.3.4 完整启动到 init），
说明 FIT/load/config/驱动全对，只差软件层 init（本次从零重建解决）。
