# Redmi K40 Gaming / 红米 K40 游戏增强版（ares）主线 mainline Linux · 天玑 1200 / MT6893 · Mali-G77 Panfrost · DRM/KMS

> [!CAUTION]
> **我的手机黑砖了。**
>
> **不要动 logo 分区。**

*手机已报废，后续不会有更新了*

- **实测机型**：Redmi K40 游戏增强版 `M2012K10C`（`ares`）。POCO F3 GT 未验证。
- **发布镜像**：启动到 BusyBox 诊断环境，通过 USB 串口操作。镜像不含 Mesa 或图形桌面。

## 刷入 B 槽

K40G 用 `fastboot boot` 会报 `boot image decapsulate fail!`，不要用这个命令。只刷 `boot_b`，保留 A 槽 Android。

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

## 功能状态

### 实机已验证

- **启动与调试**：8 核上线、BusyBox、USB CDC ACM 串口、硬件看门狗、跨重启 ramoops 日志。
- **显示**：DRM 控制台、1080 × 2400 @ 60 Hz、原子提交、TE vblank、翻页、熄屏与恢复。
- **GPU**：Panfrost 识别 Mali-G77 MC9，创建 `/dev/dri/renderD128`。GPU 作业、内存回读和断电后重新渲染均通过。
- **存储**：识别 256 GB UFS 和 GPT 分区。只读回验确认 `boot_b` 与刷入镜像一致，`boot_a` 哈希未变。
- **电源**：MT6359、RTC 闹钟中断、BQ27Z561 电量计、MT6360 充电与 ADC。
- **仅在另一个 Mesa 测试镜像验证**：同一内核搭配 Mesa 25.0.7，OpenGL ES 3.1 三角形渲染、像素回读和 GBM/KMS 翻页均通过。
- **iDroid**：从内置 UFS 的 100 GiB `ares-idroid` 分区启动 iOS 27.2.1，进入主屏。实机验证了电量上报、背光写入和电源/音量键事件传递。新版 iKernel 与外设组合尚未实机复测。

### 当前外设开发版（未上机）

ARM64 内核和 7 个模块已编译通过。QEMU 验证了 NFC、指纹模块加载和缺少设备时的错误处理。

板级接线和固件配置参考了实机设备树及小米 OS1.0.4.0.TKJCNXM 原厂镜像。下表链接指向移植时参考的外部源码，其中小米内核和联发科无线模块均取自 MiCode 的 `ares-r-oss` 分支。

| 硬件 | 已完成 | 仍待验证或实现 |
| --- | --- | --- |
| Mali-G77 MC9 | 基于 [tupo-not 的 G77 分支][g77] 构建 PanVK，参考 [PanVK-rynx][rynx] 修正任务调度，采用 [Mesa 上游 DRM 队列][mesa-jm]；软件 Vulkan 通过计算和绘制读回 | 真机 Vulkan、稳定性及 Metal 转译 |
| 无线公共平台 | 参考 [MT6893 上电时序][conn-pos]和 [PMIC 驱动][conn-pmic]，接入 CONN 电源域、稳压器、总线保护、时钟和芯片 ID 检查 | 实机上下电、时钟缓冲、EMI 权限、整芯片复位及多无线并发 |
| GPS / GNSS | 移植 [L1/L5 数据链路][gps-dl]、7 路中断、DMA 和保留内存，提供 `gpsdl0`、`gpsdl1` 采样工具 | 实机收包、GNSS 用户态初始化和定位；尚无坐标输出 |
| 蓝牙 | 移植 [BTIF][btif] 和 [Connac2][connac2]，接入固件加载和 Linux HCI 接口 | 控制器启动、扫描、配对和数据传输 |
| Wi-Fi | 参考 [Gen4m SOC3_0][soc3]，实现资源、固件和双 VCN33 供电检查 | Gen4m 尚未适配 Linux 7.4，不能联网 |
| NFC | 参考 [ST21NFC 原厂驱动][st21]的复位时序和帧格式，实现 I²C/NCI 驱动及寻卡工具 | 控制器初始化和实卡识别 |
| 侧边指纹 | 参考 [FPC1022][fpc] 和 [Goodix][goodix] 两套驱动，实现 VFP 供电、复位和触摸中断计数 | 确认实际型号；未接入 TEE 认证或 Touch ID |
| 加速度计、陀螺仪、磁力计 | 参考 [SCP 保留内存布局][scp]和 [NanoHub 驱动][nanohub]，实现 FIFO 只读诊断、IIO 桥和姿态融合测试 | SCP 启动、IPI 通信和真实采样；未确认有气压计 |
| 音频 | 参考 [MT6885/MT6359 声卡驱动][audio]配置双 CS35L41，完成 PCM 静音写入工具和 iDroid 音频桥 | [MT6885 AFE][afe]、I²S3 输出、I²S0 反馈、功放校准及实际出声 |
| 相机 | 按 [GC02M1][gc02]、[IMX355][imx355]、[OV16A1Q][ov16]、[OV64B40][ov64] 原厂驱动实现 I²C2/4/8 芯片 ID 读取，完成 NV12 桥 | 供电、MCLK、复位、[SENINF][seninf]、RAW 取图和 ISP；四摄均未出图 |

用户态桥基于 [tiann/iDroid][idroid]。GPS 和蓝牙目前只接到 Linux，尚未接入 iKernel 服务。

[g77]: https://github.com/tupo-not/mesa-panvk-g77/tree/67c5971ab0d7faf6db2ce8f6e63c5d81c5739f7a/src/panfrost/vulkan/jm
[rynx]: https://github.com/ryanistr/PanVK-rynx/tree/7b410fb98cc815bac58660c08100e7a37d968fb2
[mesa-jm]: https://gitlab.freedesktop.org/mesa/mesa/-/blob/8a34e9a029fcc03faf58edbaa1bdeada1e3f3a02/src/panfrost/vulkan/jm/panvk_vX_gpu_queue.c
[conn-pos]: https://github.com/MiCode/MTK_kernel_modules/blob/09a1404210489b551358379005450416f0063588/connectivity/conninfra/platform/mt6893/mt6893_pos.c
[conn-pmic]: https://github.com/MiCode/MTK_kernel_modules/blob/09a1404210489b551358379005450416f0063588/connectivity/conninfra/platform/mt6893/mt6893_pmic.c
[gps-dl]: https://github.com/MiCode/MTK_kernel_modules/tree/09a1404210489b551358379005450416f0063588/connectivity/gps/data_link
[btif]: https://github.com/MiCode/Xiaomi_Kernel_OpenSource/tree/49c02c2de185e3e93951fdad6c4dd9caf453523a/drivers/misc/mediatek/btif/common
[connac2]: https://github.com/MiCode/MTK_kernel_modules/tree/09a1404210489b551358379005450416f0063588/connectivity/bt/mt66xx/connac2
[soc3]: https://github.com/MiCode/MTK_kernel_modules/tree/09a1404210489b551358379005450416f0063588/connectivity/wlan/core/gen4m/chips/soc3_0
[st21]: https://github.com/MiCode/Xiaomi_Kernel_OpenSource/blob/49c02c2de185e3e93951fdad6c4dd9caf453523a/drivers/misc/mediatek/nfc/st21nfc/st21nfc.c
[fpc]: https://github.com/MiCode/Xiaomi_Kernel_OpenSource/blob/49c02c2de185e3e93951fdad6c4dd9caf453523a/drivers/input/fingerprint/fpc/fpc1022_tee.c
[goodix]: https://github.com/MiCode/Xiaomi_Kernel_OpenSource/blob/49c02c2de185e3e93951fdad6c4dd9caf453523a/drivers/input/fingerprint/goodix_cap/gf_spi_tee.c
[scp]: https://github.com/MiCode/Xiaomi_Kernel_OpenSource/blob/49c02c2de185e3e93951fdad6c4dd9caf453523a/drivers/misc/mediatek/scp/mt6885/scp_reservedmem_define.h
[nanohub]: https://github.com/MiCode/Xiaomi_Kernel_OpenSource/blob/49c02c2de185e3e93951fdad6c4dd9caf453523a/drivers/misc/mediatek/sensors-1.0/sensorHub/SCP_nanoHub/SCP_nanoHub.c
[audio]: https://github.com/MiCode/Xiaomi_Kernel_OpenSource/blob/49c02c2de185e3e93951fdad6c4dd9caf453523a/sound/soc/mediatek/mt6885/mt6885-mt6359.c
[afe]: https://github.com/MiCode/Xiaomi_Kernel_OpenSource/tree/49c02c2de185e3e93951fdad6c4dd9caf453523a/sound/soc/mediatek/mt6885
[gc02]: https://github.com/MiCode/Xiaomi_Kernel_OpenSource/blob/49c02c2de185e3e93951fdad6c4dd9caf453523a/drivers/misc/mediatek/imgsensor/src/common/v1_1/gc02m1sunny_mipi_raw/gc02m1sunnymipi_Sensor.c
[imx355]: https://github.com/MiCode/Xiaomi_Kernel_OpenSource/blob/49c02c2de185e3e93951fdad6c4dd9caf453523a/drivers/misc/mediatek/imgsensor/src/common/v1_1/imx355sunny_mipi_raw/imx355sunnymipiraw_Sensor.c
[ov16]: https://github.com/MiCode/Xiaomi_Kernel_OpenSource/blob/49c02c2de185e3e93951fdad6c4dd9caf453523a/drivers/misc/mediatek/imgsensor/src/common/v1_1/ov16a1qofilm_mipi_raw/ov16a1qofilmmipiraw_Sensor.c
[ov64]: https://github.com/MiCode/Xiaomi_Kernel_OpenSource/blob/49c02c2de185e3e93951fdad6c4dd9caf453523a/drivers/misc/mediatek/imgsensor/src/common/v1_1/ov64b40sunny_mipi_raw/ov64b40sunnymipiraw_Sensor.c
[seninf]: https://github.com/MiCode/Xiaomi_Kernel_OpenSource/tree/49c02c2de185e3e93951fdad6c4dd9caf453523a/drivers/misc/mediatek/imgsensor/src/mt6885/seninf
[idroid]: https://github.com/tiann/iDroid/tree/fba7da705691aa86ab20ddb2405dc8f0347ea69f

### 当前限制

- **显示**：依赖 LK 预初始化面板和 PHY，仅验证 60 Hz。
- **GPU**：固定约 350 MHz，暂无动态调频。
- **触摸**：FT3658U 已注册 evdev，新版触摸桥仍需实机复测。
- **Type-C**：固定为受电端和 USB 设备。方向识别、对端检测和 PD 未验证。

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
