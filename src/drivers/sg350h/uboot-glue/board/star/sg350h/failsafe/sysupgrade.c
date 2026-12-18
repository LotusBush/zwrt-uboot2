// SPDX-License-Identifier: GPL-2.0-only
/*
 * SG350H / ZTE WRT sysupgrade for the web failsafe.
 *
 * ZWRT's squashfs-sysupgrade.bin is a tar holding "kernel" (a 0x99999999
 * ZTE slot with a pure FIT at +0x1e0) and "root" (a squashfs image).  The
 * kernel goes to kernel1 (OEM mtd6); the root is written into the dynamic
 * ubi0:rootfs volume on the concatenated "ubi" MTD
 * (ubiconcat0 + ubiconcat1), with the remainder left as rootfs_data.
 */
#include <config.h>
#include <malloc.h>
#include <mtd.h>
#include <stdio.h>
#include <string.h>
#include <ubi_volume.h>
#include <linux/err.h>
#include <linux/kernel.h>
#include <linux/mtd/concat.h>
#include "fip.h"
#include "recovery.h"
#include "storage.h"

static int ubi_errno(int ret)
{
	return ret > 0 ? -ret : ret;
}

/*
 * U-Boot's OF partition parser registers ubiconcat0/ubiconcat1 but has no
 * mtd-concat binding, so build the "ubi" concatenated MTD by hand.  UBI,
 * rtk_rebuild_ubi() and the write session all address it by this name.
 */
int sg350h_ubi_concat_init(void)
{
	static bool ready;
	struct mtd_info *sub[2], *concat;
	int ret;

	if (ready)
		return 0;

	mtd_probe_devices();
	sub[0] = get_mtd_device_nm("ubiconcat0");
	if (IS_ERR(sub[0])) {
		printf("ubi concat: ubiconcat0 not found\n");
		return -ENODEV;
	}
	sub[1] = get_mtd_device_nm("ubiconcat1");
	if (IS_ERR(sub[1])) {
		put_mtd_device(sub[0]);
		printf("ubi concat: ubiconcat1 not found\n");
		return -ENODEV;
	}

	concat = mtd_concat_create(sub, 2, (char *)"ubi");
	put_mtd_device(sub[0]);
	put_mtd_device(sub[1]);
	if (!concat) {
		printf("ubi concat: mtd_concat_create failed\n");
		return -ENOMEM;
	}
	ret = add_mtd_device(concat);
	if (ret) {
		printf("ubi concat: add_mtd_device failed (%d)\n", ret);
		mtd_concat_destroy(concat);
		return ret;
	}
	/*
	 * add_mtd_device() flags the MTD list as changed.  If left set, the
	 * mtd_probe_devices() call inside ubi_part() deletes and re-registers
	 * every partition, leaving concat->subdev[] pointing at freed slaves;
	 * UBI then dereferences stale pointers and jumps into the partition
	 * name ("ubiconca...").  Clear the flag so probing is a no-op.
	 */
	mtd_dev_list_updated();

	ready = true;
	printf("ubi concat: %s ready (%llu bytes, %u erase)\n", concat->name,
	       (unsigned long long)concat->size, concat->erasesize);

	return 0;
}

/* Parse the octal ASCII size field of a USTAR/GNU tar header. */
static size_t tar_octal(const char *p, size_t n)
{
	size_t value = 0;

	while (n && (*p == ' ' || *p == '\0')) {
		p++;
		n--;
	}
	while (n && *p >= '0' && *p <= '7') {
		value = value * 8 + (size_t)(*p - '0');
		p++;
		n--;
	}

	return value;
}

/* Locate one archive member by its final path component. */
static int tar_find(const u8 *buf, size_t len, const char *want,
		    const u8 **data, size_t *size)
{
	size_t off = 0;

	while (off + 512 <= len) {
		const u8 *h = buf + off;
		const char *name = (const char *)h;
		const char *base;
		size_t sz;

		if (!name[0])
			break;
		sz = tar_octal((const char *)h + 124, 12);
		base = strrchr(name, '/');
		base = base ? base + 1 : name;
		if (!strcmp(base, want)) {
			if (!sz || sz > len - off - 512)
				return -EINVAL;
			*data = h + 512;
			*size = sz;
			return 0;
		}
		off += 512 + ((sz + 511) & ~((size_t)511));
	}

	return -ENOENT;
}

/* Erase every good eraseblock of the concatenated ubi partition. */
static int erase_ubi(const struct storage_job *job)
{
	struct mtd_info *mtd;
	u64 offset;
	int ret = 0;

	mtd_probe_devices();
	mtd = get_mtd_device_nm("ubi");
	if (IS_ERR(mtd))
		return PTR_ERR(mtd);

	storage_job_report(job, STORAGE_PHASE_ERASE, 0, mtd->size);
	for (offset = 0; offset < mtd->size; offset += mtd->erasesize) {
		struct erase_info erase = {
			.mtd = mtd, .addr = offset, .len = mtd->erasesize
		};
		int bad = mtd_block_isbad(mtd, offset);

		if (bad < 0) {
			ret = bad;
			break;
		}
		if (bad) {
			printf("Bad block at 0x%08llx stays out of UBI.\n",
			       (unsigned long long)offset);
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

/*
 * Flash one ZWRT sysupgrade tar: kernel to kernel1 (mtd6), root squashfs
 * into a freshly rebuilt UBI with a dynamic rootfs and rootfs_data.
 */
int rtk_install_sysupgrade(const void *image, size_t size,
			   const struct storage_job *job)
{
	const u8 *kernel = NULL, *root = NULL;
	size_t kernel_size = 0, root_size = 0;
	int ret;

	ret = tar_find(image, size, "kernel", &kernel, &kernel_size);
	if (ret) {
		printf("sysupgrade: kernel member not found (%d)\n", ret);
		return -EINVAL;
	}
	ret = tar_find(image, size, "root", &root, &root_size);
	if (ret) {
		printf("sysupgrade: root member not found (%d)\n", ret);
		return -EINVAL;
	}
	printf("sysupgrade: kernel %zu bytes, root %zu bytes\n",
	       kernel_size, root_size);

	/* 1) kernel -> kernel1 (OEM mtd6): ZTE slot header + pure FIT. */
	ret = rtk_install_boot(kernel, kernel_size, job);
	if (ret) {
		printf("sysupgrade: writing kernel1 failed (%d)\n", ret);
		return ret;
	}

	/* 2) root -> UBI: rebuild the concatenated partition, then volumes. */
	ret = sg350h_ubi_concat_init();
	if (ret)
		return ret;
	if (rtk_ubi_attached())
		ubi_detach_quick();
	ret = erase_ubi(job);
	if (ret) {
		printf("sysupgrade: erasing ubi failed (%d)\n", ret);
		return ret;
	}
	ret = rtk_ubi_attach();
	if (ret) {
		printf("sysupgrade: attaching ubi failed (%d)\n", ret);
		return ret;
	}

	ubi_volume_remove("rootfs_data");
	ubi_volume_remove("rootfs");
	ret = ubi_errno(ubi_volume_create("rootfs", root_size, true));
	if (ret) {
		printf("sysupgrade: creating rootfs failed (%d)\n", ret);
		return ret;
	}
	ret = rtk_ubi_write("rootfs", root, root_size, job);
	if (ret) {
		printf("sysupgrade: writing rootfs failed (%d)\n", ret);
		return ret;
	}
	ret = ubi_errno(ubi_volume_create("rootfs_data", 0, true));
	if (ret) {
		printf("sysupgrade: creating rootfs_data failed (%d)\n", ret);
		return ret;
	}

	printf("sysupgrade: kernel->kernel1 and root->ubi:rootfs complete.\n");

	return 0;
}
