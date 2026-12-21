// SPDX-License-Identifier: GPL-2.0-only
/*
 * Recovery engine: replace the boot area, rebuild the UBI device and manage
 * its volumes. Every product specific name comes from the layout.
 */
#include <config.h>
#include <image.h>
#include <malloc.h>
#include <memalign.h>
#include <mtd.h>
#include <stdio.h>
#include <string.h>
#include <ubi_volume.h>
#include <asm/unaligned.h>
#include <u-boot/crc.h>
#include <linux/err.h>
#include <linux/kernel.h>
#include "recovery.h"
#include "storage.h"

/* Loader slot: the unused tail of the "others" partition (0x300000..0x500000).
 * Page 0 (0x300000) holds the stock BootImageNum text and is left untouched;
 * our loader starts at 0x301000. kernel1 (0x1700000, OEM main system) is
 * never touched, matching the official ZWRT DTS (others read-only). */
#define G7615_LOADER_OFF	0x320000
#define G7615_LOADER_LEN	0x1e0000
#define G7615_ENV_BOOTCMD	"mw.l 0x8c000000 0; nand read 0x8e000000 0x320000 0xaa800; bootm 0x8e000000; setenv bootargs; bootm 0x8c000000; run bootcmd_orig"

static const struct rtk_recovery_layout *layout(void)
{
	return rtk_recovery_layout();
}

static int ubi_errno(int ret)
{
	return ret > 0 ? -ret : ret;
}

static struct mtd_info *boot_mtd(void)
{
	struct mtd_info *mtd;

	mtd_probe_devices();
	mtd = get_mtd_device_nm(layout()->boot_mtd);
	if (IS_ERR(mtd))
		return NULL;
	return mtd;
}

/* ZTE slot image: 480-byte vendor header (0x99999999...) + FIT (d00dfeed). */
static const u8 zte_slot_magic[16] = {
	0x99, 0x99, 0x99, 0x99, 0x44, 0x44, 0x44, 0x44,
	0x55, 0x55, 0x55, 0x55, 0xaa, 0xaa, 0xaa, 0xaa,
};
static const u8 fit_magic[4] = { 0xd0, 0x0d, 0xfe, 0xed };

int rtk_validate_loader(const void *image, size_t size)
{
	const u8 *p = image;

	if (size < 0x200 || memcmp(p, zte_slot_magic, sizeof(zte_slot_magic)) ||
	    memcmp(p + 0x1e0, fit_magic, sizeof(fit_magic))) {
		printf("Not a ZTE slot image (0x99999999 header + FIT).\n");
		return -EINVAL;
	}
	return 0;
}

int rtk_install_boot(const void *image, size_t size,
		     const struct storage_job *job)
{
	struct mtd_info *mtd;
	size_t write_size;
	u8 *buf = NULL;
	u64 offset;
	int ret;

	ret = rtk_validate_loader(image, size);
	if (ret)
		return ret;
	mtd = boot_mtd();
	if (!mtd)
		return -ENODEV;
	if (!mtd->erasesize || size > mtd->size) {
		printf("Image (%zu) exceeds %s (%llu).\n", size, mtd->name,
		       (unsigned long long)mtd->size);
		ret = -EINVAL;
		goto out;
	}
	/* rtk_mtd_write() needs whole erase blocks. A ZWRT kernel FIT is almost
	 * never block-aligned, so pad with 0xff before writing instead of leaving
	 * the slot erased when the size check fails.
	 */
	write_size = ALIGN(size, mtd->erasesize);
	if (write_size > mtd->size) {
		printf("Image (%zu) padded to %zu exceeds %s.\n",
		       size, write_size, mtd->name);
		ret = -EINVAL;
		goto out;
	}
	buf = malloc_cache_aligned(mtd->erasesize);
	if (!buf) {
		ret = -ENOMEM;
		goto out;
	}
	for (offset = 0; offset < mtd->size; offset += mtd->erasesize) {
		ret = mtd_block_isbad(mtd, offset);
		if (ret) {
			printf("%s has a bad block at 0x%llx.\n", mtd->name,
			       (unsigned long long)offset);
			ret = ret < 0 ? ret : -EIO;
			goto out;
		}
	}
	storage_job_report(job, STORAGE_PHASE_ERASE, 0, mtd->size);
	for (offset = 0; offset < mtd->size; offset += mtd->erasesize) {
		struct erase_info erase = {
			.mtd = mtd, .addr = offset, .len = mtd->erasesize
		};

		ret = mtd_erase(mtd, &erase);
		if (ret)
			goto out;
		storage_job_report(job, STORAGE_PHASE_ERASE,
				   offset + mtd->erasesize, mtd->size);
		storage_job_service(job);
	}
	/* Write one eraseblock at a time with a small buffer: the staged
	 * sysupgrade image already occupies most of the heap, so allocating
	 * write_size up front fails with -ENOMEM. Pad the final block with 0xff.
	 */
	for (offset = 0; offset < write_size; offset += mtd->erasesize) {
		size_t chunk = 0;

		if (offset < size) {
			chunk = size - offset;
			if (chunk > mtd->erasesize)
				chunk = mtd->erasesize;
		}
		memcpy(buf, (const u8 *)image + offset, chunk);
		memset(buf + chunk, 0xff, mtd->erasesize - chunk);
		ret = rtk_mtd_write(mtd, offset, buf, mtd->erasesize, job,
				    offset, write_size, false);
		if (ret)
			break;
	}
	if (!ret)
		printf("%s written and read back (%zu bytes).\n", mtd->name, size);
out:
	free(buf);
	put_mtd_device(mtd);
	return ret;
}

/*
 * Install our micro U-Boot (standalone uImage) into the loader slot: the
 * first 2 MiB of mt3 (0x200000..0x400000).  The OEM boot partition (mtd1)
 * and the UBI area starting at 0x400000 are never touched.
 */
/* The OEM zxboot only loads a 0x1e0-byte vendor header followed by a FIT
 * (OUTER_MAGIC 99999999 44444444 55555555 aaaaaaaa, fit_crc, header_crc).
 */
static int zxboot_slot_check(const u8 *p, size_t size)
{
	u32 fit_size, fit_total, fit_crc, hdr_crc;

	if (size < RTK_LOADER_HDR_SIZE + 8)
		return -EINVAL;
	if (get_unaligned_le32(p) != 0x99999999U ||
	    memcmp(p + 4, "\x44\x44\x44\x44\x55\x55\x55\x55"
			  "\xaa\xaa\xaa\xaa", 12) ||
	    get_unaligned_le32(p + 0x5c) != RTK_LOADER_HDR_SIZE)
		return -EINVAL;
	fit_size = get_unaligned_le32(p + 0x58);
	fit_total = get_unaligned_le32(p + 0x54);
	fit_crc = get_unaligned_le32(p + 0x60);
	hdr_crc = get_unaligned_le32(p + 0x110);
	if (crc32(0, p + 0x14, 0x110 - 0x14) != hdr_crc)
		return -EINVAL;
	if (fit_size > size - RTK_LOADER_HDR_SIZE || fit_total > size ||
	    get_unaligned_be32(p + RTK_LOADER_HDR_SIZE) != 0xd00dfeedU)
		return -EINVAL;
	if (crc32(0, p + RTK_LOADER_HDR_SIZE, fit_size) != fit_crc)
		return -EINVAL;
	return 0;
}

int rtk_install_loader(const void *image, size_t size,
		       const struct storage_job *job)
{
	struct mtd_info *mtd;
	size_t write_size;
	u8 *buf = NULL;
	u64 offset;
	int ret;

	/* G7615: stock zxboot uses RSA-2048+AES FIT validation, so a third-party
	 * loader is a plain image. Accept a legacy uImage (our micro U-Boot,
	 * magic 0x27051956) or a raw FIT (d00dfeed). No SG350H ZTE slot header. */
	{
		const u8 *p = image;
		u32 um = get_unaligned_be32(p);
		u32 fm = get_unaligned_be32(p);

		if (size < 64 ||
		    (um != 0x27051956U && fm != 0xd00dfeedU)) {
			printf("Not a uImage or FIT loader image.\n");
			return -EINVAL;
		}
	}
	if (size > RTK_LOADER_SIZE) {
		printf("Loader image (%zu) exceeds the %u byte slot.\n",
		       size, RTK_LOADER_SIZE);
		return -EINVAL;
	}
	mtd = get_mtd_device_nm(layout()->loader_mtd);
	if (IS_ERR(mtd))
		return -ENODEV;
	if (!mtd->erasesize || G7615_LOADER_OFF >= mtd->size ||
	    G7615_LOADER_LEN > mtd->size - G7615_LOADER_OFF) {
		printf("Loader slot 0x%x+0x%x does not fit %s (%llu).\n",
		       G7615_LOADER_OFF, G7615_LOADER_LEN, mtd->name,
		       (unsigned long long)mtd->size);
		ret = -EINVAL;
		goto out;
	}
	/* rtk_mtd_write() works in whole erase blocks. A slot image almost never
	 * ends on a block boundary, so pad its tail with 0xff (the erased state)
	 * and write the padded length; readback then verifies the padding too.
	 */
	write_size = ALIGN(size, mtd->erasesize);
	if (write_size > G7615_LOADER_LEN) {
		printf("Loader image (%zu) padded to %zu exceeds slot 0x%x.\n",
		       size, write_size, G7615_LOADER_LEN);
		ret = -EINVAL;
		goto out;
	}
	buf = malloc_cache_aligned(write_size);
	if (!buf) {
		ret = -ENOMEM;
		goto out;
	}
	memcpy(buf, image, size);
	memset(buf + size, 0xff, write_size - size);
	for (offset = G7615_LOADER_OFF; offset < G7615_LOADER_OFF + write_size;
	     offset += mtd->erasesize) {
		ret = mtd_block_isbad(mtd, offset);
		if (ret) {
			printf("%s has a bad block at 0x%llx.\n", mtd->name,
			       (unsigned long long)offset);
			ret = ret < 0 ? ret : -EIO;
			goto out;
		}
	}
	storage_job_report(job, STORAGE_PHASE_ERASE, 0, write_size);
	for (offset = G7615_LOADER_OFF; offset < G7615_LOADER_OFF + write_size;
	     offset += mtd->erasesize) {
		struct erase_info erase = {
			.mtd = mtd, .addr = offset, .len = mtd->erasesize
		};

		ret = mtd_erase(mtd, &erase);
		if (ret)
			goto out;
		storage_job_report(job, STORAGE_PHASE_ERASE,
				   offset + mtd->erasesize - G7615_LOADER_OFF,
				   write_size);
		storage_job_service(job);
	}
	ret = rtk_mtd_write(mtd, G7615_LOADER_OFF, buf, write_size, job, 0,
			    write_size, false);
	if (!ret) {
		printf("%s written at 0x%x and read back (%zu bytes).\n",
		       mtd->name, G7615_LOADER_OFF, size);
		/* Point the stock U-Boot env at our loader. */
		ret = g7615_env_set_bootcmd();
		if (ret)
			printf("env update failed (%d); bootcmd not changed\n", ret);
	}
out:
	free(buf);
	put_mtd_device(mtd);
	return ret;
}

static int erase_ubi_mtd(const struct rtk_recovery_layout *l,
			 const struct storage_job *job)
{
	struct mtd_info *mtd;
	u64 offset;
	int ret = 0;

	mtd_probe_devices();
	mtd = get_mtd_device_nm(l->boot->ubi_part);
	if (IS_ERR(mtd))
		return PTR_ERR(mtd);
	if (!mtd_is_partition(mtd) || !mtd->erasesize ||
	    mtd->size % mtd->erasesize) {
		put_mtd_device(mtd);
		return -EINVAL;
	}
	storage_job_report(job, STORAGE_PHASE_ERASE, 0, mtd->size);
	for (offset = 0; offset < mtd->size; offset += mtd->erasesize) {
		struct erase_info erase = {
			.mtd = mtd, .addr = offset, .len = mtd->erasesize
		};

		ret = mtd_block_isbad(mtd, offset);
		if (ret < 0)
			break;
		if (ret) {
			printf("Bad block at 0x%08llx stays out of UBI.\n",
			       (unsigned long long)offset);
			ret = 0;
		} else {
			ret = mtd_erase(mtd, &erase);
			if (ret)
				break;
		}
		storage_job_report(job, STORAGE_PHASE_ERASE,
				   offset + mtd->erasesize, mtd->size);
		storage_job_service(job);
	}
	put_mtd_device(mtd);

	return ret;
}

int rtk_rebuild_ubi(const struct storage_job *job)
{
	const struct rtk_recovery_layout *l = layout();
	unsigned int i;
	int ret;

	if (rtk_ubi_attached()) {
		puts("Detaching UBI.\n");
		ubi_detach_quick();
	}
	printf("Erasing %s.\n", l->boot->ubi_part);
	ret = erase_ubi_mtd(l, job);
	if (ret) {
		printf("Erasing %s failed (%d).\n", l->boot->ubi_part, ret);
		return ret;
	}
	ret = rtk_ubi_attach();
	if (ret)
		return ret;
	for (i = 0; i < l->nr_volumes; i++) {
		const struct rtk_ubi_volume *spec = &l->volumes[i];

		if (spec->policy != RTK_VOL_DATA)
			continue;
		ret = ubi_errno(ubi_volume_create(spec->name, spec->size,
						  spec->dynamic));
		if (ret) {
			printf("Creating %s failed (%d).\n", spec->name, ret);
			return ret;
		}
		storage_job_service(job);
	}
	printf("UBI rebuilt on %s and left attached.\n", l->boot->ubi_part);
	puts("Factory is empty; import the factory image, then install a system.\n");

	return 0;
}

bool rtk_ubi_attached(void)
{
	const char *part = ubi_part_name();

	return part && !strcmp(part, layout()->boot->ubi_part);
}

static int rtk_ubi_require(void)
{
	if (rtk_ubi_attached())
		return 0;
	printf("UBI is not attached; attach %s first.\n", layout()->boot->ubi_part);

	return -ENODEV;
}

int rtk_ubi_create(const char *name, u64 size, bool dynamic)
{
	if (rtk_ubi_require())
		return -ENODEV;
	if (!rtk_storage_name_valid(name) || strlen(name) >= 32)
		return -EINVAL;
	if (ubi_volume_exists(name)) {
		printf("Volume %s already exists.\n", name);
		return -EEXIST;
	}

	return ubi_errno(ubi_volume_create(name, size, dynamic));
}

int rtk_ubi_remove(const char *name)
{
	if (rtk_ubi_require())
		return -ENODEV;
	if (!ubi_volume_exists(name))
		return -ENOENT;

	return ubi_errno(ubi_volume_remove(name));
}

int rtk_ubi_rename(const char *old_name, const char *new_name)
{
	if (rtk_ubi_require())
		return -ENODEV;
	if (!rtk_storage_name_valid(new_name) || strlen(new_name) >= 32)
		return -EINVAL;
	if (!ubi_volume_exists(old_name))
		return -ENOENT;
	if (ubi_volume_exists(new_name)) {
		printf("Volume %s already exists.\n", new_name);
		return -EEXIST;
	}

	return ubi_errno(ubi_volume_rename(old_name, new_name));
}

int rtk_ubi_attach(void)
{
	return rtk_ubi_ensure();
}

int rtk_ubi_detach(bool quick)
{
	if (!ubi_part_name())
		return 0;

	return ubi_errno(quick ? ubi_detach_quick() : ubi_detach());
}

/*
 * G7615 stock U-Boot env block (docs/G7615.md):
 *   mtd "u-boot" @ 0x280000, 128 KiB (0x20000), 4-byte LE CRC32 over [4:],
 *   NUL-separated key=value, 0x00 padded (as the stock block is).
 *
 * The stock bootloader's do_settings rewrites bootcmd on every cold boot
 * unless the env carries ".flags=bootcmd:sr" (setenv-readonly lock). This
 * mirrors BootWeb (czghzh/BootWeb) zx_bootweb_ctl.c: keep the old bootcmd
 * in bootcmd_orig, set bootcmd to load our loader from kernel1 front 2 MiB
 * and bootm it, add .flags AFTER bootcmd, and fall back to bootcmd_orig.
 */
#define G7615_ENV_OFF		0x280000
#define G7615_ENV_SIZE		0x20000
/* Loader lives in the unused tail of the "others" MTD partition
 * (0x300000..0x500000). Page 0 (0x300000) holds the stock BootImageNum
 * status text and is left untouched; our loader starts at 0x301000.
 * This keeps kernel1 (0x1700000, OEM main system) free and matches the
 * ZWRT official DTS, so no DTS change is needed for official images. */
#define G7615_OEM_BOOTCMD	"setenv bootargs console=$(console) swiotlb=128 root=/dev/mtdblock13 ro rootfstype=jffs2 pcie_pme=nomsi  vid=91 mem=$(memsize) patch=9ef80000;bootm 0x88000240#conf@132SG;"
#define G7615_OEM_VERSIONINFO	"U-Boot V2.0.0P1N51 20240409201022 0x4700000 0x1 0x83 0x8f 0x540000"

static int g7615_env_write_block(struct mtd_info *mtd, u8 *blk)
{
	struct erase_info erase = {
		.mtd = mtd, .addr = G7615_ENV_OFF, .len = G7615_ENV_SIZE
	};
	size_t retlen = 0;
	int ret;

	put_unaligned_le32(crc32(0, blk + 4, G7615_ENV_SIZE - 4), blk);
	ret = mtd_erase(mtd, &erase);
	if (ret)
		return ret;
	ret = mtd_write(mtd, G7615_ENV_OFF, G7615_ENV_SIZE, &retlen, blk);
	if (ret || retlen != G7615_ENV_SIZE)
		return ret ? ret : -EIO;
	return 0;
}

int g7615_env_set_bootcmd(void)
{
	struct mtd_info *mtd;
	u8 *blk = NULL;
	size_t retlen = 0, off, wlen;
	int ret;
	struct kv { char k[48]; char v[512]; };
	static struct kv kvs[96];
	int nkv = 0, i;
	const char *orig = NULL;

	mtd_probe_devices();
	mtd = get_mtd_device_nm("u-boot");
	if (IS_ERR(mtd)) {
		printf("env: no u-boot mtd device\n");
		return -ENODEV;
	}
	blk = malloc_cache_aligned(G7615_ENV_SIZE);
	if (!blk) { ret = -ENOMEM; goto out; }
	ret = mtd_read(mtd, G7615_ENV_OFF, G7615_ENV_SIZE, &retlen, blk);
	if (ret == -EUCLEAN)
		ret = 0;
	if (ret || retlen != G7615_ENV_SIZE) {
		printf("env: read failed (%d, %zu)\n", ret, retlen);
		ret = ret ? ret : -EIO;
		goto out;
	}
	printf("env: read %zu bytes, crc=0x%08x\n", retlen, get_unaligned_le32(blk));
	/* Parse key=value entries starting at offset 4. */
	off = 4;
	while (off < G7615_ENV_SIZE && blk[off]) {
		char *p = (char *)blk + off;
		size_t slen = strnlen(p, G7615_ENV_SIZE - off);
		char *eq;

		if (slen == 0 || slen >= G7615_ENV_SIZE - off)
			break;
		eq = strchr(p, '=');
		if (eq && nkv < (int)ARRAY_SIZE(kvs)) {
			size_t klen = eq - p, vlen = slen - klen - 1;

			if (klen < sizeof(kvs[0].k) && vlen < sizeof(kvs[0].v)) {
				memcpy(kvs[nkv].k, p, klen);
				kvs[nkv].k[klen] = 0;
				memcpy(kvs[nkv].v, eq + 1, vlen);
				kvs[nkv].v[vlen] = 0;
				nkv++;
			}
		}
		off += slen + 1;
	}
	/* Remember the original bootcmd. */
	for (i = 0; i < nkv; i++) {
		if (!strcmp(kvs[i].k, "bootcmd_orig")) {
			orig = "exists";
			break;
		}
	}
	if (!orig) {
		for (i = 0; i < nkv; i++) {
			if (!strcmp(kvs[i].k, "bootcmd")) {
				if (nkv < (int)ARRAY_SIZE(kvs)) {
					strncpy(kvs[nkv].k, "bootcmd_orig", sizeof(kvs[nkv].k));
					if (strstr(kvs[i].v, "0x1700000") ||
					    strstr(kvs[i].v, "0x320000") ||
					    strstr(kvs[i].v, "0x301000") ||
					    strstr(kvs[i].v, "0x8e000000") ||
					    strstr(kvs[i].v, "run bootcmd_orig"))
						strcpy(kvs[nkv].v, G7615_OEM_BOOTCMD);
					else
						strncpy(kvs[nkv].v, kvs[i].v, sizeof(kvs[nkv].v) - 1);
					kvs[nkv].v[sizeof(kvs[nkv].v) - 1] = 0;
					nkv++;
				}
				break;
			}
		}
	}
	/* Force versioninfo back to the stock string: do_settings flips
	 * the 0x83 status to 0x00 when it restores bootcmd, and with 0x00 it
	 * stops honoring our bootcmd. Restoring 0x83 keeps the loader booting. */
	for (i = 0; i < nkv; i++) {
		if (!strcmp(kvs[i].k, "versioninfo"))
			strncpy(kvs[i].v, G7615_OEM_VERSIONINFO,
				sizeof(kvs[i].v) - 1);
	}
	/* Set bootcmd and .flags. */
	{
		int bc = -1, fl = -1;

		for (i = 0; i < nkv; i++) {
			if (!strcmp(kvs[i].k, "bootcmd"))
				bc = i;
			if (!strcmp(kvs[i].k, ".flags"))
				fl = i;
		}
		if (bc < 0 && nkv < (int)ARRAY_SIZE(kvs)) {
			strcpy(kvs[nkv].k, "bootcmd");
			strcpy(kvs[nkv].v, G7615_ENV_BOOTCMD);
			bc = nkv++;
		} else if (bc >= 0) {
			strncpy(kvs[bc].v, G7615_ENV_BOOTCMD, sizeof(kvs[bc].v) - 1);
		}
		if (fl < 0 && nkv < (int)ARRAY_SIZE(kvs)) {
			strcpy(kvs[nkv].k, ".flags");
			strcpy(kvs[nkv].v, "bootcmd:sr");
			fl = nkv++;
		} else if (fl >= 0) {
			strcpy(kvs[fl].v, "bootcmd:sr");
		}
		/* .flags must come AFTER bootcmd (env_import creates bootcmd first). */
		if (fl >= 0 && bc >= 0 && fl < bc) {
			struct kv tmp = kvs[fl];
			kvs[fl] = kvs[bc];
			kvs[bc] = tmp;
		}
	}
	/* Rebuild the block: 0x00 padded like the stock env. */
	memset(blk, 0, G7615_ENV_SIZE);
	wlen = 4;
	for (i = 0; i < nkv; i++) {
		int w = snprintf((char *)blk + wlen, G7615_ENV_SIZE - wlen,
				 "%s=%s", kvs[i].k, kvs[i].v);
		wlen += (size_t)w + 1;
	}
	ret = g7615_env_write_block(mtd, blk);
	if (!ret)
		printf("env: bootcmd updated (+.flags=bootcmd:sr), CRC32=0x%08x\n",
		       get_unaligned_le32(blk));
out:
	free(blk);
	put_mtd_device(mtd);
	return ret;
}
