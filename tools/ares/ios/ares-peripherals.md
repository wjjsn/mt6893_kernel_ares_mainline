# ares 外设离线验证

> **我的手机变砖了。不要动 logo 分区。** 以下是开发记录，实机调试命令尚未在这版候选镜像上验证。先按[工作区说明](../README.md)准备外部依赖并设置 `ARES_SUPER`。

构建依赖项目内已有交叉工具链、iDroid 的 Linux CMake 构建目录、D27 DeviceTree 和 Mesa ARM64 sysroot。以下操作只构建和检查本地文件。

```sh
JOBS=8 bash ios/build-ares-xnu.sh
cmake --build ios/out/idroid/ikernel-linux-build -j 5
bash ios/build-ares-peripherals.sh
bash ios/check-ares-peripherals.sh
ARES_PAYLOAD=$PWD/ios/out/idroid/peripherals bash ios/pack-ares-idroid.sh "$PWD/ios/out/idroid/boot-peripherals.img"
bash bringup/build-ares-vk.sh
bash bringup/build-ares-panvk.sh
bash bringup/pack-ares-panvk.sh
bash bringup/check-ares-panvk.sh
```

`out/ares/deps/mesa-g77/ares-src` 为 tupo-not/mesa-panvk-g77 `67c5971`，`mesa-full` 为 Mesa `8a34e9a`。`out/ares/deps/usr/bin/qemu-aarch64` 是 Debian qemu-user 11.1.3。模拟 DRM 仅用于检查，未装入 `out/ares/verify/g77.tar.gz`。`g77/run` 使用包内动态加载器和独立 ICD。模拟器设置实机 product、revision、shader mask，其他寄存器为 Mesa shim 默认值；它检查 JC 是否落在提交的 BO 中、in/out sync 是否存在，不执行 GPU 指令。只有实机 `G77: fence signaled, 1024 SSBO words matched` 才能判定计算读回成功。图形、同步压力和 Metal 仍须另验。

`ios/out/idroid/peripherals` 是 guest 侧更新材料，需配套更新 HAL、registry 和可执行文件。`boot-peripherals.img` 只含 Linux 和 initramfs。`stage-ares-idroid.sh` 用于新系统 staging，不能当作已安装 UFS 的增量更新脚本。

- `ares-idroid-panel` 自动发现 IIO 三轴节点，按 IDSR 消费，支持 IDSN、IDDM、方向。融合采用重力修正，航向相对，尚无实机偏置校准。OS1 SCP 中有 LSM6DSO/AKM09918；未证实 AP 总线或 SCP 消息格式，不能直接创建传感器节点。没有气压计型号和 Android barometer 声明。
- I2C7 的 0x40/0x42 为双 CS35L41，沿用原厂升压参数。缺 MT6885 AFE、板级音频路由和扬声器校准。只有已配置的播放节点才设置 `ARES_PCM=/dev/snd/pcmC…D…p`。音频桥以 idroid 身份连接同 UID 的 volume.sock，未收到音量前静音。
- 原厂后主摄 OV64B40、前摄 OV16A1Q、微距 GC02M1、超广角 IMX355。仅编入匹配的 IMX355 驱动，未创建虚构的 CSI 接收器。相机桥要求已配置的单平面 NV12 MMAP 捕获节点，`ARES_REAR`/`ARES_FRONT` 与 `ARES_CAMERA_SIZE=宽x高` 指定输入。staging 时 `ARES_CAMERA_PROFILE` 指向 fwprep camera 的能力 JSON，尺寸与节点一致；预览和快门共用捕获尺寸。

## B 槽 radio 候选版

在上面的内核、guest 构建后运行。`ARES_SUPER` 可指定 OS1 sparse super.img，脚本只提取选定的 11 个文件。`bringup/port-radio.py` 处理 `ios/out/radio-src` 中的 MiCode 构建副本，原始参考文件在 `out/ares/refs/micode-ares-r`。更换参考版本时使用新的构建目录。当前 Linux 7.4 的模块不支持卸载。

```sh
bash ios/build-ares-radio.sh
bash ios/check-ares-peripherals.sh
ARES_RADIO=1 ARES_PAYLOAD=$PWD/ios/out/idroid/peripherals bash ios/pack-ares-idroid.sh "$PWD/ios/out/idroid/boot-radio.img"
bash ios/check-ares-radio-qemu.sh
```

QEMU 使用同一 Image、独立测试 init、无磁盘的 virt，日志 `ios/out/idroid/radio-qemu.log`。只检查模块加载和缺设备时的错误路径。实机候选版进入原串口 shell，先保存 Windows 串口输出。以下操作仅在实机测试阶段执行，逐条运行并观察 `dmesg`，无需重新编译。模块按需加载，USB 和串口启动不依赖测试结果。

| 串口命令 | 判断依据 |
| --- | --- |
| `ares-hw status` | 模块、IRQ、PCM、IIO、视频、网络、pstore 和内核日志 |
| `ares-hw conn` | 供电、GALS、SPM、AXI、时钟及 `Consys HW version id(0x20010101)`，随后关电 |
| `ares-hw gps` | `/dev/gpsdl0`、`/dev/gpsdl1` 及平台绑定，核对 7 个 IRQ 注册日志 |
| `ares-hw l1`、`ares-hw l5` | 分别打开链路，最多读取 512 字节并保存到 `/tmp/gpsdl0.bin`、`/tmp/gpsdl1.bin`。15 秒未收到数据可能还需 mnld 的初始化命令；数据包不代表定位 |
| `ares-hw bt`、`ares-hw bt-off` | BTIF、固件和 HCI 控制器上下电；检查 hci0 和 HCI 初始化日志 |
| `ares-hw wifi` | SOC3_0 保留内存、IRQ、5 个固件/配置文件、A-die 和双 VCN33；Gen4m 网络驱动尚未接入 |
| `ares-hw nfc` | nfc0 初始化后 8 秒内贴卡，要求返回目标编号及协议掩码 |
| `ares-hw fp`、`ares-hw fp-off` | 等待 10 秒比较触摸前后 IRQ，解绑断电。未接入 TEE 认证 |
| `ares-hw scp` | 连读 5 次预期 NanoHub FIFO，偏移由 OS1 内存表推断；需验证头部、时间戳和写指针持续变化。不会启动 SCP 或发送 IPI |
| `ares-hw camera gc02m1` | 可换 `imx355`、`ov16a1q`、`ov64b40`。仅对指定地址读芯片 ID，需先具备供电、MCLK 和复位条件；NACK 不能判定芯片缺失 |
| `ares-hw audio` | 核对 7-0040/42 驱动绑定、ALSA 列表。路由可用后加参数 `/dev/snd/pcmC0D0p`（按实际节点）测试 48000 帧静音写入。原厂输出 I2S3、反馈 I2S0 |
| `/opt/idroid/ares-idroid-local --mount-only` 后 `ares-hw save` | 将 dmesg、IRQ、pstore 和采样保存至 `/mnt/idroid/ares-logs/<boot_id>/`，重启后再次运行可保存上一轮 pstore |

无线每次只测一个子系统，切换前关闭当前链路并确认 `users=0`，出现 `fault=Y` 时先保存日志并重启。当前后端未实现整芯片复位、Android 私有时钟缓冲控制和 EMI MPU 配置；需实机验证固件留下的时钟与 EMI 访问权限。GPS 和蓝牙尚无 iKernel 服务接入。`boot-radio.img` 不自动覆盖 UFS 上的 guest 文件。

检查日志见 `ios/out/idroid/peripherals-check.log`、`out/ares/verify/g77-shim.log`、`out/ares/verify/ares-vk-lvp.log`。原厂清单由 `python3 bringup/os1-inventory.py 路径/super.img` 只读生成。
