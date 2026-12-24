TOOLCHAIN ?= /home/work/zx21973x/Project/openwrt/ZWRT-mainline/staging_dir/toolchain-aarch64_cortex-a53_gcc-14.3.0_musl/bin
CROSS := $(TOOLCHAIN)/aarch64-openwrt-linux-musl-
CC := $(CROSS)gcc
OBJCOPY := $(CROSS)objcopy

CFLAGS := -Os -ffreestanding -fno-builtin -fno-stack-protector -fno-pic -fno-pie \
	-mstrict-align -mgeneral-regs-only -ffixed-x18 -Wall -Wextra \
	-I. -Istub -Izlib -D__LITTLE_ENDIAN=1234 -DSOC_ZX279131 -DSKD848

ZCFLAGS := $(CFLAGS) -include zlib/zlib_pre.h
LDFLAGS := -nostdlib -static -T boot.ld

OBJS := start.o psci_loader.o psci_board.o hw.o main.o fit.o gunzip.o board.o flash.o \
	eth_httpd.o webapi.o ubi_flash.o \
	zlib/inflate.o zlib/inftrees.o zlib/inffast.o zlib/zutil.o

all: loader.uImage skd848_loader_env.bin

HEADERS := $(wildcard *.h)

%.o: %.c $(HEADERS)
	$(CC) $(CFLAGS) -c $< -o $@

start.o: start.S
	$(CC) $(CFLAGS) -c $< -o $@

psci_loader.o: psci_loader.S
	$(CC) $(CFLAGS) -c $< -o $@

zlib/%.o: zlib/%.c
	$(CC) $(ZCFLAGS) -c $< -o $@

loader.elf: $(OBJS) boot.ld
	$(CC) $(CFLAGS) $(OBJS) $(LDFLAGS) -o $@

loader.bin: loader.elf
	$(OBJCOPY) -O binary $< $@

loader.uImage: loader.bin mkimage_standalone.py
	python3 mkimage_standalone.py loader.bin $@ 0x93000000 "SKD848 loader"

# Env-boot mode (SKD848's only mode): the image flashed to others (mt7) is
# the same standalone legacy uImage that U-Boot's `bootm` accepts.
skd848_loader_env.bin: loader.uImage
	cp $< $@

clean:
	rm -f *.o *.elf loader.bin loader.uImage skd848_loader_env.bin zlib/*.o .mode

.PHONY: all clean
