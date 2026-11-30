# Proposal

## Why

OrangePi-3B v1.1 的板载无线组合芯片是 CDW-20U5622（UNISOC UWE5622），WiFi 与蓝牙共用一颗芯片、共用 SDIO 传输。当前系统里 WiFi 是 `mac80211_hwsim` 模拟栈，蓝牙则完全不提供：`device/bluetooth-stack` 仍停留在"不声明特性、不提供 HAL"的阶段契约，`device/wifi-stack` 的能力边界也只到"模拟接入点"。这使板子成为一块"没有真实无线连接能力"的开发板。

内核 6.18 是 AOSP 官方内核，树内没有任何 `uwe5622`/`sprdwl`/`sprdbt` 驱动（compatible 全树无命中），因此这不是调参数，而是要把一个树外厂商驱动、固件和两套用户态 HAL 接进 AOSP。做完之后，这块板子剩下的硬件缺口就只有 GNSS 和可选的解码器。

## What Changes

- **内核**：把 UWE5622 驱动（`uwe5622_bsp_sdio`、`sprdwl_ng`、`sprdbt_tty`）vendor 进 AOSP 内核树，按 `kernel/config-layering` 以模块交付，不进入共享 GKI；保留驱动内建的蓝牙厂商初始化（PSKEY / RF / 核心使能）。
- **固件**：把 `wcnmodem.bin`、`bt_configure_pskey.ini`、`bt_configure_rf.ini` 与 WiFi 板级 `.ini` 安装到 `/vendor/firmware/`，由 ueventd 固件加载路径提供给内核。
- **蓝牙 HAL**：新增 vendor AIDL `IBluetoothHci` 实现，直接拥有 `/dev/ttyBT0`（H4），通过 `/dev/rfkill` 触发内核驱动的上电与厂商初始化。不引入 `btattach`、`hci_uart`、内核 `hci0` 或闭源 `hciattach_opi`。
- **蓝牙产品化**：声明 `android.hardware.bluetooth` / `android.hardware.bluetooth_le` 特性，打包 AOSP 默认蓝牙音频 HAL 与 `audio.bluetooth.default`，补齐 `class_of_device`、profile 开关、HAL 初始化超时等属性，并补充 tty/rfkill 的设备节点权限与最小 SELinux 域。
- **WiFi HAL**：把 `BOARD_WLAN_DEVICE` 从 `emulator` 切到 `unisoc`，提供 AOSP 期望但不存在的 `libwifi-hal-uni`（以 stub 表为底座，实现初始化、特性集、有效信道、国家码等必要项），保留 `mac80211_hwsim` 作为可选诊断回退。
- **规格**：`device/bluetooth-stack` 从"明确不提供"改为真实控制器契约；`device/wifi-stack` 从"模拟射频"改为真实空口契约。两者都保持原有"只通过板级配置实现、不修改上游 AOSP"的约束。

**BREAKING**：`device/wifi-stack` 的验收口径由"仅模拟接入点"变为"真实接入点"；原模拟栈保留为调试回退，但不再是验收对象。

## Capabilities

### New Capabilities

无。按 `device/wired-ethernet` 与既有 `device/wifi-stack` 的组织方式，内核驱动、固件与 HAL 同属一个设备能力，不拆出单独的 `kernel/*` 能力。

### Modified Capabilities

- `device/bluetooth-stack`：由"不声明蓝牙特性、不提供蓝牙 HAL、优雅降级"改为"以 UWE5622 组合芯片提供真实经典蓝牙与 BLE"，新增驱动/固件、HCI 传输、HAL、特性声明、音频通路与安全上下文要求，并删除"禁止提供蓝牙"的约束。
- `device/wifi-stack`：由"虚拟射频 + 模拟接入点"改为"UWE5622 真实空口"，新增内核驱动与固件、vendor WiFi HAL、真实扫描与关联要求；删除"能力边界必须标注为模拟"的验收口径，保留模拟栈作为回退能力。

## Impact

- 内核：`kernel-6.18/common/drivers/net/wireless/uwe5622/`（新增）、无线 Kconfig/Makefile、`arch/arm64/configs/orangepi3b_gki.fragment`、`rk3566-orangepi-3b.dtsi`（固件路径属性）。
- 厂商源码：`vendor/6xyun/source/hardware/bluetooth/`（新增 HCI HAL）、`vendor/6xyun/source/hardware/wifi/`（新增 `libwifi-hal-uni`）、固件预编译目录。
- 产品树：`BoardConfig.mk`（`BOARD_WLAN_DEVICE`、模块清单）、`ProductConfig.mk`（包、特性 XML、属性）、`etc/ueventd.rc`、`sepolicy/`。
- 既有行为：模拟 WiFi 不再默认启用；蓝牙特性从"不支持"变为"支持"，设置界面会出现蓝牙开关；开机时多出 `uwe5622` 相关模块与 BT HAL 服务。
- 不在范围：v2.1/AP6256 硬件版本、GNSS、WiFi P2P/NAN/RTT、LE Audio 与蓝牙 offload 通路、解码器。
- 不涉及上游 AOSP 源码修改；`libwifi-hal-uni` 与 BT HAL 均以 vendor 模块提供。