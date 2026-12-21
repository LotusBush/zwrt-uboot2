#!/usr/bin/env python3
"""Build a G7615 U-Boot env block (128 KiB) with bootcmd -> our loader.

Mirrors BootWeb (czghzh/BootWeb) zx_bootweb_ctl.c:
  - keep stock env keys/order
  - save old bootcmd to bootcmd_orig
  - bootcmd = nand read our loader (others tail 0x301000) + bootm + fallback
  - .flags=bootcmd:sr AFTER bootcmd (setenv-readonly lock)
  - 4-byte LE CRC32 over [4:], 0x00 padded (like the stock block)
"""
import sys, zlib

ENV_OFF = 0x280000
ENV_SIZE = 0x20000
BOOTCMD = "mw.l 0x8c000000 0; nand read 0x8e000000 0x320000 0xaa800; bootm 0x8e000000; setenv bootargs; bootm 0x8c000000; run bootcmd_orig"

def main():
    src = sys.argv[1] if len(sys.argv) > 1 else "/home/work/tmp/zx27913x/g7615v1/parts/env-blk20.bin"
    dst = sys.argv[2] if len(sys.argv) > 2 else "/tmp/env_g7615_loader.bin"
    blk = bytearray(open(src, "rb").read())
    assert len(blk) == ENV_SIZE, f"env size {len(blk)} != {ENV_SIZE}"
    stored = int.from_bytes(blk[:4], "little")
    calc = zlib.crc32(bytes(blk[4:])) & 0xffffffff
    print(f"stock crc stored=0x{stored:08x} calc=0x{calc:08x} match={stored==calc}")
    assert stored == calc, "stock env CRC mismatch"
    # parse key=value entries
    entries = []
    off = 4
    while off < ENV_SIZE and blk[off] != 0:
        end = blk.index(b"\0", off)
        kv = bytes(blk[off:end]).decode("latin1")
        if "=" in kv:
            entries.append(kv)
        off = end + 1
    print(f"parsed {len(entries)} entries")
    keys = [e.split("=", 1)[0] for e in entries]
    old_bootcmd = next((e.split("=",1)[1] for e in entries if e.startswith("bootcmd=")), "")
    # drop existing bootcmd / bootcmd_orig / .flags
    out = [e for e in entries if not (e.startswith("bootcmd=") or e.startswith("bootcmd_orig=") or e.startswith(".flags="))]
    if not any(e.startswith("ethrotate=") for e in out):
        idx = next((i for i, e in enumerate(out) if e.startswith("ethaddr=")), len(out) - 1)
        out.insert(idx + 1, "ethrotate=no")
    out.append("bootcmd=" + BOOTCMD)
    out.append("bootcmd_orig=" + old_bootcmd)
    out.append(".flags=bootcmd:sr")   # AFTER bootcmd
    # rebuild
    new = bytearray(b'\xff' * ENV_SIZE)   # 0xff padded like BootWeb
    w = 4
    for e in out:
        b = e.encode("latin1") + b"\0"
        assert w + len(b) < ENV_SIZE
        new[w:w+len(b)] = b
        w += len(b)
    new[w] = 0   # double-NUL terminator like BootWeb (env_buf[used_len++] = 0)
    crc = zlib.crc32(bytes(new[4:])) & 0xffffffff
    new[:4] = crc.to_bytes(4, "little")
    open(dst, "wb").write(new)
    print(f"wrote {dst}: {len(new)} bytes, crc=0x{crc:08x}")
    print("bootcmd =", BOOTCMD)
    print(".flags  = bootcmd:sr")

if __name__ == "__main__":
    main()
