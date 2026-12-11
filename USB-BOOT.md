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
static void boot_from_usb(void)
{
	if (/* usb_boot 环境变量为 "0" */)
		return;

	/* usb start */
	/* fatload usb 0:1 0x44000000 fit.itb */
	/* bootm 0x44000000 */
}
```

**为什么不用 `CONFIG_BOOTCOMMAND`？** 因为 eMMC 的 `APPSBLENV` 分区里存着环境变量，
只要里面有一份 `bootcmd=bootipq`，U-Boot 就会用它，编译进去的新默认值完全不生效。
把逻辑放进 `bootipq` 命令内部，无论环境变量怎么存、无论从 Web 恢复页还是 9008 进来，
都会先试 USB。

失败就原样继续原来的 eMMC 流程，两条都失败还是自动进 Web 恢复页。

### 3. 启动参数放在 FIT 里

`bootipq` 不修改 `bootargs`，USB 路径的 `root=` 写在 FIT 的 configuration 节点里，
所以不需要 `saveenv`，也不会污染 eMMC 启动用的环境。

## U 盘怎么分区

| 分区 | 格式 | 用途 |
| --- | --- | --- |
| p1 | FAT32，建议 256 MB | 放 `fit.itb`（内核 + DTB），文件名必须是 `fit.itb` |
| p2 | ext4，卷标必须是 `ROOTFS` | 完整 rootfs（可写） |

`root=` 用的是卷标而不是 UUID，换 U 盘、重新分区都不用改任何东西：

```
root=LABEL=ROOTFS
```

p2 的卷标设置：

```sh
mkfs.ext4 -L ROOTFS /dev/sdX2
```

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
