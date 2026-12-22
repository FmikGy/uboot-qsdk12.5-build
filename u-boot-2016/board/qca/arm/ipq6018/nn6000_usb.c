// SPDX-License-Identifier: GPL-2.0+
/* Link NN6000 V2: load an OpenWrt FIT and select the same USB disk's root. */

#include <common.h>
#include <command.h>
#include <malloc.h>
#include <memalign.h>
#include <usb.h>
#include <fat.h>
#include <ext_common.h>
#include <image.h>

#define USB_FIT_FILE "openwrt.itb"
/* 0x44000000..0x45ffffff, below the IPQ6018 FDT and U-Boot regions. */
#define USB_FIT_MAX (32U << 20)

static int usb_root_partition(block_dev_desc_t *dev, disk_partition_t *root)
{
	ALLOC_CACHE_ALIGN_BUFFER(u8, sector, 512);
	const struct ext2_sblock *sb = (const void *)sector;

	if (dev->blksz != 512 || get_partition_info(dev, 2, root) ||
	    !root->start || root->start >= dev->lba || root->size < 4 ||
	    root->size > dev->lba - root->start || !root->uuid[0] ||
	    !strcmp(root->uuid, "00000000-02") ||
	    !strcmp(root->uuid, "00000000-0000-0000-0000-000000000000"))
		return -1;

	/* The ext superblock starts 1024 bytes into the partition. */
	if (dev->block_read(dev->dev, root->start + 2, 1, sector) != 1 ||
	    le16_to_cpu(sb->magic) != EXT2_MAGIC)
		return -1;
	return 0;
}

static const char *usb_fit_config(const void *fit, size_t size)
{
	const char *name = "config@cp03-c1";
	const void *dtb;
	size_t dtb_size;
	int conf, kernel, fdt;
	ulong load, entry;

	if (fit_check_format(fit, size) || fdt_totalsize(fit) != size)
		return NULL;

	conf = fit_conf_get_node(fit, name);
	if (conf < 0) {
		name = "config-cp03-c1";
		conf = fit_conf_get_node(fit, name);
	}
	if (conf < 0)
		return NULL;

	kernel = fit_conf_get_prop_node(fit, conf, FIT_KERNEL_PROP);
	fdt = fit_conf_get_prop_node(fit, conf, FIT_FDT_PROP);
	if (kernel < 0 || fdt < 0 ||
	    !fit_image_check_type(fit, kernel, IH_TYPE_KERNEL) ||
	    !fit_image_check_arch(fit, kernel, IH_ARCH_ARM64) ||
	    !fit_image_check_os(fit, kernel, IH_OS_LINUX) ||
	    fit_image_get_load(fit, kernel, &load) || load != IPQ_TFTP_MIN_ADDR ||
	    fit_image_get_entry(fit, kernel, &entry) || entry != load ||
	    !fit_image_check_type(fit, fdt, IH_TYPE_FLATDT) ||
	    fit_image_get_data(fit, fdt, &dtb, &dtb_size) ||
	    fdt_check_full(dtb, dtb_size) ||
	    fdt_node_check_compatible(dtb, 0, "link,nn6000-v2") ||
	    !fit_all_image_verify(fit))
		return NULL;
	return name;
}

static int do_bootusb(cmd_tbl_t *cmdtp, int flag, int argc, char *const argv[])
{
	block_dev_desc_t *dev;
	disk_partition_t root = { 0 };
	void *fit = (void *)CONFIG_SYS_LOAD_ADDR;
	loff_t size, actual;
	const char *config, *old;
	char *saved;
	char args[160], spec[48];
	char *bootargs[] = { "bootm", spec, NULL };

	if (argc == 2 && strcmp(argv[1], "check"))
		return CMD_RET_USAGE;

	/* 'usb start' is idempotent. Check for actual storage after probing. */
	run_command("usb start", 0);
	dev = usb_stor_get_dev(0);
	if (!dev || usb_root_partition(dev, &root)) {
		puts("bootusb: need USB 0:2 with a PARTUUID and ext4 rootfs\n");
		goto fail;
	}
	if (fat_register_device(dev, 1) || fat_size(USB_FIT_FILE, &size) ||
	    size < (loff_t)sizeof(struct fdt_header) || size > USB_FIT_MAX ||
	    file_fat_read_at(USB_FIT_FILE, 0, fit, size, &actual) ||
	    actual != size) {
		puts("bootusb: cannot read " USB_FIT_FILE " from FAT USB 0:1 (max 32 MiB)\n");
		goto fail;
	}
	config = usb_fit_config(fit, size);
	if (!config) {
		puts("bootusb: invalid FIT or not for Link NN6000 V2\n");
		goto fail;
	}
	usb_stop();

	/* Do not inherit root=, rootfsname or UBI settings from bootipq. */
	snprintf(args, sizeof(args), CONFIG_BOOTARGS
		 " root=PARTUUID=%s rootfstype=ext4 rootwait rw", root.uuid);
	snprintf(spec, sizeof(spec), "0x%lx#%s", (ulong)fit, config);
	printf("bootusb: %s, %s\n", spec, args);
	if (argc == 2)
		return CMD_RET_SUCCESS;

	old = getenv("bootargs");
	saved = old ? strdup(old) : NULL;
	if (old && !saved)
		return CMD_RET_FAILURE;
	if (!setenv("bootargs", args))
		do_bootm(cmdtp, flag, 2, bootargs);

	/* On return, autoboot_command() can retry the original eMMC boot. */
	setenv("bootargs", saved);
	free(saved);
	return CMD_RET_FAILURE;

fail:
	usb_stop();
	return CMD_RET_FAILURE;
}

U_BOOT_CMD(
	bootusb, 2, 0, do_bootusb,
	"boot Link NN6000 V2 OpenWrt from a USB system disk",
	"[check] - FAT 0:1/" USB_FIT_FILE " and ext4 root 0:2\n"
	"    check loads and checks the FIT without starting Linux"
);
