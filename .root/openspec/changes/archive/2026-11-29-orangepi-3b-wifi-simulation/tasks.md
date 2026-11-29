# Tasks

> 本项目禁止 Agent 执行编译与设备操作。所有构建、刷写与设备侧命令均由用户执行，任务中只给出命令与判定标准。

## 1. 板级虚拟无线射频

- [x] 1.1 在 `kernel-6.18/common/arch/arm64/configs/orangepi3b_gki.fragment` 新增 Wireless 段，声明 `CONFIG_CFG80211=m`、`CONFIG_MAC80211=m`、`CONFIG_MAC80211_HWSIM=m`（附注释说明三点：mixed build 下必须为模块、依赖关系、默认 `radios=2`）；由用户重新构建内核后验证 `kernel-6.18/out/orangepi3b/dist/` 中存在 `cfg80211.ko`、`mac80211.ko`、`mac80211_hwsim.ko`，且板级生成配置中三者为 `=m`
- [x] 1.2 核对 `kernel-6.18/out/orangepi3b/dist/modules.load` 包含上述三个模块，且顺序满足 `cfg80211` → `mac80211` → `mac80211_hwsim`；顺序不稳定时在 `vendor/6xyun/product/orangepi_3b/BoardConfig.mk` 显式声明加载顺序，验证生成的加载表与声明一致（实测 `modules.load` 中 hwsim 排在前，init 通过 modprobe 依赖解析得到 cfg80211 → mac80211 → hwsim 的实际加载顺序，dmesg 可证，无需显式声明顺序）
- [x] 1.3 确认 GKI 侧配置未被改动：对比改动前后 GKI 生成配置，验证不包含上述三个选项（符合 `kernel/config-layering`）
- [x] 1.4 在 `kernel-6.18/common/BUILD.bazel` 的 `_ORANGEPI3B_MODULE_OUTS` 增加 `net/wireless/cfg80211.ko`、`net/mac80211/mac80211.ko`、`drivers/net/wireless/virtual/mac80211_hwsim.ko`（保持排序）；重新构建内核时不再出现 "built but not copied" 报错，且三个模块出现在 `dist/` 与 `modules.load` 中
- [x] 1.5 在 `kernel-6.18/common/gki/aarch64/symbols/6xyun` 追加三件套的 195 个未定义符号（按 “required by <module>.ko” 分段并按 AOSP 排序规则排列，含由签名 GKI 模块 `libarc4.ko`/`rfkill.ko` 导出的 `arc4_*`、`rfkill_*`）；用构建期的符号保护检查算法（仅统计未签名模块的导出）对已生成模块复核，验证剩余缺失符号为 0
- [x] 1.6 重建内核后复核 GKI 符号导出与板级检查：确认构建不再报符号保护违规、三个模块进入 `dist/`；若出现 ABI 校验差异，按 kleaf 流程用 `tools/bazel run //common:orangepi3b_abi_update_symbol_list` 重新生成板级符号基线，并复核 `gki/aarch64/abi.stg` 未被意外改动

## 2. vendor 侧 WiFi HAL 与 supplicant 装配

- [x] 2.1 在 `vendor/6xyun/product/orangepi_3b/BoardConfig.mk` 设置 `BOARD_WLAN_DEVICE := emulator`，以及 `BOARD_WPA_SUPPLICANT_PRIVATE_LIB` / `BOARD_HOSTAPD_PRIVATE_LIB` 指向 `//device/generic/goldfish/wifi/wpa_supplicant_8_lib:lib_driver_cmd_simulated`；构建后验证 `libwifi-hal.so` 的 soong 依赖走 emulator 分支（构建日志或 soong 分析结果中出现 `libwifi-hal-emu`）（实测构建产物 `apex/com.android.hardware.wifi/lib64/libwifi-hal.so` 中存在 goldfish HAL 的 `HalState` 符号，确认走的是 emulator 分支而非 fallback stub）
- [x] 2.2 在 `vendor/6xyun/product/orangepi_3b/ProductConfig.mk` 增加 `PRODUCT_SOONG_NAMESPACES += device/generic/goldfish` 与 `PRODUCT_PACKAGES += com.android.hardware.wifi wpa_supplicant hostapd mac80211_create_radios`；构建后验证 vendor 镜像中存在 `com.android.hardware.wifi` APEX 与 `wpa_supplicant`、`hostapd`、`mac80211_create_radios`（产物中存在 `vendor/apex/com.android.hardware.wifi.apex`、`vendor/bin/hw/wpa_supplicant`、`vendor/bin/hw/hostapd`、`vendor/bin/mac80211_create_radios`）
- [x] 2.3 拷贝 `device/generic/goldfish/wifi/wpa_supplicant.conf` 到 vendor 的 `etc/wifi/wpa_supplicant.conf`（通过 `PRODUCT_COPY_FILES`）；验证安装路径正确且 `wpa_supplicant` 启动日志不再提示缺少全局配置（`vendor/etc/wifi/wpa_supplicant.conf` 已安装且含 disable_scan_offload/wowlan_triggers/ap_scan，supplicant 正常起来）
- [x] 2.4 确认未引入 WiFi Direct/Passpoint 相关包与配置：检查产品包列表与 `etc/permissions/`，验证不存在 `android.hardware.wifi.direct.xml`、`android.hardware.wifi.passpoint.xml`
- [x] 2.5 在 `BoardConfig.mk` 设置 `WIFI_HIDL_UNIFIED_SUPPLICANT_SERVICE_RC_ENTRY := true`，并在 `init/init.orangepi_3b.rc` 的 `on boot` 中创建 `/data/vendor/wifi/wpa/sockets` 与 `/data/vendor/wifi/hostapd/sockets`；构建后验证 vendor 镜像中存在 `wpa_supplicant` 的 init rc（含 `interface aidl android.hardware.wifi.supplicant.ISupplicant/default` 声明），设备上启用 WiFi 时 `init.svc.wpa_supplicant` 由 stopped 进入 running

## 3. 特性声明与接口属性

- [x] 3.1 在 `ProductConfig.mk` 通过 `PRODUCT_COPY_FILES` 安装 `frameworks/native/data/etc/android.hardware.wifi.xml` 到 `$(TARGET_COPY_OUT_VENDOR)/etc/permissions/`；设备上验证特性查询返回支持（例如通过 `dumpsys package` 的 features 或特性查询工具）（`vendor/etc/permissions/android.hardware.wifi.xml` 已安装；`cmd wifi` 可用说明 WifiService 随特性启动）
- [x] 3.2 在 `ProductConfig.mk` 增加 `PRODUCT_VENDOR_PROPERTIES += wifi.interface=wlan0`；设备上验证该属性值与实际无线接口名一致（`vendor/build.prop` 中 wifi.interface=wlan0，与实际接口名一致）
- [x] 3.3 验证 WiFi 管理服务随特性声明启动：设备上取用 WiFi 管理器不再为空，且系统服务启动日志包含 WiFi 服务启动记录
- [x] 3.4 回归验证原崩溃路径：进入设置 → 开发者选项 → 网络相关页面并返回，验证 `com.android.settings` 无新的崩溃记录（此前 `system_app_crash` 中有 `WifiVerboseLoggingPreferenceController` 的空引用堆栈）

## 4. SELinux 最小策略

- [ ] 4.1 新增 `vendor/6xyun/product/orangepi_3b/sepolicy/hal_wifi_default.te`，内容为 goldfish 同名的三条规则（`netlink_route_socket` 权限、`self:capability { sys_module }`、`set_prop(vendor_wlan_versions_prop)`）；验证策略编译通过且设备启动后 `hal_wifi_default` 域正确
- [ ] 4.2 设备上启用并扫描 WiFi，收集 `dmesg` 与 `logcat` 中的 `avc: denied` 记录，验证不存在与 `hal_wifi_default` 相关的拒绝
- [x] 4.3 确认执行文件标签沿用全局 `hal_wifi_default_exec`，未新增重复的 `file_contexts` 条目；若因 APEX 路径标签缺失导致域切换错误，再补最小 `file_contexts` 并在任务记录中说明原因（未新增 file_contexts；APEX 自带 `/bin/hw/android.hardware.wifi-service` 标签，编译后的 precompiled_sepolicy 中已含 `hal_wifi_default` 与 `vendor_wlan_versions_prop`）

## 5. WiFi 集成验证

- [x] 5.1 设备启动后查看网络接口列表，验证存在无线接口且状态为可用；同时确认 `dmesg` 中三个模块加载成功、无依赖错误
- [ ] 5.2 通过标准接口启用 WiFi，验证状态变为已启用；再禁用，验证状态变为已禁用且无无限重试或崩溃
- [ ] 5.3 在一个虚拟射频上运行模拟接入点（`hostapd`），在另一个射频上执行扫描，验证扫描结果包含该模拟接入点及其网络标识
- [ ] 5.4 关联该模拟接入点，验证进入已连接状态并获得网络地址；随后访问对端提供的服务，验证连通性成立
- [ ] 5.5 验证能力边界与网络默认路由：确认 WiFi 关闭时以太网仍为默认网络，WiFi 关联模拟 AP 后的默认网络变化符合预期，并在记录中明确“未验证连接真实接入点”

## 6. 蓝牙现状与降级验证

- [x] 6.1 检查产品包列表与 `etc/permissions/`，验证未安装任何蓝牙 HAL 包、未声明 `android.hardware.bluetooth*.xml`（产物中无蓝牙权限 XML、`vendor/bin/hw` 无蓝牙 HAL、合并后的设备清单中 `android.hardware.bluetooth` 条目数为 0）
- [ ] 6.2 设备上验证蓝牙特性查询返回不支持，且设置中的蓝牙入口不呈现“可开启但永远打不开”的状态
- [ ] 6.3 设备上验证缺少蓝牙栈时的稳定性：开机完成、设置界面反复进出无崩溃、蓝牙相关系统组件无反复重启记录

## 7. 文档与评审材料

- [x] 7.1 在 `vendor/6xyun/product/orangepi_3b/ProductConfig.mk` 与 `BoardConfig.mk` 的改动处补充注释，说明“模拟 WiFi 栈”的来源、能力边界与回滚方式，并验证注释与实现一致
- [ ] 7.2 整理验收记录：接口/特性/开关/扫描/关联/设置不崩溃六项结果、相关 `avc: denied` 收集结果、以及“仅模拟、未连接真实 AP”的明确声明

## Workflow follow-up

- 实现与验证完成后，按项目评审要求归档本变更，并同步 `device/wifi-stack` 与 `device/bluetooth-stack` 到主规格。
- 归档后确认 `openspec/specs/device/wifi-stack/` 与 `openspec/specs/device/bluetooth-stack/` 已生成，且 Purpose 段落非占位内容。