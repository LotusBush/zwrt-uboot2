TOOLCHAIN ?= /home/work/zx21973x/Project/openwrt/ZWRT-mainline/staging_dir/toolchain-aarch64_cortex-a53_gcc-14.3.0_musl/bin
CROSS := $(TOOLCHAIN)/aarch64-openwrt-linux-musl-
CC := $(CROSS)gcc
OBJCOPY := $(CROSS)objcopy

CFLAGS := -Os -ffreestanding -fno-builtin -fno-stack-protector -fno-pic -fno-pie \
	-mstrict-align -mgeneral-regs-only -ffixed-x18 -Wall -Wextra
LDFLAGS := -nostdlib -static -T boot.ld

SRCS := hw.c main.c
OBJS := start.o $(SRCS:.c=.o)

all: loader.uImage

%.o: %.c hw.h
	$(CC) $(CFLAGS) -c $< -o $@

start.o: start.S
	$(CC) $(CFLAGS) -c $< -o $@

loader.elf: $(OBJS) boot.ld
	$(CC) $(CFLAGS) $(OBJS) $(LDFLAGS) -o $@

loader.bin: loader.elf
	$(OBJCOPY) -O binary $< $@

loader.uImage: loader.bin mkimage_standalone.py
	python3 mkimage_standalone.py loader.bin $@ 0x93000000 "G7615 loader"

clean:
	rm -f *.o *.elf *.bin loader.uImage

.PHONY: all clean
