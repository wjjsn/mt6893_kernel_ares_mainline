# ares 外设开发工作区

> **我的手机变砖了。不要动 logo 分区。** [实机记录和当前限制](../../README.md#功能状态)。

这里保存外部模块、ARM64 测试工具、用户态桥和打包脚本。它们不参与内核默认构建。脚本按原开发目录布局运行：将内核仓库放在 `k40g/linux-7.3.3-chopin`，把本目录的 `bringup/` 和 `ios/` 复制到空工作区的 `k40g/` 下，从 `k40g/` 执行命令。目录名是历史名称，内核基线为 7.4-rc6。

## 外部输入

- `out/ares/`：AArch64 工具链、BusyBox、原机 `device/boot_a.img` 和 `device/runtime.dtb`。不要使用其他设备的分区备份。
- `out/ares/refs/micode-ares-r/`：从 [MiCode MTK_kernel_modules](https://github.com/MiCode/MTK_kernel_modules/tree/09a1404210489b551358379005450416f0063588) 取 `connectivity/`，从 [小米 ares-r-oss](https://github.com/MiCode/Xiaomi_Kernel_OpenSource/tree/ares-r-oss) 取 `drivers/misc/mediatek/btif/common/`。`port-radio.py` 仅转换本地构建副本。
- 设置 `ARES_SUPER` 为 OS1.0.4.0.TKJCNXM 原厂 `super.img` 路径。固件、系统镜像、密钥及实机日志不随源码分发。
- `ios/xnulinux/`、`ios/iDroid/` 及已准备的 guest 构建输入见[外设调试说明](ios/ares-peripherals.md)。[iDroid 补丁](ios/idroid-ares.patch) 基于 `tiann/iDroid` 的 `fba7da705691aa86ab20ddb2405dc8f0347ea69f`，在该版本的干净工作树中用 `git -C ios/iDroid apply ../idroid-ares.patch` 应用。

`bringup/ares-hw/` 包括 Linux 外部模块及 `ares-hw` 命令。`bringup/build-ares-panvk.sh` 等脚本依赖已准备的 Mesa 源码和交叉编译环境。详细检查顺序和各项通过条件见[调试说明](ios/ares-peripherals.md)。
