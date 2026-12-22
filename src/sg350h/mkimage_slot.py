#!/usr/bin/env python3
"""Build the SG350H flashable loader image: ZTE slot (0x1e0 vendor header +
FIT) for the loader slot at 0x200000 (kernel0 front 2 MiB).

Same container as the released zwrt-uboot2 sg350h_loader_slot.bin:
  magic 99999999 44444444 55555555 aaaaaaaa
  0x54 fit_total (header + aligned FIT), 0x58 fit_size, 0x5c 0x1e0, 0x60 fit_crc
  FIT config conf@00080002: kernel-1 (raw loader.bin, load/entry 0x93000000)
  + fdt-1 (sg350h.dtb); vendor zxboot loads it after reading BootImageNum=0.
"""
import os, struct, subprocess, sys, tempfile, zlib

MAGIC = bytes.fromhex("999999994444444455555555aaaaaaaa")
HDR = 0x1e0
SLOT_BOUNDS = bytes.fromhex(
    "0000200000000002000020020000000000002002000000020000200400000000")
TAG = bytes.fromhex(
    "ffffffffffffffff00000010ffff000056312e3000000000000000000000000031333347"
    "00000000000000000000000000000000000000000330000000e000024357465731373033"
    "3238313030310000")

def build_hdr(fit: bytes) -> bytes:
    h = bytearray(HDR)
    h[0:16] = MAGIC
    h[0x24:0x24 + 7] = b"V1.0.0"
    struct.pack_into("<I", h, 0x50, 1)
    fit_size = len(fit)
    aligned = (fit_size + 15) & ~15
    total = HDR + aligned
    struct.pack_into("<I", h, 0x54, total)
    struct.pack_into("<I", h, 0x58, fit_size)
    struct.pack_into("<I", h, 0x5C, HDR)
    struct.pack_into("<I", h, 0x60, zlib.crc32(fit) & 0xffffffff)
    h[0x70:0x90] = SLOT_BOUNDS
    prod = b"SG350H loader"
    h[0x90:0x90 + len(prod)] = prod
    struct.pack_into("<I", h, 0x10C, 1)
    struct.pack_into("<I", h, 0x110, zlib.crc32(h[0x14:0x110]) & 0xffffffff)
    ts = b"20261222000000"
    h[0x114:0x114 + len(ts)] = ts
    h[0x128:0x128 + len(TAG)] = TAG
    h[0x178:HDR] = b"\xff" * (HDR - 0x178)
    return bytes(h)

def main():
    if len(sys.argv) < 4:
        sys.exit("usage: mkimage_slot.py <loader.bin> <sg350h.dtb> <out.bin>")
    loader, dtb, out = sys.argv[1], sys.argv[2], sys.argv[3]
    mkimage = os.environ.get("MKIMAGE", "mkimage")
    with tempfile.TemporaryDirectory() as td:
        its = os.path.join(td, "loader.its")
        fit = os.path.join(td, "loader.fit")
        with open(its, "w") as f:
            f.write(f'''/dts-v1/;
/ {{
    description = "SG350H loader";
    #address-cells = <1>;
    images {{
        kernel-1 {{
            description = "SG350H loader";
            data = /incbin/("{os.path.abspath(loader)}");
            type = "kernel";
            arch = "arm64";
            os = "linux";
            compression = "none";
            load = <0x93000000>;
            entry = <0x93000000>;
            hash-1 {{ algo = "crc32"; }};
        }};
        fdt-1 {{
            description = "SG350H device tree";
            data = /incbin/("{os.path.abspath(dtb)}");
            type = "flat_dt";
            arch = "arm64";
            compression = "none";
            hash-1 {{ algo = "crc32"; }};
        }};
    }};
    configurations {{
        default = "conf@00080002";
        conf@00080002 {{
            description = "SG350H loader";
            kernel = "kernel-1";
            fdt = "fdt-1";
        }};
    }};
}};
''')
        env = dict(os.environ)
        env.setdefault("SOURCE_DATE_EPOCH", "1797868800")
        subprocess.check_call([mkimage, "-f", its, fit], env=env)
        fit_data = open(fit, "rb").read()
    img = build_hdr(fit_data) + fit_data
    padded = (len(img) + 15) & ~15
    img += b"\xff" * (padded - len(img))
    open(out, "wb").write(img)
    print(f"Created {out}: fit={len(fit_data)} B, slot={len(img)} B, crc32=0x{zlib.crc32(fit_data)&0xffffffff:08x}")

if __name__ == "__main__":
    main()
