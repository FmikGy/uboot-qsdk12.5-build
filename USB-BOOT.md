# 从 USB 启动（eMMC 坏块救援）

本分支在 uBootKit 的基础上加了一条 **USB 优先** 的启动路径，用于 eMMC 出现坏块、
rootfs 已经读不出来的机器：只要 U-Boot 本身还能跑，就可以完全绕开 eMMC，
从 U 盘加载内核并挂载 U 盘上的 rootfs。

## 改了什么

### 1. 打开 FAT 支持

`u-boot-2016/include/configs/ipq6018.h`：

```c
#define CONFIG_FS_FAT
#define CONFIG_CMD_FAT
```

这样才有 `fatload` 命令，能从 U 盘读文件。
USB 主控、`usb` 命令、`usb_storage` 原本就是开的（`CONFIG_USB_XHCI_IPQ`）。

### 2. USB 尝试放在 `bootipq` 里面，而不是 `CONFIG_BOOTCOMMAND`

`u-boot-2016/board/qca/arm/common/cmd_bootqca.c` 的 `do_bootipq()` 开头现在会调用
`boot_from_usb()`：

```c
static int boot_from_usb(void)
{
	if (/* usb_boot 环境变量为 "0" */)
		return 0;

	/* usb start */
	/* fatload usb 0:1 0x44000000 fit.itb */
	/* 读取 USB 0:2 的 PARTUUID 并临时设置 bootargs */
	/* bootm 0x44000000；若返回则恢复原 bootargs */
	return 0;
}
```

**为什么不用 `CONFIG_BOOTCOMMAND`？** 因为 eMMC 的 `APPSBLENV` 分区里存着环境变量，
只要里面有一份 `bootcmd=bootipq`，U-Boot 就会用它，编译进去的新默认值完全不生效。
把逻辑放进 `bootipq` 命令内部，无论环境变量怎么存、无论从 Web 恢复页还是 9008 进来，
都会先试 USB。

如果没有可用的 USB 镜像或 `bootm` 返回，就继续原来的 eMMC 流程；eMMC 启动失败仍会进入 Web 恢复页。
若无法恢复原来的 `bootargs`，则停止回退，避免用 USB 参数启动 eMMC。

### 3. 在启动 USB 内核前设置参数

NN6000 的 U-Boot 从环境变量读取 `bootargs`，不会读取 FIT configuration 中的同名属性。
USB 路径从装有 FIT 的同一 U 盘读取第 2 分区的 PARTUUID，并临时将
`root=PARTUUID=<分区 ID> rootwait rw` 写入内存中的 `bootargs`。不调用 `saveenv`；
如果 `bootm` 返回，恢复原来的参数（原来不存在就删除）。

## U 盘怎么分区

| 分区 | 格式 | 用途 |
| --- | --- | --- |
| p1 | FAT32，建议 256 MB | 放 `fit.itb`（内核 + DTB），文件名必须是 `fit.itb` |
| p2 | ext4 | 完整 rootfs（可写），文件系统卷标不参与定位 |

GPT 和有非零磁盘签名的 MBR 都可以；建议使用 GPT。使用 MBR 时确认磁盘签名非零。
复制整盘镜像后，避免同时接入具有重复分区 ID 的设备。
使用不带 initramfs 的内核时，USB 存储和 ext4 驱动需要编入内核。

## 生成 fit.itb

内核和 DTB 从 OpenWrt/ImmortalWrt 的镜像里取（factory 镜像的 kernel 分区，
或 sysupgrade 包里的 `kernel`）。DTB 用 `ipq6018-link-nn6000.dtb`。

仓库里带了模板 `usb-boot/fit.its`，把 `Image` 和 `ipq6018-link-nn6000.dtb`
放在同一目录，然后：

```sh
mkimage -f fit.its fit.itb
```

**地址约定（重要）**：

- U-Boot 把 FIT 读到 `0x44000000`
- 所以 FIT 里内核的 `load` / `entry` 必须高于这个地址，模板用的是 `0x46000000`
- U-Boot 自身在 `0x4A400000`，内核不要超过它

如果内核加载地址和 FIT 重叠，表现为加载到一半就重启或卡死。

## 刷入新 U-Boot

编译产物在 `bin/<版本>/uboot-ipq60xx-link_nn6000-<版本>.bin`（已填充到 640 KiB）。

1. 路由器上电时按住 Reset（或任意键）进入 U-Boot Web 恢复页：`http://192.168.1.1`
2. 选择该 `.bin` 刷入 APPSBL
3. 刷完重启

> 刷 U-Boot 本身有风险。确保手上有 9008/EDL 救砖手段，并且电源稳定。

## 验证

插上做好启动盘的 U 盘，上电，串口（`ttyMSM0, 115200 8N1`）应该看到：

```text
Trying USB boot ...
Booting FIT from USB ...
```

继续查看 Linux 的 `Kernel command line`，确认 `root=PARTUUID=…` 指向 U 盘第 2 分区。
进系统后确认 rootfs 在 U 盘上：

```sh
mount | grep ' / '
df -h /
```

## 回退与开关

USB 尝试可以用环境变量关掉，不影响 eMMC 启动：

```text
setenv usb_boot 0
saveenv
```

想重新打开：

```text
setenv usb_boot
saveenv
```

也可以在不改环境的情况下，直接拔掉 U 盘——没有 `fit.itb` 就会走 eMMC。

## 已知限制

- 只支持 FAT 分区 1 上的 `fit.itb`，不支持从 ext4 读内核（为了控制 U-Boot 体积）
- 没插 U 盘时 `usb start` 会多花约 1 秒
- 内核崩溃后的 crashdump 流程也会调用 `bootipq`，如果这时插着可启动 U 盘，
  会优先从 USB 启动而不是收集 dump（一般场景可接受）
- U-Boot 体积上限 640 KiB，加 FAT 后如果超限，编译脚本会告警
- 原有 eMMC 启动逻辑没有改动，`bootipq` 只是多了一步"先试 USB"
