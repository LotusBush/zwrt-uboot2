# Multi-model registry for zx27913x-uboot2.
# Each model is self-contained: one overlay dir, one defconfig, one build O=
# dir, one output image. Adding a model = add a stanza here + its overlay.
# Isolation rule (docs/MODELS.md): shared files only get registration lines;
# never change another model's board/driver code.

ZXT_UBOOT_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
ZXT_UBOOT_SRC="$ZXT_UBOOT_ROOT/micro/u-boot"
ZXT_WORK="${ZXT_WORK:-/home/work/zx21973x/temp}"
ZXT_FIRMWARE="${ZXT_FIRMWARE:-/home/work/firmware}"
ZXT_TOOLCHAIN_ROOT="${ZXT_TOOLCHAIN_ROOT:-/home/work/zx21973x/Project/openwrt/ZWRT-mainline/staging_dir}"
ZXT_PPU_FILE="${ZXT_PPU_FILE:-/home/work/zx21973x/Project/openwrt/ZWRT-mainline/package/firmware/zte/flies/zx279133-npu.bin}"

model_get() {
    local m="$1" key="$2"
    case "$m" in
        sg350h)
            case "$key" in
                name)        echo "SG350H (ZX279133)" ;;
                soc)         echo "ZX279133" ;;
                overlay)     echo "$ZXT_UBOOT_ROOT/src/drivers/sg350h/uboot-glue" ;;
                defconfig)   echo "sg350h_ram_defconfig" ;;
                builddir)    echo "$ZXT_WORK/build-sg350h" ;;
                image)       echo "sg350h_micro_ram.uImage" ;;
                image_name)  echo "sg350h-micro" ;;
                loadaddr)    echo "0x93000000" ;;
                ppu)         echo "$ZXT_PPU_FILE" ;;
                ppu_var)     echo "SG350H_PPU_FILE" ;;
                *) return 1 ;;
            esac ;;
        g7615)
            case "$key" in
                name)        echo "G7615 (ZX279132)" ;;
                soc)         echo "ZX279132" ;;
                overlay)     echo "$ZXT_UBOOT_ROOT/src/drivers/g7615/uboot-glue" ;;
                defconfig)   echo "g7615_ram_defconfig" ;;
                builddir)    echo "$ZXT_WORK/build-g7615" ;;
                image)       echo "g7615_micro_ram.uImage" ;;
                image_name)  echo "g7615-imw-native" ;;
                loadaddr)    echo "0x93000000" ;;   # uImage load/entry MUST match known-good r2
                tftpaddr)    echo "0x88000000" ;;   # TFTP target avoids woe_reserved
                ppu)         echo "$ZXT_PPU_FILE" ;;
                ppu_var)     echo "G7615_PPU_FILE" ;;
                *) return 1 ;;
            esac ;;
        *)
            echo "unknown model: $m" >&2
            return 1 ;;
    esac
}

model_list() { echo "sg350h g7615"; }
