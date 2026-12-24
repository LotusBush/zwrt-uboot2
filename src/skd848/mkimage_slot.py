#!/usr/bin/env python3
"""Build the SKD848 flashable loader image: ZTE slot (0x1e0 vendor header +
FIT) for the loader slot at kernel0 front 2 MiB (0x200000).

Header format is the SKD848 (ZX279131) vendor slot header, taken verbatim
from the stock kernel0 backup (skd848_slot_hdr.bin); only the FIT-dependent
fields are patched:
  0x54 fit_total   = 0x1e0 + aligned FIT size
  0x58 fit_size    = FIT size
  0x60 fit_crc     = crc32(FIT)
  0x68 fit_total   (second copy)
  0x118 header_crc = crc32(header[0x14:0x118])   (131 zxboot checks here;
                                                 133 SG350H checks 0x110)
FIT config conf@00080002: kernel-1 (raw loader.bin, load/entry 0x93000000)
  + fdt-1 (skd848.dtb).
"""
import os, struct, subprocess, sys, tempfile, zlib

HDR_SRC = os.path.join(os.path.dirname(os.path.abspath(__file__)), "skd848_slot_hdr.bin")
HDR = 0x1e0

def build_hdr(fit: bytes) -> bytes:
    h = bytearray(open(HDR_SRC, "rb").read())
    if len(h) != HDR:
        sys.exit("bad slot header template")
    fit_size = len(fit)
    aligned = (fit_size + 15) & ~15
    total = HDR + aligned
    struct.pack_into("<I", h, 0x54, total)
    struct.pack_into("<I", h, 0x58, fit_size)
    struct.pack_into("<I", h, 0x60, zlib.crc32(fit) & 0xffffffff)
    struct.pack_into("<I", h, 0x68, total)
    struct.pack_into("<I", h, 0x118, zlib.crc32(h[0x14:0x118]) & 0xffffffff)
    return bytes(h)

def main():
    if len(sys.argv) < 4:
        sys.exit("usage: mkimage_slot.py <loader.bin> <skd848.dtb> <out.bin>")
    loader, dtb, out = sys.argv[1], sys.argv[2], sys.argv[3]
    mkimage = os.environ.get("MKIMAGE", "mkimage")
    with tempfile.TemporaryDirectory() as td:
        its = os.path.join(td, "loader.its")
        fit = os.path.join(td, "loader.fit")
        with open(its, "w") as f:
            f.write(f'''/dts-v1/;
/ {{
    description = "SKD848 loader";
    #address-cells = <2>;
    #size-cells = <2>;
    images {{
        kernel-1 {{
            description = "SKD848 loader";
            data = /incbin/("{os.path.abspath(loader)}");
            type = "kernel";
            arch = "arm64";
            os = "linux";
            compression = "none";
            load = <0x0 0x93000000>;
            entry = <0x0 0x93000000>;
            hash-1 {{ algo = "crc32"; }};
        }};
        fdt-1 {{
            description = "SKD848 device tree";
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
            description = "SKD848 loader";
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
