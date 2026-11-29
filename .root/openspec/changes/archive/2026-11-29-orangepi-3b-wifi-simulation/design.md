# Design

## Context

动机见 `proposal.md` — Why。与实现相关的现状约束与证据：

- 上层 WiFi 框架齐全：`com.android.wifi` APEX 由 `build/make/target/product/base_system.mk:90` 引入，`WifiService` 只在特性存在时启动（`frameworks/base/services/java/com/android/server/SystemServer.java:2254`）。
- WiFi HAL 是 AIDL `android.hardware.wifi.IWifi`（`hardware/interfaces/wifi/aidl/default`），它并不直接操作驱动，而是通过 `dlsym` 查找 `init_wifi_vendor_hal_func_table`（`wifi_legacy_hal_factory.cpp:99,220`）加载 vendor 侧的 legacy wlan HAL 实现。
- AOSP 已有现成的“虚拟射频用的 vendor HAL”：`device/generic/goldfish/wifi/wifi_hal` 导出 `init_wifi_vendor_hal_func_table`（`wifi_hal.cpp:418`），用 `NETLINK_ROUTE`（`netlink.cpp:65`）通过 nl80211 操作 `mac80211_hwsim` 创建的无线接口。
- vendor HAL 的实现选择由 soong config `wifi.board_wlan_device` 决定（`build/make/core/board_config_wifi.mk:22`），其中 `emulator` 分支链接 `libwifi-hal-emu`（`frameworks/opt/net/wifi/libwifi_hal/Android.bp:184`），最终产出 `libwifi-hal`（同文件 `:222`）。
- 板级内核是 mixed build：板级没有独立 vmlinux，三态选项写成内建会被静默丢弃，必须以模块声明（`openspec/specs/kernel/config-layering/spec.md`）。`MAC80211` 依赖 `CFG80211`、`MAC80211_HWSIM` 依赖 `MAC80211`（`kernel-6.18/common/net/mac80211/Kconfig`、`kernel-6.18/common/drivers/net/wireless/virtual/Kconfig`）。
- `mac80211_hwsim` 默认参数 `radios=2`（`kernel-6.18/common/drivers/net/wireless/virtual/mac80211_hwsim_main.c:49`），模块加载即产生两个可用的无线接口。
- 蓝牙侧：模拟控制器 `rootcanal` 只有 host 变体（`tools/rootcanal/Android.bp:353`），设备侧 emulator 依赖 virtio-console 转发（`device/google/cuttlefish/guest/commands/bt_vhci_forwarder/main.cpp`），新 BT HAL 只支持 UART 传输（`hardware/interfaces/bluetooth/bluetooth_hal/include/public/bluetooth_hal/hal_types.h:338`），因此本阶段没有可直接复用的设备侧模拟蓝牙 HAL。

```mermaid
graph LR
    A["Settings / WifiManager"] --> B["WifiService + wificond<br/>com.android.wifi APEX"]
    B --> C["android.hardware.wifi-service<br/>IWifi (AIDL)"]
    C -->|dlsym init_wifi_vendor_hal_func_table| D["libwifi-hal<br/>frameworks/opt/net/wifi/libwifi_hal"]
    D -->|board_wlan_device=emulator| E["libwifi-hal-emu<br/>device/generic/goldfish/wifi/wifi_hal"]
    E -->|NETLINK_ROUTE / nl80211| F["cfg80211 + mac80211"]
    F --> G["mac80211_hwsim<br/>wlan0 / wlan1"]
    B --> H["wpa_supplicant / hostapd"]
    H --> G
```

## Goals / Non-Goals

**Goals:**

- 用 AOSP 既有入口把 emulator 的模拟 WiFi 栈完整移植到本板，不 fork 上游、不新增自研 HAL。
- 内核侧只新增板级模块，不动 GKI 配置，保持 `kernel/config-layering` 的分层约束。
- 让 WiFi 从“未声明特性”变为“真能力可用”，从而消除 Settings 的空引用崩溃路径，而不是在上游加判空。
- 明确蓝牙在本阶段为“显式不提供”，并把后续引入模拟控制器的边界写进规格。

**Non-Goals:**

- 不提供真实空口能力：不引入 host 侧 wmediumd/virtio-wifi，不承诺连接真实接入点。
- 不启用 WiFi Direct / Passpoint / Aware：本阶段只声明基础 WiFi 特性，相应地不声明这些扩展特性。
- 不实现蓝牙模拟（rootcanal 移植、UART/pty 桥、自定义 transport 均不在本变更）。
- 不调整网络默认路由策略与以太网行为。

## Decisions

### 决策 1：复用 emulator 的模拟 WiFi 栈，而不是自研或空壳 HAL

采用 AOSP 现有三件套：`libwifi-hal-emu`（vendor legacy HAL 实现）+ AIDL `android.hardware.wifi-service` + `mac80211_hwsim`（虚拟射频）。

理由：

- `libwifi-hal` 的 soong 选择机制就是为这种“换 vendor 实现”设计的，选 `emulator` 只改板级变量，不需要改框架或 HAL 源码。
- 该组合在 emulator / cuttlefish 中已被长期验证，包含扫描、关联、`wpa_supplicant`/`hostapd` 的完整链路。
- 规格要求 HAL 真驱动射频；“全返回不支持”的 fallback 实现（`libwifi-hal-fallback`，`frameworks/opt/net/wifi/libwifi_hal/Android.bp:199` + `wifi_legacy_hal_stubs.cpp`）只能让 `WifiManager` 存在，不能满足可扫描/可关联的验收。

备选方案（否决）：

- 只声明特性、不装 HAL：`WifiManager` 变成非空但持久不可用，属于“有开关永远打不开”，且 `wificond` 会持续报错。
- 自研 stub HAL：需要模拟完整的 nl80211 语义，工作量远大于移植，且维护成本高。

### 决策 2：内核选项全部 `=m`，且只出现在板级 fragment

在 `kernel-6.18/common/arch/arm64/configs/orangepi3b_gki.fragment` 增加：

```
CONFIG_CFG80211=m
CONFIG_MAC80211=m
CONFIG_MAC80211_HWSIM=m
```

理由与约束：

- mixed build 下板级没有 vmlinux，`=y` 会被丢弃，必须 `=m`；这同时满足“外设驱动不进入 GKI”的既有规格。
- `MAC80211` 依赖 `CFG80211`、`MAC80211_HWSIM` 依赖 `MAC80211`，三者必须是同一层声明，否则会在生成配置校验阶段报依赖不满足。
- 模块进入 `dist/` 后由 `BoardConfig.mk` 的 wildcard 自动纳入 vendor_boot 与加载表（`vendor/6xyun/product/orangepi_3b/BoardConfig.mk:69-75`），无需手工维护列表。
- kleaf 还要求板级 target 显式声明模块清单：不把三个 `.ko` 加入 `common/BUILD.bazel` 的 `_ORANGEPI3B_MODULE_OUTS` 时，构建会报 "built but not copied" 并失败，模块也不会进入 `dist/`。

备选方案（否决）：把三个选项放进 GKI 配置。违反 `kernel/config-layering`，且会把测试用驱动塞进所有产品共享的内核。

### 决策 3：WiFi 符号依赖通过厂商 KMI 白名单放行

在 `gki/aarch64/symbols/6xyun` 追加 `cfg80211`/`mac80211`/`mac80211_hwsim` 的 195 个未定义符号，按“required by <module>.ko”分段并按 AOSP 符号列表的排序规则（忽略大小写与下划线）保持段内有序。

背景：GKI 的 vmlinux 用 `TRIM_UNUSED_KSYMS` 只保留符号白名单里的导出，而这份 GKI 从未启用过 cfg80211/mac80211，因此这些通用网络/加密/skb 接口在编译时被当作“无人使用”裁掉；板级 `.ko` 只要引用白名单之外的符号就会被构建期检查拒绝（`build/kernel/abi/check_buildtime_symbol_protection.py`），即使构建通过也无法在运行时加载。

理由与约束：

- 按 `kernel/kmi-contract` 规格，板级符号必须进厂商白名单（本板为 `6xyun`），并随共享内核重建生效：该文件同时是 `kernel_aarch64` 的 `additional_kmi_symbol_lists` 成员（`common/BUILD.bazel:207`）与板级 `kmi_symbol_list`（`common/BUILD.bazel:1244`），因此加进去后 GKI 会保留导出，板级检查也会通过。
- 其中 `arc4_crypt`/`arc4_setkey` 与 `rfkill_*` 由**签名 GKI 模块**（`libarc4.ko`、`rfkill.ko`）导出，构建期检查只统计未签名模块的导出，所以这些符号同样必须进白名单；这也是第一轮遗漏 9 个符号的原因。
- 白名单追加属于“新增导出”，`orangepi3b_abi` 是 `kmi_symbol_list_add_only = True` 的纯增量基线，不需要改写 `gki/aarch64/abi.stg`（那份定义只覆盖 GKI 公开接口）。
- 官方更新方式是 `tools/bazel run //common:orangepi3b_abi_update_symbol_list`；本次为保留文件的“required by …”注释结构而按同一格式手工追加。

备选方案（否决）：把三件套编译进 GKI vmlinux（`=y`）。既违反 `kernel/config-layering` 的“外设驱动不进 GKI”，也会把测试用射频驱动塞进所有产品的共享内核；而且模块侧仍需白名单，收益有限。

### 决策 4：射频数量用模块默认参数，不引入建射频服务

`hwsim` 默认 `radios=2`，加载即得 `wlan0`（STA）与 `wlan1`（可作模拟 AP）。因此：

- 启动路径不需要额外的 init 服务、不需要为 `mac80211_create_radios` 单独补 sepolicy，减少开机依赖。
- 仍把 `mac80211_create_radios` 打进镜像作为调试手段（与 cuttlefish 的 `init.wifi.sh` 用法一致），但不参与默认启动流程。

备选方案（否决）：默认用 `mac80211_create_radios` 建射频并固定 MAC 前缀。它引入一次性 root 服务、netlink 权限与 `sys_module` 之外的策略面，收益仅是 MAC 可定制，不值得放进最小可用路径。

### 决策 5：服务用 vendor APEX `com.android.hardware.wifi` 打包

`PRODUCT_PACKAGES += com.android.hardware.wifi`，而不是直接装 `/vendor/bin/hw/android.hardware.wifi-service`。

理由：

- APEX 自带 VINTF 片段与 `file_contexts`（`hardware/interfaces/wifi/apex/file_contexts`），不需要在 `manifest.xml` 里手写 `IWifi` 声明，也不需要额外的执行文件标签。
- 与 cuttlefish 的做法一致（`device/google/cuttlefish/shared/device.mk:537`），减少“本板特有时序”带来的偏差。
- APEX 的 init rc 已声明服务用户 `wifi`、组 `wifi gps` 与能力 `NET_ADMIN NET_RAW SYS_MODULE`（`hardware/interfaces/wifi/aidl/default/android.hardware.wifi-service.rc`），与模拟栈需求一致。

备选方案：`PRODUCT_PACKAGES += android.hardware.wifi-service`（goldfish 的做法）。可行但需要自行保证执行文件标签与清单片段，且与 APEX 的 override 关系更绕，故选 APEX。

### 决策 6：supplicant/hostapd 使用 emulator 的私有驱动命令库

在 `BoardConfig.mk` 设置：

```
BOARD_HOSTAPD_PRIVATE_LIB   := //device/generic/goldfish/wifi/wpa_supplicant_8_lib:lib_driver_cmd_simulated
BOARD_WPA_SUPPLICANT_PRIVATE_LIB := //device/generic/goldfish/wifi/wpa_supplicant_8_lib:lib_driver_cmd_simulated
```

理由：该库实现 Android 需要的 `wpa_driver_nl80211_driver_cmd`（`driver_cmd_nl80211.c:30`），用于驱动侧的 `STOP/START` 等命令；不设置时构建会退回 stub lib（`external/wpa_supplicant_8/board_config_wpa_supplicant.mk:74-78`），行为与 emulator 不一致，排查问题时会引入额外变量。

### 决策 7：只声明基础 WiFi 特性，接口名走系统属性

- `PRODUCT_COPY_FILES` 只追加 `frameworks/native/data/etc/android.hardware.wifi.xml`；不声明 `wifi.direct` / `wifi.passpoint`，因为对应能力未启用，声明会造成能力与实现不一致（与 `device/wired-ethernet` 的“向应用声明能力”要求同构）。
- `PRODUCT_VENDOR_PROPERTIES += wifi.interface=wlan0`，与运行期实际接口名对齐；不声明 `wifi.direct.interface`，避免为未提供的 P2P 留悬念。

### 决策 8：SELinux 只补最小规则

新增 `vendor/6xyun/product/orangepi_3b/sepolicy/hal_wifi_default.te`，从 goldfish 的同名文件照搬三条：

- `netlink_route_socket` 的 create/bind/write/read/nlmsg 权限（HAL 用 `NETLINK_ROUTE` 做 nl80211 通信）。
- `self:capability sys_module`（服务 rc 已声明 `SYS_MODULE` 能力，用于驱动/射频相关操作）。
- `set_prop(hal_wifi_default, vendor_wlan_versions_prop)`。

执行文件标签沿用全局 `hal_wifi_default_exec`（`system/sepolicy/vendor/file_contexts:139`）。当前系统处于宽容模式（`device/hal-selinux`），策略缺失不会阻断开机，但规格要求相关拒绝必须为零，所以仍按最小集补齐。

### 决策 9：supplicant 以 AIDL 服务形式由 init 拉起

在 `BoardConfig.mk` 设置 `WIFI_HIDL_UNIFIED_SUPPLICANT_SERVICE_RC_ENTRY := true`，并在 `init.orangepi_3b.rc` 的 `on boot` 中创建 `/data/vendor/wifi/{wpa,hostapd}/sockets`。

理由：

- 该开关让 `wpa_supplicant` 模块自带 `aidl/android.hardware.wifi.supplicant-service.rc`，声明 `interface aidl android.hardware.wifi.supplicant.ISupplicant/default`；不设置时二进制没有 init rc，`SupplicantManager` 起不来，WiFi 会一直停在 enabling（`external/wpa_supplicant_8/board_config_wpa_supplicant.mk:89-91`、`external/wpa_supplicant_8/wpa_supplicant/Android.bp:1586-1589`）。
- 该 rc 使用 `-O/data/vendor/wifi/wpa/sockets`，目录必须预先存在；emulator、cuttlefish 与 yukawa 都在厂商 rc 中创建同名目录（`device/generic/goldfish/init/init.ranchu.rc:80-82`），本板沿用同一写法。
- `hostapd` 模块自带 `hostapd.android.rc` 与 `android.hardware.wifi.hostapd` 清单片段，安装后即可作为模拟接入点使用，无需额外配置。

### 决策 10：蓝牙显式不提供

- 不 copy `android.hardware.bluetooth*.xml`，不打包 BT HAL，不声明蓝牙接口。
- 理由：BT HAL 只有 UART 传输路径，设备侧没有可用的模拟控制器，若强行声明特性会得到“可开关但永远打不开”的最差状态；而缺少 BT HAL 时框架能优雅降级，不会像 WiFi 那样产生空引用崩溃。
- 后续若引入，独立变更需要同时解决：rootcanal 的设备侧构建、控制器到 HAL 的传输桥（socket/pty）、特性声明与验收。

## Risks / Trade-offs

- [只能连模拟 AP] → 在规格中显式声明能力边界，验收不以真实 AP 为条件；需要真实能力时另起变更引入 host 侧转发。
- [两个虚拟射频互相可见，扫描结果包含模拟 AP 自身] → 测试脚本按 SSID/接口显式指定目标，验收记录中固定使用同一套命名，避免“扫描到即通过”的模糊判定。
- [内核模块加载顺序] → `modules.load` 由构建生成，加载器按依赖解析；任务中要求核对 `dist/modules.load` 顺序与 `dmesg` 中模块加载结果，顺序不稳时在 `BoardConfig.mk` 显式声明。
- [WiFi 连通后可能改变默认网络] → 验证以太网时保持 WiFi 断开；验收记录分别给出“WiFi 关闭/开启”两种状态下的默认网络。
- [宽容模式掩盖策略缺陷] → 任务要求收集 `avc: denied` 证据，即使当前不阻断也要补齐最小规则。
- [上游行为变化] → 依赖的关键符号与配置入口都是 AOSP 公开契约（soong config、`IWifi`、`init_wifi_vendor_hal_func_table`），升级 AOSP 时需要复核 `frameworks/opt/net/wifi/libwifi_hal/Android.bp` 的 vendor 分支是否仍存在。

## Migration Plan

1. 先落内核 fragment，由用户构建内核，确认 `dist/` 出现三个模块并核对 `modules.load`。
2. 再落 `BoardConfig.mk` / `ProductConfig.mk` / sepolicy，构建 `com.android.hardware.wifi wpa_supplicant hostapd mac80211_create_radios` 与 vendor 镜像。
3. 刷写后按任务清单验证：接口存在 → 特性声明 → WiFi 开关 → 扫描 → 关联模拟 AP → 设置界面不崩溃。
4. 回滚：移除 fragment 三行、`BoardConfig.mk` 与 `ProductConfig.mk` 的相关段落、删除 `hal_wifi_default.te`，重新构建内核与 vendor 镜像；系统回到“无 WiFi 特性”的原状态（Settings 崩溃问题随之复现，需与产品决策一起评估）。

## Open Questions

- 是否需要在后续阶段提供 `wifi.direct`（P2P）：取决于是否要配套 P2P 接口与 `hostapd` 并发策略，可延后决定。
- 模拟射频是否要固定 MAC 前缀以免多台设备/多次启动的 MAC 冲突：当前不影响功能验收，留待需要批量测试时再引入 `mac80211_create_radios` 的启动集成。