# Design

## Context

See `proposal.md` — Why。影响设计取舍的现状与约束：

- 板卡为 OrangePi-3B **v1.1**，无线组合芯片是 CDW-20U5622。v1.1 设备树已包含 `sprd,mtty`（`ttyBT`）与 `unisoc,uwe_bsp` 节点，但 AOSP 内核树内没有任何对应驱动；v2.1 的 AP6256 不在本设计范围。
- 内核是 AOSP 6.18 的 **mixed build**：板级没有自己的 vmlinux，板级 fragment 里的内建（bool `=y`）对象会被静默丢弃，外设能力必须以模块产出（`kernel/config-layering`）。
- AOSP 蓝牙栈已在 `build/make/target/product/base_system.mk` 中通过 `com.android.bt` APEX 提供，设备侧唯一缺口是 HCI HAL、特性声明与设备节点。
- AOSP 的 WiFi HAL 通过 `BOARD_WLAN_DEVICE` 选择 vendor 实现；`unisoc` 分支已存在，但它引用的 `libwifi-hal-uni` 模块不在树内，默认 fallback 直接返回 `NOT_SUPPORTED`。
- SELinux 当前按 `device/hal-selinux` 以宽容模式运行，本设计沿用该阶段性状态。
- `device/product-definition` 的"本阶段不引入任何硬件服务"是阶段内约束；本变更按其"后续阶段叠加"场景追加服务，不修改该要求文本（与既有阶段变更一致）。

## Goals / Non-Goals

**Goals:**

- 三个内核模块、固件与两份 HAL 全部通过板级/厂商目录交付，上游 AOSP 目录零改动。
- 蓝牙走"HAL 拥有 tty + 内核在射频上电路径完成芯片初始化"的模型，不引入内核 HCI 设备与闭源工具。
- WiFi 走真实 cfg80211 空口，`libwifi-hal-uni` 以 stub 表为底座实现最小必需能力。
- 保留模拟 WiFi 作为可选诊断回退，但默认不启用。
- 所有新增行为都能用"模块产物 / 设备节点 / 日志 / 框架 API"分层验证。

**Non-Goals:**

- v2.1 / AP6256 硬件版本。
- GNSS（驱动内保留但不构建、不声明）。
- WiFi P2P / NAN / RTT、蓝牙 LE Audio 与 vendor offload 音频通路。
- 切换到 SELinux 强制模式。
- 解码器。

## Decisions

### D1. 驱动以模块 vendor 进内核树，而不是预编译 `.ko` 或外部 DDK

驱动在 `kernel-6.18/common/drivers/net/wireless/uwe5622/` 下随内核源码构建，产出 `uwe5622_bsp_sdio.ko`、`sprdwl_ng.ko`、`sprdbt_tty.ko` 三个模块。

- 必须把驱动顶层的 `obj-y`/bool 门禁改为按三态选项展开（`CONFIG_SPARD_WLAN_SUPPORT=m` 进入目录，内部仍用 `obj-m`），否则 mixed build 会把对象当内建丢弃。
- `CONFIG_WCN_BSP_DRIVER_BUILDIN` 必须保持未设置，确保 `unisocwcn/Makefile` 走 `obj-m` 分支。
- 固件路径通过 `UNISOC_FW_PATH_CONFIG="/vendor/firmware/"` 与设备树 `unisoc,btwf-file-name` 注入，不改驱动业务代码。
- 备选：外部 DDK 模块（驱动的多模块/子目录 Kbuild 与 DDK 的单模块约束冲突，成本高）；预编译 `.ko`（受 GKI 符号白名单与签名约束，不可维护）。两者均否决。

### D2. 蓝牙传输由 HAL 直接拥有 tty，内核在 rfkill 上电路径完成厂商初始化

```mermaid
flowchart LR
    subgraph Userspace
        STACK["com.android.bt APEX"] -->|IBluetoothHci| HAL["vendor BT HAL"]
        HAL -->|"/dev/ttyBT0 (H4)"| TTY
        HAL -->|"unblock / block"| RF
    end
    subgraph Kernel
        TTY["sprdbt_tty"] --> SDIO["uwe5622_bsp_sdio"]
        RF["sprdbt rfkill"] --> INIT["start_marlin + PSKEY/RF/ENABLE"]
        INIT --> SDIO
    end
```

- 蓝牙 HAL 打开 `/dev/ttyBT0`，用 H4 组包；不创建内核 `hci0`，不加载 `hci_uart`，不需要 `btattach`。
- 芯片的 PSKEY / 射频参数 / 核心使能由驱动在 rfkill 解除软阻塞时经 SDIO 完成（`tty-sdio/bt_init.c`），因此 Android 侧不需要重新实现初始化，也不需要闭源 `hciattach_opi`。
- 备选一：AOSP 默认 HAL + `btattach` 造 `hci0`。否决原因：默认 HAL 的 `NetBluetoothMgmt::waitHciDev()` 无限等待内核 HCI 设备，且 user channel 在 `HCI_UP && !HCI_AUTO_OFF` 时返回 `EBUSY`，两次开关之间存在状态陷阱；同时会引入 `sprdbt` 与 `hci0` 两个蓝牙 rfkill，默认 HAL 只认第一个。
- 备选二：HAL 内移植 `hciattach_opi` 的初始化。否决原因：与内核驱动已有的初始化重复，且要额外维护一份闭源工具的参数序列。

### D3. BT HAL 采用厂商目录下的精简实现，复用上游 H4 组包库

在 `vendor/6xyun/source/hardware/bluetooth/` 提供 `android.hardware.bluetooth-service.6xyun`：

- 以 AOSP 默认 HAL 为蓝本，只保留 tty 打开、raw termios、H4 收发与回调；去掉 mgmt 分支。
- 复用上游 `android.hardware.bluetooth.hci` 静态库（`H4Protocol`），不复制组包协议。
- `initialize()` 先枚举 `/dev/rfkill` 的蓝牙开关并解除软阻塞（此调用同步触发内核初始化），再打开 tty；`close()` 关闭 tty 并重新阻塞射频开关。
- VINTF 暴露同一个 `android.hardware.bluetooth.IBluetoothHci/default` 实例。

备选：直接 patch `hardware/interfaces/bluetooth/aidl/default/`。否决原因：违反"不修改上游 AOSP"约束，且该改动属于设备特有行为，不适合放在通用 HAL。

### D4. 蓝牙音频使用 AOSP 软件通路

打包 `android.hardware.bluetooth.audio-impl` 与 `audio.bluetooth.default`，使用 AOSP 自带的软件 A2DP/HFP/LE 提供者；不实现 vendor offload。理由是 RK3566 的 CPU 足够跑软件编码，且 offload 需要蓝牙控制器与音频 DSP 的私有配合，超出本阶段。

### D5. WiFi HAL 通过 `BOARD_WLAN_DEVICE := unisoc` + vendor `libwifi-hal-uni`

在 `vendor/6xyun/source/hardware/wifi/` 定义 `cc_defaults { name: "libwifi-hal-uni" }`，实现 `init_wifi_vendor_hal_func_table()`：

- 以 `init_wifi_stub_hal_func_table()` 填充的 stub 表为底座，覆盖 `wifi_initialize`、`wifi_get_supported_feature_set`、`wifi_get_valid_channels`、`wifi_set_country_code`、`wifi_get_ifaces`/`wifi_get_iface_name` 等 STA 必需项。
- 扫描、关联与 supplicant 控制由框架经 `wificond`/`wpa_supplicant` 完成，不依赖 vendor HAL 的 gscan。
- 备选：`BOARD_WLAN_DEVICE := wlan0` 走 fallback。否决原因：`wifi_hal_fallback.cpp` 直接返回 `NOT_SUPPORTED`，`android.hardware.wifi-service` 的 legacy HAL 初始化会失败。

### D6. 固件与设备节点

- 固件与板级 `.ini` 安装到 `/vendor/firmware/`；Android 的 ueventd 已把该目录列为固件搜索路径（`system/core/rootdir/ueventd.rc:4`）。
- 设备树给 `uwe-bsp` 增加 `unisoc,btwf-file-name = "/vendor/firmware/wcnmodem.bin"`，避免依赖驱动默认的 `/system/etc/firmware/`。
- ueventd 为 `/dev/ttyBT0` 设 `0660 bluetooth:bluetooth`，为 `/dev/rfkill` 设同等权限；tty 节点复用 AOSP 已有的 `hci_attach_dev` 标签。

### D7. 首次上电超时通过产品属性放宽

框架等待 HAL 初始化的默认超时是 3s（`packages/modules/Bluetooth/system/gd/hal/hci_hal_impl_android.cc:96`）。首次上电包含固件下载，可能超过 3s，因此产品属性设置 `bluetooth.gd.start_timeout=8000`。若实测仍不足，再改为开机阶段预上电。

### D8. 模拟 WiFi 以产品开关保留

`mac80211_hwsim` 与 goldfish WiFi HAL 的构建开关保留为显式产品选项，默认关闭；调试时可切回。真实驱动与模拟栈不同时作为默认物理层。

## Risks / Trade-offs

- [驱动 Kbuild 在 mixed build 下仍被当内建] → 三态化门禁 + 检查 `dist/` 中三个 `.ko` 与 `modules.load`；不通过就不进入 HAL 阶段。
- [驱动与 AOSP 6.18 的 API 漂移] → 固定驱动来源提交，先只编译三个模块；不修改驱动业务逻辑，只做 Kbuild/固件路径适配。
- [芯片自动探测的稳定性] → 本板在主线移植中未遇到该问题，因此不把修改自检逻辑列为必做；保留"显式指定芯片"作为回归时的备选，不作为验收前提。
- [首次蓝牙上电超过框架超时] → `bluetooth.gd.start_timeout` 放宽；仍不足则开机预上电。
- [BT 上电影响 WiFi] → 在 D2 之外单独做并发验证：WiFi 连接状态下开关蓝牙、蓝牙扫描状态下开关 WiFi；异常时按子系统日志定位，不回退架构。
- [HAL 初始化期间 rfkill 写入阻塞] → 射频写入是同步路径，HAL 在写入返回后再打开 tty；用日志确认内核初始化完成顺序。
- [WiFi vendor HAL 能力不全] → 只承诺 STA 基本能力；有效信道与国家码必须实现，其余保持 stub，避免"声明了但空转"。
- [蓝牙音频 HAL 未被音频服务加载] → 先验证 `audio.bluetooth.default` 是否被现有音频 HAL 识别；未识别则补音频 HAL 的设备配置，不修改蓝牙栈。
- [固件再分发] → 固件为厂商闭源二进制，只从板卡厂商镜像提取并放入 `vendor/6xyun/source/prebuilts/firmware/`，在目录 README 标注来源与许可限制。
- [v1.1/v2.1 共用产品] → 驱动只匹配 v1.1 设备树节点；v2.1 上模块加载但不 probe，蓝牙/WiFi 保持不可用。v2.1 支持作为后续独立变更。
- [两份主规格的 Purpose 仍是旧阶段描述] → 增量规格不携带 Purpose；归档后手动更新 `device/bluetooth-stack` 与 `device/wifi-stack` 的主规格 Purpose。

## Migration Plan

1. **内核与固件**：驱动入树、三态化、fragment、固件安装、dts 路径；验证三个模块加载、`/dev/ttyBT0` 与 rfkill 存在。
2. **裸 tty 验证**：解除 rfkill 后确认内核初始化日志；直接向 tty 发 H4 Reset，确认收到 Command Complete。此阶段不进入 AOSP 框架。
3. **蓝牙 HAL**：厂商 HAL、VINTF、rc、sepolicy、ueventd、产品包与特性/属性；验证开关、扫描、配对。
4. **蓝牙音频**：加入音频 HAL 包与 profile 属性；验证 A2DP/HFP。
5. **WiFi**：`libwifi-hal-uni`、`BOARD_WLAN_DEVICE` 切换、移除默认模拟栈；验证扫描、关联、连通性。
6. **并发与回退**：WiFi/蓝牙并发验证；产品开关回退到模拟 WiFi。

回退策略：蓝牙侧移除 HAL 包与特性声明即可回到"优雅降级"；WiFi 侧把 `BOARD_WLAN_DEVICE` 切回 `emulator` 并恢复 hwsim 模块清单。内核模块可保留加载，不影响其它硬件。

## Open Questions

- 蓝牙是否需要在开机阶段预上电，还是只依赖首次使能时的超时放宽？两种都满足规格，留待第 2 阶段实测决定，不改变任务拆分。
- `audio.bluetooth.default` 是否被现有音频 HAL 自动识别？第 4 阶段验证后决定是否需要补音频 HAL 配置。

## Implementation Notes（apply 阶段补充）

以下是与上文决策一致、但任务清单未逐字覆盖的实现细节，落地时一并完成：

- **Kleaf 模块声明**：板级 `kernel_build` 的 `module_outs` 是显式清单（
  `kernel-6.18/common/BUILD.bazel` 的 `_ORANGEPI3B_MODULE_OUTS`）。三个新模块
  必须加入该清单，否则不会被收集进 `dist/`，也不会出现在 `modules.load`。
- **WiFi 参数文件路径**：WiFi 板级 ini 通过 `UNISOC_WIFI_CUS_CONFIG` 编译宏
  定位（`unisocwifi/rf_marlin3.c`），与固件一起默认到 `/vendor/firmware`。
- **UWE5622 的重复 Command Status**：固件对不支持的 vendor 命令先回
  `Command Complete`，再补一条同 opcode 的 `Command Status`。GD 栈处理完
  Complete 后队列已空，额外的 Status 会触发 `hci_layer` 的
  `without a waiting command` abort（`LE_ADV_FILTER(0xfd57)` 上必现）。
  在 HCI HAL 的事件转发前做 100ms 窗口的 vendor opcode 去重；
  `bluetooth.ble.vnd.included=false` 只能关掉 BTM legacy 路径，GD 的
  `le_scanning_manager` 仍会发这条探测命令，因此不能替代 HAL 去重。
- **`/dev/ttyBT*` 权限**：ueventd 的路径匹配只对“末尾 `*`”做前缀匹配，且不识别
  `[0-9]`；写成 `/dev/ttyBT[0-9]*` 会被当作字面前缀而永远匹配不到 `ttyBT0`，
  节点保持默认 `0600 root root`。必须写成 `/dev/ttyBT*`（同类规则 `tee*` /
  `teepriv*` 同理）。
- **蓝牙安全上下文**：不新建独立域，HAL 可执行文件复用 AOSP 的
  `hal_bluetooth_default_exec`（该域已经是 `hal_server_domain(...,
  hal_bluetooth)`），只补 `/dev/rfkill` 的 `rfkill_device` 类型与规则。
  这满足“独立的最小权限上下文”，且避免复制一套蓝牙策略。
- **模拟 WiFi 回退**：只切 `BOARD_WLAN_DEVICE` 不够。模拟模式下还必须不加载
  `sprdwl_ng.ko`，否则真实驱动与 hwsim 会同时注册 `wlan0`。`BoardConfig.mk`
  始终把 `sprdwl_ng.ko` 从首阶段清单中滤掉（原因见下条），模拟模式只是在
  `PRODUCT_PACKAGES`/复制文件上不再打包真实驱动所需的 modprobe 服务；SDIO 核与
  蓝牙 tty 模块仍保留。
- **WiFi 模块加载时机**：init 首阶段的 `LoadKernelModules()` 先于
  `DoFirstStageMount()` 执行，处理 `modules.load` 时 super 里的 `vendor` 逻辑
  分区还没有挂载。`sprdwl_ng` 的 probe 会立即触发 CP2 下载
  `/vendor/firmware/wcnmodem.bin`，此时 `request_firmware()` 只能得到
  `-ENOENT`。因此该模块不进入首阶段清单，改为在 `post-fs-data` 阶段用 init 的 `insmod`
  加载 `/vendor/lib/modules/sprdwl_ng.ko`（`vendor_init` 子上下文在
  `NS_DEFAULT` 命名空间，看不到首阶段 ramdisk 的 `/lib/modules`，实测会
  `ENOENT`）。该副本通过 `PRODUCT_COPY_FILES` 安装，并用 AOSP 的
  `BUILD_BROKEN_ELF_PREBUILT_PRODUCT_COPY_FILES` 关闭 ELF 预编译检查
  （Soong 没有面向 ET_REL 内核模块的安装类型）；固件驱动侧的下载失败路径也会
  `complete(&download_done)`，避免空等 30s 的 `POWERUP_WAIT_MS`。
- **蓝牙音频**：`com.android.hardware.audio` 已以共享库方式链接
  `android.hardware.bluetooth.audio-impl`，provider 随音频 APEX 注册，因此
  **不再**把该库重复加入 `PRODUCT_PACKAGES`（重复安装会产生同一模块的第二份
  文件与 VINTF 片段）。`audio.bluetooth.default` 是 legacy `hw_get_module`
  的回退，按任务打包以覆盖 HIDL 音频实现。
- **GKI 符号与文件访问**：若模块引用了不在 KMI 白名单内的 GKI 符号，构建会在
  ABI 检查阶段报错，按既有做法把符号加入 `gki/aarch64/symbols/6xyun`。
  但 `filp_open`/`kernel_read`/`kernel_write` 在 Kleaf 的
  `build/kernel/abi/symbols.deny` 中明确禁止（"Drivers should not open files
  directly"），不能加入白名单。因此驱动改为：
  - `wcnmodem.bin`、WiFi 板级 ini 走 `request_firmware()`（配合
    `firmware_class.path=/vendor/firmware`）；
  - 分区固件解析、CP2 日志/内存转储、抓包落盘、wifi_dbg.ini、psm、softap.ini、
    WoBLE 白名单等调试/可选文件访问全部降级为不访问文件系统（保留接口、
    返回“不可用”或空结果，不影响开机与无线功能）。
  `device_reprobe` 是 GPL 导出且不在 deny 列表，加入 `6xyun` 白名单供
  `sprdwl_ng` 重探驱动使用。
- **固件形态**：本板使用主线移植环境验证过的裸镜像
  `/lib/firmware/uwe5622/wcnmodem.bin`（947120 字节），不是 `WCNM` 容器。
  `marlin_firmware_parse_image()` 会跳过镜像表解析，直接把整份数据写到
  `CP_START_ADDR`；若误用驱动仓库的 `wcnmodem.bin.hex`（`3EAA`/`30AC`），
  `2355B001` 会因选不到 `3LAB` 报 `imginfo is NULL`。
  内核 ccflag 与参考提交 `926b37ee`（`~/projects/linux/kernel`）一致：
  `CONFIG_RK_WIFI_DEVICE_UWE5622` 与 `CONFIG_AW_WIFI_DEVICE_UWE5622` 同时为 y，
  因此 `CONFIG_RK_BOARD`、`CONFIG_AW_BOARD`、`CONFIG_WCN_PARSE_DTS`、
  `CONFIG_CHECK_DRIVER_BY_CHIPID`、`CONFIG_UWE5622` 都会生效。
- **cfg80211 API 版本号陷阱**：`android17-6.18`（6.18.33）已经 backport 了上游
  7.1/7.2 的 cfg80211 操作签名（`wireless_dev`、`link_id`、`remain_on_channel`
  的 `rx_addr`），但 `LINUX_VERSION_CODE` 仍是 6.18，驱动原有的
  `>= KERNEL_VERSION(7,1,0)` / `(7,2,0)` 门禁会选到旧签名。`cfg80211.c` 里用
  `SPRDWL_CFG80211_WDEV_OPS` / `SPRDWL_CFG80211_REMAIN_RX_ADDR` 两个局部宏
  显式选择本树签名；以后换内核树时必须按 `include/net/cfg80211.h` 重新核对。
- **KCFI 与函数原型**：6.18 板级内核开启 CFI（`-fsanitize=kcfi`）。Clang 允许
  `int` 与 `enum netdev_tx` 之间的返回类型隐式兼容，编译不报错，但 KCFI 的
  函数原型哈希不同：`sprdwl_start_xmit` 返回 `int` 时 target 哈希为
  `0x2868bbea`，而 `ndo_start_xmit` 期望 `0xc4815b0f`，开机的 IPv6 DAD 发包
  就会在 `dev_hard_start_xmit` trap 并 panic。修复方式是把返回类型改为
  `netdev_tx_t`。以后引入任何老驱动，都应优先按内核结构体字段的**精确原型**
  核对，而不是依赖编译通过。
- **模拟射频剔除条件**：`ORANGEPI_WIFI_SIMULATED` 在 `ProductConfig.mk` 用
  `?= false` 定义，求值早于 `BoardConfig.mk`，所以
  `ifeq ($(ORANGEPI_WIFI_SIMULATED),)` 永远不成立，`mac80211_hwsim` 仍会进入
  `modules.load` 并抢占 `wlan0`，把真实接口挤成 `wlan2`。改为
  `ifneq (...,true)`，并同时匹配裸文件名与带路径条目。
- **AOSP 蓝牙 profile 默认关闭**：`BluetoothProperties::isProfileXxxEnabled()`
  在属性未设置时返回 `nullopt`，调用方统一 `orElse(false)`。因此产品必须显式
  打开 `a2dp.source`、`avrcp.controller`、`avrcp.target`、`hfp.ag`；否则耳机
  侧发起的 AVDTP 连接（PSM `0x0019`）会被以 `result=0x0002`
  （PSM not supported）拒绝，SDP 完成后 L2CAP 因无通道保持而
  `l2c_link_timeout` 断开，表现为“能配对、连不上”。这些属性落在
  `vendor/build.prop`，随 `super.img` 更新。