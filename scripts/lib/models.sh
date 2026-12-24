# Multi-model registry for the ZX27913x standalone loader framework.
#
# One model = one self-contained source tree under src/<model>/ (its own
# Makefile, drivers, board config, docs page). Models never share board or
# driver code; the only global registry is this file and the scripts.
# Isolation rule: docs/MODELS.md.  Adding a model = copy the closest tree
# to src/<new>/ and add a stanza here.

LL_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
LL_TOOLCHAIN="${LL_TOOLCHAIN:-/home/work/zx21973x/Project/openwrt/ZWRT-mainline/staging_dir/toolchain-aarch64_cortex-a53_gcc-14.3.0_musl/bin}"
LL_FIRMWARE="${LL_FIRMWARE:-/home/work/firmware}"

model_get() {
    local m="$1" key="$2"
    case "$m" in
        g7615)
            case "$key" in
                name)        echo "G7615 CT (ZX279132)" ;;
                soc)         echo "ZX279132" ;;
                srcdir)      echo "$LL_ROOT/src/g7615" ;;
                image)       echo "loader.uImage" ;;
                image_name)  echo "G7615 loader" ;;
                loadaddr)    echo "0x93000000" ;;
                publish)     echo "g7615-loader-full" ;;
                *) return 1 ;;
            esac ;;
        sg350h)
            case "$key" in
                name)        echo "SG350H (ZX279133)" ;;
                soc)         echo "ZX279133" ;;
                srcdir)      echo "$LL_ROOT/src/sg350h" ;;
                image)       echo "sg350h_loader_slot.bin" ;;
                image_name)  echo "SG350H loader" ;;
                loadaddr)    echo "0x93000000" ;;
                publish)     echo "sg350h-loader-full" ;;
                env_image)   echo "sg350h_loader_env.bin" ;;
                env_publish) echo "sg350h-loader-env" ;;
                *) return 1 ;;
            esac ;;
        skd848)
            case "$key" in
                name)        echo "SKD848 (ZX279131)" ;;
                soc)         echo "ZX279131" ;;
                srcdir)      echo "$LL_ROOT/src/skd848" ;;
                image)       echo "skd848_loader_env.bin" ;;
                image_name)  echo "SKD848 loader" ;;
                loadaddr)    echo "0x93000000" ;;
                publish)     echo "skd848-loader-env" ;;
                env_image)   echo "skd848_loader_env.bin" ;;
                env_publish) echo "skd848-loader-env" ;;
                *) return 1 ;;
            esac ;;
        *)
            echo "unknown model: $m" >&2
            return 1 ;;
    esac
}

model_list() { echo "g7615 sg350h skd848"; }
