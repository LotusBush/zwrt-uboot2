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

	if (zxboot_slot_check(image, size)) {
		printf("Not a zxboot slot image (0x1e0 header + FIT).\n");
		return -EINVAL;
	}
	if (size > RTK_LOADER_SIZE) {
		printf("Loader image (%zu) exceeds the %u byte slot.\n",
		       size, RTK_LOADER_SIZE);
		return -EINVAL;
	}
	mtd = get_mtd_device_nm(layout()->loader_mtd);
	if (IS_ERR(mtd))
		return -ENODEV;
	if (!mtd->erasesize || size > mtd->size) {
		printf("Loader image (%zu) exceeds %s (%llu).\n", size, mtd->name,
		       (unsigned long long)mtd->size);
		ret = -EINVAL;
		goto out;
	}
	/* rtk_mtd_write() works in whole erase blocks. A slot image almost never
	 * ends on a block boundary, so pad its tail with 0xff (the erased state)
	 * and write the padded length; readback then verifies the padding too.
	 */
	write_size = ALIGN(size, mtd->erasesize);
	if (write_size > mtd->size) {
		printf("Loader image (%zu) padded to %zu exceeds %s.\n",
		       size, write_size, mtd->name);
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
	ret = rtk_mtd_write(mtd, 0, buf, write_size, job, 0, write_size, false);
	if (!ret)
		printf("%s written and read back (%zu bytes).\n", mtd->name, size);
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
