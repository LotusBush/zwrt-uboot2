# 构建

## 前置

- 上游 U-Boot 2026.07 源码树
- 工具链：`aarch64-openwrt-linux-gcc` 14.3（OpenWrt toolchain）
- PPU 镜像：`zx279133-npu.bin`（来自 ZWRT 固件树）——通过 `SG350H_PPU_FILE` 传入（嵌入 board/star/sg350h/ppu-image.S）
- 本仓库 `src/drivers/sg350h/uboot-glue/` 叠加到 U-Boot 树（路径一一对应）

## 1. 叠加源码

把 `src/drivers/sg350h/uboot-glue/` 里的文件按路径拷进 U-Boot 源码树（同路径覆盖/新增）。
`micro/u-boot/` 为本地完整源码树（gitignored）。

## 2. 编译

```sh
export PATH=<toolchain>/bin:$PATH
unset CC
export CROSS_COMPILE=aarch64-openwrt-linux-
export ARCH=arm

cd micro/u-boot
make sg350h_ram_defconfig O=<build_dir>
make olddefconfig O=<build_dir>
make -j50 SG350H_PPU_FILE=<path>/zx279133-npu.bin O=<build_dir>
```

产物：`<build_dir>/u-boot.bin`、`<build_dir>/u-boot.dtb`（约 790 KiB 的 uImage）。

## 3. 内存版镜像（sg350h_micro_ram.uImage）

```sh
<build>/tools/mkimage -A arm64 -O u-boot -T standalone -C none \
  -a 0x93000000 -e 0x93000000 -n "sg350h-micro" \
  -d <build>/u-boot.bin sg350h_micro_ram.uImage
```

## 4. 写入版 loader（sg350h_loader_slot.bin）

ZTE slot（0x1e0 字节厂商头 + FIT）封装：

1. `mkimage -f loader.its loader.fit`，其中：
   - kernel-1 = u-boot.bin，load/entry 0x93000000，type kernel，arch arm64，compression none，crc32
   - fdt-1 = u-boot.dtb，type flat_dt，crc32
   - configurations default = conf@00080002
2. `python3 <ZWRT>/target/linux/zte/mkfw/zte-onu-mkfw.py loader.fit sg350h_loader_slot.bin -v V1.0.0 -p "SG350H micro U-Boot"`

## 5. ZWRT 固件（必须自编译）

**官方 ZWRT 固件不兼容**：其 DTS `ubiconcat0` 从 `0x200000` 起 32 MiB，会把 loader 区当 UBI 擦写，覆盖 zwrt-uboot2。
需按 `docs/BOOT-CHAIN.md` 的「ZWRT 固件兼容性」改 `zx279133-star-sg350h.dts`（新增 loader@0x200000 2 MiB read-only、
ubiconcat0@0x400000 0x1e00000、ubi concat 0xd100000、spi 同步），然后在 ZWRT-mainline 按官方流程编译
（`./scripts/feeds update -a && ./scripts/feeds install -a && make defconfig && make download -j16 && make -j50`），
产出 `zwrt-sg350h-sysupgrade.bin`。

## 6. 校验（发布前必做）

- 编译 EXIT=0，且新代码在 `build_dir/.../linux-...` / `u-boot.bin` 中可见
- `sg350h_micro_ram.uImage` 的 sha256 与上一版不同
- loader 头：`xxd -l 16` = `99999999 44444444 55555555 aaaaaaaa`，`xxd -s 0x1e0` = `d00dfeed`
