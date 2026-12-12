# Redmi K40 Gaming / 红米 K40 游戏增强版（ares）主线 mainline Linux · 天玑 1200 / MT6893 · Mali-G77 Panfrost · DRM/KMS

> [!IMPORTANT]
> **这台 K40G 无法用 `fastboot boot` 临时启动。请刷入 `boot_b`，保留 A 槽 Android 用于回滚。**
>
> 镜像上传成功后，LK 报 `boot image decapsulate fail!`。此时还没进入 Linux，不能据此判断内核能否启动。

- **实测机型**：Redmi K40 游戏增强版 `M2012K10C`（`ares`）。POCO F3 GT 未验证。
- **发布镜像**：启动到 BusyBox 诊断环境，通过 USB 串口操作。镜像不含 Mesa 或图形桌面。

## 刷入 B 槽

### 1. 准备镜像和设备

- 确认 A 槽能启动 Android，备份原厂 `boot_b`。刷入会覆盖 B 槽的启动镜像。
- 安装 [Android Platform Tools](https://developer.android.com/tools/releases/platform-tools)，解锁 bootloader，进入 bootloader fastboot。
- 从 [v0.1.0 预发行版](https://github.com/wjjsn/linux/releases/tag/ares-v7.4-rc6-v0.1.0) 下载 [boot-ares-min.img](https://github.com/wjjsn/linux/releases/download/ares-v7.4-rc6-v0.1.0/boot-ares-min.img) 和 [SHA-256 校验文件](https://github.com/wjjsn/linux/releases/download/ares-v7.4-rc6-v0.1.0/boot-ares-min.img.sha256)，放在同一目录。

### 2. 在下载目录检查镜像和槽位

```sh
sha256sum -c boot-ares-min.img.sha256
fastboot devices
fastboot getvar product
fastboot getvar unlocked
fastboot getvar current-slot
fastboot getvar partition-size:boot_b
```

**以下条件全部满足再刷写：**

- 校验结果为 `OK`，镜像大小不超过 `boot_b` 容量。
- `product` 为 `ares`，`unlocked` 为 `yes`。
- `current-slot` 为 `a`，即已确认可启动的 Android 槽。

### 3. 只刷写 `boot_b`，成功后切到 B 槽

```sh
fastboot flash boot_b boot-ares-min.img
fastboot set_active b
fastboot reboot
```

### 4. 确认 Linux 已启动

- 打开 `/dev/ttyACM*`（Windows 用对应 COM 口），设置 `115200 8N1`、无流控。
- 按回车进入 BusyBox，运行 `uname -a`，内核版本应包含 `-ares`。
- 切槽后 fastboot 可能仍显示 A。以重启后 `/sys/firmware/devicetree/base/chosen/bootargs` 中的 `androidboot.slot_suffix=_b` 为准。

## 回到 A 槽 Android

重新进入 bootloader fastboot，执行：

```sh
fastboot set_active a
fastboot reboot
```

切回 A 槽即可启动 Android。若还要恢复 B 槽，再将原厂备份刷回 `boot_b`。

## 功能状态

### 实机已验证

- **启动与调试**：8 核上线、BusyBox、USB CDC ACM 串口、硬件看门狗、跨重启 ramoops 日志。
- **显示**：DRM 控制台、1080 × 2400 @ 60 Hz、原子提交、TE vblank、翻页、熄屏与恢复。
- **GPU**：Panfrost 识别 Mali-G77 MC9，创建 `/dev/dri/renderD128`。GPU 作业、内存回读和断电后重新渲染均通过。
- **存储**：识别 256 GB UFS 和 GPT 分区。只读回验确认 `boot_b` 与刷入镜像一致，`boot_a` 哈希未变。
- **电源**：MT6359、RTC 闹钟中断、BQ27Z561 电量计、MT6360 充电与 ADC。
- **仅在另一个 Mesa 测试镜像验证**：同一内核搭配 Mesa 25.0.7，OpenGL ES 3.1 三角形渲染、像素回读和 GBM/KMS 翻页均通过。

### 当前限制

- **显示**：依赖 LK 预初始化面板和 PHY，仅验证 60 Hz。
- **GPU**：固定约 350 MHz，暂无动态调频。硬件 Vulkan 暂不可用，详见 [Mesa 支持表](https://docs.mesa3d.org/drivers/panfrost.html)。
- **触摸和按键**：触摸已注册 evdev，电源键和音量键驱动已绑定。
- **Type-C**：固定为受电端和 USB 设备。方向识别、对端检测和 PD 未验证。
- **Wi-Fi、蓝牙、音频**：没做。

## 源码与构建

- **源码**：使用 [ares-mainline 分支](https://github.com/wjjsn/linux/tree/ares-mainline) 或 [发布标签](https://github.com/wjjsn/linux/tree/ares-v7.4-rc6-v0.1.0)。`master` 不含 ares 移植。
- **基线**：上游 Linux `7.4-rc6`（`07aa4b02b`），配置为 [ares_defconfig](arch/arm64/configs/ares_defconfig)。移植过程参考了[MT6891-Mainline/linux](https://github.com/MT6891-Mainline/linux) 。
- **打包**：从 Release 获取 `ares-build-sources.tar.gz`。另需 AArch64 交叉工具链、静态 BusyBox、原厂 `boot_a.img` 和 `runtime.dtb`。
- **本地工作区**：在包含 `bringup/` 的 `k40g/` 目录运行 `bash bringup/build.sh`，输出 `out/ares/boot-ares-min.img`。

## 移植差异与实现细节

### 启动与日志

- [ares 启动链文档](https://github.com/MT6891-Mainline/docs/blob/5b0a40282f947cf746c347151e71e5735218310e/ares/linux/BOOT-CHAIN.md#L110-L125) 记录的 boot 头 DTB 地址是 `0x47c80000`。
- 本机原厂 `boot_a` 的 DTB 地址是 **`0x41f78000`**。`0x47c80000` 是 GZ 交付的运行时 FDT 地址。打包时需检查内核装载范围，避免覆盖 DTB。
- 保留 Android boot v2、2048 字节页和原厂 DTB。[FDT 修补代码](arch/arm64/kernel/ares-fdt.c) 将[板级 overlay](arch/arm64/kernel/ares-board.dtso) 应用到运行时 FDT，保留内存布局和 initrd 信息。
- LK/GZ 故障查 `expdb`。Linux 日志由 ramoops 保存，切回 Android 后可读 `console-ramoops-0`。

### 屏幕与 DSC

- [chopin](https://github.com/MT6891-Mainline/docs/blob/main/chopin/linux/02-display.md)：视频模式，两个 `540 × 20` DSC 分片。
- **ares**：`k10-42-02-0a-dsc-cmd` 面板，命令模式，单个 `1080 × 40` 分片，8 bpp。
- [ares DRM 驱动](drivers/gpu/drm/mediatek/mtk_ares.c) 按[小米原厂源码](https://github.com/MiCode/Xiaomi_Kernel_OpenSource/tree/49c02c2de185e3e93951fdad6c4dd9caf453523a) 配置 DSC 和 DSI，通过面板 TE 同步送帧。

### GPU 供电

- [chopin 记录](https://github.com/MT6891-Mainline/docs/blob/main/chopin/linux/archive/GPU-PERF.md) 中 SPMI 未绑定，无法读取 MT6315。本机通过 [PMIF](drivers/spmi/spmi-mtk-pmif.c) 通道 2 绑定 MT6315 USID 7，两路 GPU 电源均读到 750 mV。
- MFG1 解除总线保护时等待 ACK 会卡住初始化。[电源域驱动](drivers/pmdomain/mediatek/mt6893-pm-domains.h) 按原厂顺序写寄存器，仅在启用保护时等待保护 ACK。上电和 SRAM ACK 仍检查。
- Panfrost 和 Mesa 都使用 G77 的真实 ID `0x9080`。参考 [G77 Mesa 补丁](https://github.com/MT6891-Mainline/mesa/commit/522df1ccf13c45168b1c93f07eee9012c2d994cb)。

### 触摸与电量计

- [chopin](https://github.com/MT6891-Mainline/docs/blob/main/chopin/linux/01-boot.md#触摸) 使用 NT36672E。本机是 FT3658U，通过 SPI6 以 5 MHz 读到芯片 ID `0x5652`。
- 本机 BQ27Z561 绑定在 **I²C9 `0x55`**。原厂设备树中 I²C0 的同地址节点不适用。
