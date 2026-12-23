TOOLCHAIN ?= /home/work/zx21973x/Project/openwrt/ZWRT-mainline/staging_dir/toolchain-aarch64_cortex-a53_gcc-14.3.0_musl/bin
CROSS := $(TOOLCHAIN)/aarch64-openwrt-linux-musl-
CC := $(CROSS)gcc
OBJCOPY := $(CROSS)objcopy
MKIMAGE ?= /home/work/zx21973x/Project/openwrt/ZWRT-mainline/staging_dir/host/bin/mkimage
DTC_DIR ?= /home/work/pontrees/uboot-ext/build/vendorkit/u-boot/scripts/dtc

ENV_BOOT ?= 0
ifeq ($(ENV_BOOT),1)
CFLAGS_ENV := -DSG350H_ENV_BOOT
endif
CFLAGS := -Os -ffreestanding -fno-builtin -fno-stack-protector -fno-pic -fno-pie \
	-mstrict-align -mgeneral-regs-only -ffixed-x18 -Wall -Wextra \
	-I. -Istub -Izlib -D__LITTLE_ENDIAN=1234 -DSOC_ZX279133 -DSG350H $(CFLAGS_ENV)
ZCFLAGS := $(CFLAGS) -include zlib/zlib_pre.h
LDFLAGS := -nostdlib -static -T boot.ld

# Switching ENV_BOOT changes CFLAGS; make would otherwise reuse stale .o
# files. Track the last mode in .mode and force a clean when it changes.
MODE_TAG := $(if $(filter 1,$(ENV_BOOT)),env,kernel)
ifneq ($(shell cat .mode 2>/dev/null),$(MODE_TAG))
$(shell rm -f *.o loader.elf loader.bin loader.uImage sg350h_loader_slot.bin sg350h_loader_env.bin zlib/*.o; echo $(MODE_TAG) > .mode)
endif

OBJS := start.o psci_loader.o psci_board.o hw.o main.o fit.o gunzip.o board.o flash.o eth_httpd.o webapi.o ubi_flash.o zlib/inflate.o zlib/inftrees.o zlib/inffast.o zlib/zutil.o \
	zx279133_idm.o zx279133_idm_ring.o zx279133_mcode.o zx279133_np_runtime.o zx279133_nppt.o zx279133_route.o zx279133_se.o zx279133_smac.o zx279133_tm_core.o zx279133_tm_lan.o ppu_image.o zx_compat.o

ifeq ($(ENV_BOOT),1)
all: loader.uImage sg350h_loader_env.bin
else
all: loader.uImage sg350h_loader_slot.bin
endif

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
	python3 mkimage_standalone.py loader.bin $@ 0x93000000 "SG350H loader"

sg350h_loader_slot.bin: loader.bin sg350h.dtb mkimage_slot.py
	PATH="$(DTC_DIR):$$PATH" MKIMAGE="$(MKIMAGE)" python3 mkimage_slot.py loader.bin sg350h.dtb $@

# Env-boot mode: the image flashed to others (mt7) is the same standalone
# legacy uImage that U-Boot's `bootm` accepts.
sg350h_loader_env.bin: loader.uImage
	cp $< $@

clean:
	rm -f *.o *.elf loader.bin loader.uImage sg350h_loader_slot.bin sg350h_loader_env.bin zlib/*.o .mode

.PHONY: all clean
