# 验收矩阵（任务 6.3）

对应 `specs/device/bluetooth-stack/spec.md` 与 `specs/device/wifi-stack/spec.md`
的 MODIFIED / ADDED 场景。证据来自设备实测日志、`btsnoop_hci.log` 分析和
代码/配置审查；标注“设计项”的是负向或评审场景，不需要真机复现。

SELinux enforcing 相关场景随任务 6.5 整体跳过，本次只在 permissive 下取证。

## 蓝牙

| 场景 | 结论 | 证据 |
|---|---|---|
| 缺少蓝牙栈时：开机完成且界面不崩溃 | 通过 | 修复过程中蓝牙多次崩溃，系统与设置均正常；最终正常进系统 |
| 缺少蓝牙栈时：状态查询返回不可用 | 通过 | HAL 未启动时 `dumpsys bluetooth_manager` 为 `State: OFF` |
| 缺少蓝牙栈时：组件稳定 | 通过 | 修复后 `com.android.bluetooth` PID 稳定，无 `clientDied` |
| 缺少蓝牙栈时：HAL 初始化失败 | 设计项 | HAL 在 open/initialize 失败时回调 error，框架保持 OFF；负向用例未实测 |
| 驱动与固件：模块产物存在 | 通过 | `out/orangepi3b/dist/` 有 3 个 `.ko`；`lsmod` 见 `uwe5622_bsp_sdio`、`sprdwl_ng`、`sprdbt_tty` |
| 驱动与固件：固件启动后可加载 | 通过 | `marlin download finished and run ok`；WiFi 固件信息读到 chip `0x2355`、MAC `24:b7:2a:a7:b2:5b` |
| HCI 以 tty 暴露：设备节点存在 | 通过 | `/dev/ttyBT0` 为 `crw-rw---- bluetooth bluetooth` |
| HCI 以 tty 暴露：不创建内核 HCI 设备 | 通过 | 无 `hci0`，HAL 直接持有 tty |
| HCI HAL：服务注册成功 | 通过 | `init.svc.vendor.bluetooth-6xyun=running`，AIDL 默认实例可用 |
| HCI HAL：数据通路可用 | 通过 | `HCI Reset successful`、`initialization complete`，后续扫描/配对/A2DP 均走该 HAL |
| HCI HAL：空壳实现被判定为不合规 | 设计项 | HAL 实际组包/拆包 H4 并转发事件，源码可证 |
| 内核 rfkill 上电初始化 | 通过 | PSKEY 176 B、RF 252 B、enable `00 00 01`，与 `hciattach_sprd.c` 一致 |
| 内核 rfkill：重复解除阻塞 | 通过 | 多次 `disable`/`enable` 均成功，无 `EBUSY` |
| 内核 rfkill：初始化失败 | 设计项 | 驱动失败时保持 rfkill blocked 并上报，源码可证 |
| 声明蓝牙与 BLE 特性 | 通过 | `pm list features` 含 `android.hardware.bluetooth` 与 `_le` |
| 可开关、可扫描、可配对 | 通过 | `State: ON`；BLE 24 个地址 / 845 条 Extended Advertising Report；BR/EDR SSP 配对成功 |
| 音频：A2DP 播放 | 通过 | Redmi Buds 3 青春版可听歌，`A2DP Source State: Enabled` |
| 音频：通话 | 不适用 | 产品未声明 telephony，按 spec 的“无 telephony 的产品”场景处理 |
| 音频：音频 HAL 缺失 | 设计项 | `audio.bluetooth.default` 已打包；缺失时协议栈仍可用，属负向场景 |
| 最小安全上下文：服务正常启动 | 通过（permissive） | HAL 服务正常启动，无相关 `avc: denied` |
| 最小安全上下文：访问设备节点 | 通过（permissive） | 读写 `/dev/rfkill`、`/dev/ttyBT0` 正常 |
| 首次使能超时：成功 | 通过 | `bluetooth.gd.start_timeout=8000`，开机首次使能一次成功 |
| 首次使能超时：未放宽 | 设计项 | 属性值已在产品配置中显式设置 |
| 不修改上游：目录无改动 | 通过 | `frameworks/base`、`hardware/interfaces`、`packages/modules/Bluetooth`、`device/generic` 的 `git status --porcelain` 均为 0 |
| 不修改上游：复用公共库 | 通过 | 复用 `android.hardware.bluetooth.hci`、`libbluetooth_offload_hal` 等上游库 |

## WiFi

| 场景 | 结论 | 证据 |
|---|---|---|
| 启动后存在已注册接口 | 通过 | `iw dev` 中真实 STA 接口为 `wlan0`，MAC `24:b7:2a:a7:b2:5b` |
| 模块缺失时的表现 | 设计项 | 模块未构建时接口不存在，WiFi 无法启用；评审可见 |
| 接口由真实驱动创建 | 通过 | 接口来自 `sprdwl_ng`（SDIO），`mac80211_hwsim` 已从 `modules.load` 剔除 |
| WiFi HAL：服务注册成功 | 通过 | `android.hardware.wifi-service` 正常，`dumpsys wifi` 可枚举 |
| WiFi HAL：能枚举真实接口 | 通过 | HAL 报告 `wlan0` |
| WiFi HAL：空壳实现不合规 | 设计项 | `libwifi-hal-uni` 实际执行 nl80211 操作，源码可证 |
| 可启用、可禁用、可扫描 | 通过 | `svc wifi enable`、扫描结果正常，关/开可重复 |
| 驱动与固件：产物存在 | 通过 | `sprdwl_ng.ko` 在 `/vendor/lib/modules`，固件在 `/vendor/firmware` |
| 固件缺失 | 设计项 | 缺失时 probe 失败并保持接口不存在，日志可定位 |
| 关联真实接入点 | 通过 | 使用正确凭据关联成功并取得地址 |
| 连接后的连通性 | 通过 | 联网校验 `VALIDATED`，外网可用（5.4） |
| 凭据错误 | 设计项 | 由 `wpa_supplicant` 标准鉴权失败路径处理，未单独复现 |
| 真实空口能力边界 | 通过 | README 与 `dumpsys wifi` 特性集一致 |
| 与蓝牙共存 | 通过 | 实测“连接 WLAN + A2DP 听歌”并发 |
| 单独关闭 | 通过 | 关闭 WiFi 后蓝牙音频保持可用（6.1） |
| 默认使用真实驱动 | 通过 | 默认 `BOARD_WLAN_DEVICE=unisoc`，无 hwsim 接口 |
| 切换到模拟栈 | 设计项 | `ORANGEPI_WIFI_SIMULATED=true` 仍保留完整分支，未实机切回 |

## 未纳入本次取证的项

- enforcing 下的 SELinux 行为：任务 6.5，用户决定后续统一处理。
- 内核补丁导出：任务 6.7，改为内核仓库两笔本地提交保留。