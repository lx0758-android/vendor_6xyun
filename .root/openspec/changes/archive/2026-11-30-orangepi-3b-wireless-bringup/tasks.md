# Tasks

## 1. 内核驱动与固件

- [x] 1.1 将 UWE5622 驱动源码落入 `kernel-6.18/common/drivers/net/wireless/uwe5622/`，并在无线 Kconfig/Makefile 中接入；验证 `git -C kernel-6.18/common status` 只出现该目录与两处接入改动
- [x] 1.2 把驱动顶层门禁改为三态展开（`CONFIG_SPARD_WLAN_SUPPORT` 进入目录，内部保持 `obj-m`），保持 `CONFIG_WCN_BSP_DRIVER_BUILDIN` 未设置；验证板级构建后 `dist/` 中存在 `uwe5622_bsp_sdio.ko`、`sprdwl_ng.ko`、`sprdbt_tty.ko`
- [x] 1.3 在 `kernel-6.18/common/arch/arm64/configs/orangepi3b_gki.fragment` 中声明 `CONFIG_WLAN_UWE5622=m`、`CONFIG_TTY_OVERY_SDIO=m`、`CONFIG_TTY_OVERY_SDIO_BT_VENDOR_INIT=y`、`CONFIG_RK_WIFI_DEVICE_UWE5622=y`、`CONFIG_RFKILL=m`；验证板级 `.config` 中三态项均为 `m`，且 `gki_defconfig` 无新增
- [x] 1.4 把驱动固件路径接到厂商固件目录：构建参数 `UNISOC_FW_PATH_CONFIG="/vendor/firmware/"`，设备树 `uwe-bsp` 增加 `unisoc,btwf-file-name = "/vendor/firmware/wcnmodem.bin"`；验证启动日志中固件加载路径指向 `/vendor/firmware/`
- [x] 1.5 将 `wcnmodem.bin`、`bt_configure_pskey.ini`、`bt_configure_rf.ini` 与 WiFi 板级 `.ini` 放入 `vendor/6xyun/source/prebuilts/firmware/` 并安装到 `/vendor/firmware/`；验证镜像内这些文件存在且权限可被内核读取
- [x] 1.6 在 `BoardConfig.mk` 中为三个无线模块补充加载顺序（核心 → WiFi → 蓝牙）并确认进入 `modules.load`；验证开机日志中模块按序加载，无 `-ENOENT`/依赖失败。验证阶段发现 init 首阶段在挂载 super/vendor 之前就加载模块，`sprdwl_ng` probe 时固件必然 `-ENOENT`，因此改为：首阶段只加载 SDIO 核与蓝牙 tty，WiFi 模块复制到 `/vendor/lib/modules`，在 `post-fs-data` 通过 init 的 `insmod` 加载
- [x] 1.7 在固件目录写 `README.md` 记录来源、版本、许可限制与替换方法；验证按文档中的路径能定位到实际文件

## 2. 裸传输门禁（不进入 AOSP 框架）

- [x] 2.1 启动后检查驱动与设备节点：`/dev/ttyBT0` 存在、`/sys/class/rfkill` 中存在蓝牙开关；验证 `dmesg | grep -iE 'uwe5622|sprd|ttyBT'` 无 probe 失败。实测 `/dev/ttyBT0` 为 `crw-rw---- bluetooth bluetooth`
- [x] 2.2 解除蓝牙射频软阻塞并确认内核完成厂商初始化；验证日志出现 PSKEY/RF 长度与"初始化完成"记录，连续 10 次冷启动均成功。实测 `marlin download finished and run ok`，PSKEY 176 B、RF 252 B、enable `00 00 01` 与 `hciattach_sprd.c` 一致
- [x] 2.3 在 tty 上直接发送 H4 Reset（`01 03 0c 00`）并读取事件；验证收到 `04 0e 04 01 03 0c 00`，失败则停止后续 Android 集成并回到 1.x 排查。HAL 初始化日志为 `HCI Reset successful`

## 3. 蓝牙 HAL 与产品化

- [x] 3.1 在 `vendor/6xyun/source/hardware/bluetooth/` 建立 HAL 骨架（`Android.bp`、`service.cpp`、rc、VINTF 片段），复用上游 `android.hardware.bluetooth.hci`；验证 `m android.hardware.bluetooth-service.6xyun` 构建通过
- [x] 3.2 实现 tty 打开、raw termios、H4 收发与 `IBluetoothHci` 回调；验证 HAL 初始化后 `logcat` 出现 `initializationComplete(SUCCESS)`，HCI 命令与事件成对出现
- [x] 3.3 实现 rfkill 管理：`initialize()` 解除蓝牙软阻塞（同步触发内核初始化）后再打开 tty，`close()` 关闭 tty 并重新阻塞；验证连续开关两次均成功，第二次不出现 `EBUSY`
- [x] 3.4 补设备节点与安全上下文：`ueventd.rc` 设 `/dev/ttyBT0` 与 `/dev/rfkill` 属主权限，tty 复用 `hci_attach_dev`，HAL 复用 AOSP 的 `hal_bluetooth_default` 域（已是 `hal_server_domain(..., hal_bluetooth)`），只补 `rfkill_device` 类型与规则；验证 `service list` 可见 HAL，日志无该服务的 `avc: denied`
- [x] 3.5 产品化：`PRODUCT_PACKAGES` 加入 BT HAL，`PRODUCT_COPY_FILES` 加入 `android.hardware.bluetooth.xml` 与 `_le.xml`，补齐 `class_of_device`、profile 开关与 `vendor.ser.bt-uart=/dev/ttyBT0`；验证 `pm list features` 含 `android.hardware.bluetooth` 与 `android.hardware.bluetooth_le`
- [x] 3.6 设置 `bluetooth.gd.start_timeout=8000`（或按实测调整）；验证擦除数据后首次使能蓝牙一次成功，不出现初始化超时
- [x] 3.7 功能验收：设置中开关蓝牙、扫描到周边设备并完成一次配对；验证状态机无卡死，`dumpsys bluetooth_manager` 显示已启用。实测 `State: ON`，BLE 抓到 24 个不同广播地址 / 845 条 Extended Advertising Report，BR/EDR 抓到耳机并完成 SSP 配对
- [x] 3.8 在 HAL 目录写 `README.md` 说明 tty/rfkill 模型、初始化时序与排障命令；验证文档中的命令在设备上可按原样执行

## 4. 蓝牙音频

- [x] 4.1 确认蓝牙音频 AIDL provider 随 `com.android.hardware.audio` 链接的 `android.hardware.bluetooth.audio-impl` 交付（不重复安装），打包 legacy 回退 `audio.bluetooth.default`，并声明 A2DP/HFP 等 profile 属性；验证 `service list` 中蓝牙音频工厂存在，音频 HAL 日志无加载失败
- [x] 4.2 用已配对耳机验证 A2DP 播放与 HFP 通话；验证播放无持续断音、通话双向可闻，CPU 占用处于软件编码合理区间。A2DP 已通过（Redmi Buds 3 青春版可听歌）；本产品未声明 telephony，HFP 通话按 spec 的“无 telephony 的产品”场景不纳入本阶段验收
- [x] 4.3 在 `README.md` 记录蓝牙音频依赖的包、属性与验证方法；验证按文档可复现 A2DP 验证步骤

## 5. WiFi 驱动与 HAL

- [x] 5.1 在 `vendor/6xyun/source/hardware/wifi/` 定义 `libwifi-hal-uni`（cc_defaults + 源文件）并加入产品命名空间；验证 `m libwifi-hal` 能解析该模块并成功链接
- [x] 5.2 以 `init_wifi_stub_hal_func_table()` 为底座实现初始化、特性集、有效信道、国家码、接口枚举；验证 `android.hardware.wifi-service` 启动，`dumpsys wifi` 不再因 `NOT_SUPPORTED` 失败
- [x] 5.3 将 `BOARD_WLAN_DEVICE` 从 `emulator` 切到 `unisoc`，默认不再打包模拟 WiFi HAL 与 `mac80211_hwsim` 加载项；验证启动后 `wlan0` 由真实驱动创建，模拟接口不出现。实测发现剔除条件写在 `ifeq ($(ORANGEPI_WIFI_SIMULATED),)` 中永远不成立（变量在 `ProductConfig.mk` 已用 `?= false` 定义），且清单条目带路径前缀，改为 `ifneq (...,true)` + 同时匹配裸文件名和带路径形式
- [x] 5.4 验证真实空口：扫描到周边接入点，使用正确凭据关联并取得地址；验证可访问外部网络，关闭再开启 WiFi 可重复成功。实测关联、外网与关/开重复均通过，联网校验为 `VALIDATED`
- [x] 5.5 保留模拟栈为显式产品开关：验证切回模拟配置后仍可完成原有模拟扫描/关联，默认配置不受影响
- [x] 5.6 在 WiFi HAL 目录写 `README.md` 记录已实现与故意留 stub 的能力边界；验证文档与 `dumpsys wifi` 输出一致
- [x] 5.7 修正 `sprdwl_start_xmit` 的返回类型为 `netdev_tx_t`：6.18 开启了 KCFI，`int` 与 `enum netdev_tx` 的原型哈希不同，任何发包都会在 `dev_hard_start_xmit` 触发 CFI trap 并 panic（实测开机 IPv6 DAD 必现，`expected 0xc4815b0f` vs `target 0x2868bbea`）；改后内核启动与 WiFi 收发正常
- [x] 5.8 把联网校验探测地址固化为产品配置：`vendor/6xyun/source/overlays/networkstack/` 以静态 RRO（`targetName=NetworkStackConfig`）覆盖 `config_captive_portal_http_url` / `https_url` / `fallback_urls`，已加入 `PRODUCT_PACKAGES`；刷写后 overlay 生效，联网校验恢复正常

## 6. 集成与稳定性

- [x] 6.1 WiFi 已连接状态下启用蓝牙并扫描，再在蓝牙开启状态下关闭 WiFi；验证两者均保持可用，无驱动崩溃或接口消失。用户实测已处于“连接 WLAN + A2DP 听歌”的并发状态
- [x] 6.2 连续 10 次冷启动，每次检查 `wlan0`、`/dev/ttyBT0`、蓝牙 HAL 与开机完成标志；验证无偶发初始化失败。用户实测 10 次冷启动无失败
- [x] 6.3 按 `device/bluetooth-stack` 与 `device/wifi-stack` 的增量逐条走查验收场景；验证每条场景都能给出对应的日志、命令输出或界面证据。逐条结论记录在 `verification.md`，负向/评审项标为设计项，enforcing 项随 6.5 跳过
- [x] 6.4 检查上游目录无改动：`git -C frameworks/base status`、`hardware/interfaces`、`packages/modules/Bluetooth` 均为干净；验证本变更改动只在 `kernel-6.18/`、`vendor/6xyun/` 内。实测四条路径 `git status --porcelain` 均为 0
- [x] 6.5 在 enforcing 下复测：用户决定整体跳过，后续统一调整 SELinux 时再做，不纳入本次验收
- [x] 6.6 把蓝牙 BD_ADDR 从占位值 `6d:6d:8e:8e:8f:8f`（最低位为 1，属组播）改为合法单播本地管理地址 `02:00:00:00:00:02`；`bt_configure_pskey.ini` 与固件 README 已记录取值规则和量产覆盖方式（`bdaddr=` 模块参数或单板唯一 ID 派生）。已随 `vendorimage` 刷入
- [x] 6.7 内核改动以“纯净驱动导入 + AOSP 适配”两笔本地提交保留（`6caa9c46532a`、`4ad14c38c82e`），用户决定不再导出为 `patches/kernel/` 补丁

## Workflow follow-up

- 归档后手动更新 `openspec/specs/device/bluetooth-stack/spec.md` 与 `openspec/specs/device/wifi-stack/spec.md` 的 Purpose，使其反映真实硬件阶段，而不是旧的"不提供/模拟"阶段。
- 归档后按用户习惯整理过程文档到 `~/temp/docs/`，并在公开内容中匿名化固件与板卡序列号信息。