# `libwifi-hal-uni`（UWE5622 的 legacy WiFi vendor HAL）

`BOARD_WLAN_DEVICE := unisoc` 时，`frameworks/opt/net/wifi/libwifi_hal/Android.bp`
会把名为 `libwifi-hal-uni` 的 `cc_defaults` 应用到 `libwifi-hal` 上。AOSP 树内
没有该模块，本目录补上实现，因此不需要修改上游 AOSP。

`cc_defaults` 里的 `srcs` 会按使用方模块（`libwifi-hal`）的目录解析，所以实现
源码放在 `libwifi-hal-uni-impl`（`cc_library_static`）里，由 defaults 通过
`whole_static_libs` 注入——与上游 `realtek`/`slsi`/`nxp` 的写法一致。

设计来源：OpenSpec 变更 `orangepi-3b-wireless-bringup` 的 `design.md` D5。

## 分工

扫描、关联、认证与 wpa_supplicant 控制全部由框架通过 nl80211/wificond 完成；
本 HAL 只回答 legacy 接口中框架真正使用的部分：

| 入口 | 实现 |
|---|---|
| `wifi_initialize` / `wifi_cleanup` / `wifi_event_loop` | 句柄与事件循环骨架；cleanup 会唤醒事件循环并回调，保证 `WifiLegacyHal::stop()` 能退出 |
| `wifi_wait_for_driver_ready` | 最多轮询 5s 等待真实无线接口出现 |
| `wifi_get_ifaces` / `wifi_get_iface_name` | 优先 `wifi.interface` 属性，其次按 `phy80211` 找第一个真实无线接口 |
| `wifi_get_supported_feature_set` | 只声明 `WIFI_FEATURE_INFRA` |
| `wifi_get_concurrency_matrix` | 单行，仅 `WIFI_FEATURE_INFRA` |
| `wifi_get_valid_channels` / `wifi_get_supported_channels` | 2.4 GHz CH1–CH14 |
| `wifi_set_country_code` | 校验两位国家码后接受（实际 regulatory 由 nl80211 下发） |

**故意保留 stub（返回 `WIFI_ERROR_NOT_SUPPORTED`）**：

- GSCAN / 缓存扫描、BSSID hotlist、significant change；
- RTT、NAN、P2P、TDLS、Passpoint、RSSI monitor；
- 链路统计、固件/驱动内存转储、ring buffer、日志与 alert handler；
- 接口创建/删除（`wifi_virtual_interface_*`）。

不声明这些能力是为了让框架走对应功能的“不支持”分支，而不是进入空转路径。
本变更的范围只有 2.4 GHz STA/AP。

## 依赖与构建

- `wifi_legacy_headers`：`hardware_legacy/wifi_hal.h`；
- `libcutils`：读取 `wifi.interface` 属性；
- `libbase` / `liblog`：日志。

```bash
# 主机端
m libwifi-hal
m vendorimage
```

## 运行期验证

```bash
# 设备端
dumpsys wifi | head -40
logcat -s wifi_hal_uni:* wificond:* WifiService:*
iw dev
```

期望：

- `iw dev` 中 `wlan0` 的 `type managed`，并且 `phy#0` 存在；
- `logcat` 中不出现 `Cannot initialize the vendor function pointer table`；
- `dumpsys wifi` 的 `Wi-Fi is enabled` 且能列出扫描结果。

如果 `wifi_initialize` 之后 `retrieveIfaceHandles()` 失败，先检查
`/sys/class/net/wlan0/phy80211` 是否存在、`sprdwl_ng.ko` 与
`uwe5622_bsp_sdio.ko` 是否加载。

## 调试回退

模拟射频不是默认物理层。需要时用产品开关切回：

```bash
# 主机端
m vendorimage ORANGEPI_WIFI_SIMULATED=true
```

该模式下 `BOARD_WLAN_DEVICE` 变为 `emulator`，链接 goldfish 的
`libwifi-hal-emu`，并重新把 `mac80211_hwsim` 放进模块加载清单；同时
`BoardConfig.mk` 会把 `sprdwl_ng.ko` 从加载清单中摘掉（它也会注册 `wlan0`，
与 hwsim 冲突），SDIO 核与蓝牙 tty 仍保留。模拟栈只能连接同一虚拟射频集合
内的模拟接入点，仅用于诊断，不作为验收对象。