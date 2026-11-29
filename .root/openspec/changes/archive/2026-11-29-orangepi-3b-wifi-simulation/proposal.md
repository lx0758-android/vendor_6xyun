# Proposal

## Why

板载 WiFi/蓝牙模组的驱动尚未适配，系统里也没有任何 WiFi 栈：产品树没有声明 `android.hardware.wifi` 特性，也没有提供 WiFi HAL 服务。结果 `SystemServer` 因为 `hasSystemFeature(FEATURE_WIFI)` 为假而完全不启动 `WifiService`（`frameworks/base/services/java/com/android/server/SystemServer.java:2254`），`Context.WIFI_SERVICE` 为 null；`Settings` 的 `WifiVerboseLoggingPreferenceController.updateState()`（`packages/apps/Settings/src/com/android/settings/development/WifiVerboseLoggingPreferenceController.java:61`）直接解引用该空引用，开发者选项的网络页每次 `onResume` 都把 `com.android.settings` 打崩（dropbox `system_app_crash@1795883117549.txt`）。

AOSP 已经自带一套完整的“模拟 WiFi”栈，emulator 与 cuttlefish 长期在用：内核 `mac80211_hwsim` 提供虚拟射频，goldfish 的 `libwifi-hal-emu` 是合法的 vendor wifi HAL 实现，通过 `frameworks/opt/net/wifi/libwifi_hal` 的 soong 选择机制接入 `android.hardware.wifi-service`。本变更把这套栈按项目约束移植到本板：不 fork 上游、不硬编码硬件参数，改动全部收敛在 `vendor/6xyun/` 与板级内核配置中。蓝牙本阶段不引入模拟控制器，但要在规格里显式记录“当前不提供蓝牙栈”的现状与降级要求，避免出现“有开关永远打不开”的半残状态。

## What Changes

- 板级内核以模块形式启用 `cfg80211`、`mac80211` 与 `mac80211_hwsim`，启动后提供虚拟无线接口，作为 WiFi 数据的模拟物理层。
- 板级配置选择 emulator 版 vendor wifi HAL 实现（`BOARD_WLAN_DEVICE := emulator`），并打包 `com.android.hardware.wifi`、`wpa_supplicant`、`hostapd`、`mac80211_create_radios`，使 `android.hardware.wifi-service` 能在 vendor 侧真实提供 `IWifi`。
- 声明 WiFi 系统特性并设置 `wifi.interface`，使 `WifiService` 正常启动、`WifiManager` 非空，消除 Settings 的 NPE 路径。
- 补齐该服务所需的最小 SELinux 规则（netlink、`sys_module` 能力、wlan 版本属性）。
- 显式记录蓝牙现状：**不**声明蓝牙系统特性、**不**打包蓝牙 HAL，并要求系统在缺少蓝牙 HAL 时优雅降级；模拟控制器（`tools/rootcanal`）留作独立变更。
- 明确验收口径：WiFi 可开、可扫描、可与另一个虚拟射频上的模拟 AP 完成关联；不承诺连接真实 AP（真实空口需要 host 侧转发，不在本变更范围）。

## Capabilities

### New Capabilities

- `device/wifi-stack`：定义本板 WiFi 从“内核虚拟射频”到“应用可见能力”的完整契约，包括板级模块交付、HAL 服务与 vendor 实现选择、系统特性与接口属性声明、SELinux 最小权限，以及可观察的开关/扫描/关联行为。沿用 `device/wired-ethernet` 的组织方式，把板级内核模块要求纳入同一个设备能力，而不是拆出单独的 `kernel/*` 能力。
- `device/bluetooth-stack`：定义本阶段蓝牙“明确不提供”的状态契约：不声明特性、不提供 HAL、系统必须优雅降级，并规定后续引入模拟控制器时走独立变更。

### Modified Capabilities

- 无。现有规格中没有任何 WiFi/蓝牙要求需要改写；`device/product-definition` 的“本阶段不引入硬件服务”约束按该规格自带的“后续阶段叠加”场景由本变更按阶段追加，不修改其要求文本。

## Impact

- 内核配置：`kernel-6.18/common/arch/arm64/configs/orangepi3b_gki.fragment`（新增无线模块段，全部 `=m`，遵循 `kernel/config-layering`）
- 内核产物与加载表：`kernel-6.18/out/orangepi3b/dist/`（`cfg80211.ko`、`mac80211.ko`、`mac80211_hwsim.ko` 及 `modules.load`）
- 板级配置：`vendor/6xyun/product/orangepi_3b/BoardConfig.mk`（`BOARD_WLAN_DEVICE`、supplicant/hostapd 私有驱动库）
- 产品配置：`vendor/6xyun/product/orangepi_3b/ProductConfig.mk`（soong 命名空间、产品包、vendor 属性、特性 XML、`wpa_supplicant.conf`）
- SELinux：`vendor/6xyun/product/orangepi_3b/sepolicy/`（新增 `hal_wifi_default` 最小规则）
- 设备清单：WiFi HAL 的 VINTF 片段由 `com.android.hardware.wifi` APEX 自带，不改 `manifest.xml`；蓝牙不新增任何清单条目
- 受影响的既有行为：`com.android.settings` 开发者选项网络页不再崩溃；WiFi 相关系统服务在开机时正常注册；以太网（`device/wired-ethernet`）行为不变
- 不涉及 AOSP 上游代码修改