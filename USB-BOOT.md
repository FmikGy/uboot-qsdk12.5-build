# 从 USB 启动（eMMC 坏块救援）

本分支在 uBootKit 的基础上加了一条 **USB 优先** 的启动路径，用于 eMMC 出现坏块、
rootfs 已经读不出来的机器：只要 U-Boot 本身还能跑，就可以完全绕开 eMMC，
从 U 盘加载内核并挂载 U 盘上的 rootfs。

## 改了什么

`u-boot-2016/include/configs/ipq6018.h`：

1. 打开 FAT 文件系统支持（`CONFIG_FS_FAT` + `CONFIG_CMD_FAT`），
   这样才有 `fatload` 命令，能从 U 盘读文件。
   （USB 主控和 `usb` 命令原本就是开的：`CONFIG_USB_XHCI_IPQ`。）
2. 把 `CONFIG_BOOTCOMMAND` 从固定的 `"bootipq"` 改成：

   ```text
   usb start;
   if fatload usb 0:1 0x44000000 fit.itb; then
       bootm 0x44000000;
   fi;
   bootipq
   ```

   即：**先试 U 盘，失败就原样回退到 eMMC**。两条路都失败时，
   uBootKit 的 Web 恢复页会自动接管（`bootipq` 失败自动进 Web）。

启动顺序不变的部分：SBL → APPSBL（U-Boot）→ 内核。

## U 盘怎么分区

| 分区 | 格式 | 用途 |
| --- | --- | --- |
| p1 | FAT32，建议 256 MB | 放 `fit.itb`（内核 + DTB），文件名必须是 `fit.itb` |
| p2 | ext4，卷标必须是 `ROOTFS` | 完整 rootfs（可写） |

`root=` 用的是卷标而不是 UUID，所以换 U 盘、重新分区都不用改 U-Boot：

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

- U-Boot 把 FIT 读到 `0x44000000`（`CONFIG_SYS_LOAD_ADDR`）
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
starting USB...
Booting FIT from USB ...
```

进系统后确认 rootfs 在 U 盘上：

```sh
mount | grep ' / '
df -h /
```

## 回退

不需要重新刷 U-Boot，改环境变量即可：

```text
setenv bootcmd bootipq
saveenv
```

或者临时只启动一次 eMMC：

```text
run bootipq
```

## 已知限制

- 只支持 FAT 分区 1 上的 `fit.itb`，不支持从 ext4 读内核（为了控制 U-Boot 体积）
- `usb start` 在没有插 U 盘时会多花约 1 秒
- U-Boot 体积上限 640 KiB，加 FAT 后如果超限，编译脚本会告警
- 本改动不影响原有 eMMC 启动路径，`bootipq` 完全没动
