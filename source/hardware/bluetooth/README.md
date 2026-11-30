# UWE5622 蓝牙 HCI HAL（`android.hardware.bluetooth-service.6xyun`）

实现 `android.hardware.bluetooth.IBluetoothHci/default`，直接拥有 `/dev/ttyBT0`
并以 H4 帧收发 HCI；不注册内核 `hci0`，不使用 `btattach`/`hci_uart`，也不依赖
闭源 `hciattach_opi`。

设计来源：OpenSpec 变更 `orangepi-3b-wireless-bringup` 的 `design.md` D2/D3。

## 分层与时序

```mermaid
sequenceDiagram
    participant Stack as Android 蓝牙栈
    participant HAL as 本 HAL
    participant RF as /dev/rfkill
    participant K as sprdbt_tty
    participant T as /dev/ttyBT0
    Stack->>HAL: initialize(cb)
    HAL->>RF: 写 soft=0（解除软阻塞）
    RF->>K: bluetooth_set_power(false)
    K->>K: start_marlin(BLUETOOTH) + PSKEY/RF/ENABLE（全部走 SDIO）
    Note over HAL: write() 同步返回，随后重新打开 /dev/rfkill 校验状态
    HAL->>T: open + cfmakeraw
    HAL->>T: H4 Reset（01 03 0c 00）
    T-->>HAL: 04 0e 04 01 03 0c 00
    HAL->>Stack: initializationComplete(SUCCESS)
    Stack->>HAL: HCI 命令 / ACL / SCO / ISO
    HAL->>T: H4 帧
    Stack->>HAL: close()
    HAL->>T: close
    HAL->>RF: 写 soft=1
    RF->>K: stop_marlin(BLUETOOTH)
```

要点：

- 内核驱动在 probe 时注册一个**独立且默认 soft-blocked** 的蓝牙 rfkill
  （`tty-sdio/rfkill.c` 的 `rfkill_init_sw_state(bt_rf, true)`）。解除阻塞会同步
  调用驱动的 `set_block`，下载固件并下发 PSKEY/RF/核心使能，所以 HAL 不需要
  再实现一份厂商初始化。
- 内核在 `set_block` 失败时把 rfkill 状态回滚成 soft-blocked。HAL 在 write 之后
  重新读一次 `/dev/rfkill` 快照，状态仍为 blocked 就报 `HARDWARE_INITIALIZATION_ERROR`，
  避免"以为上电成功"的空转。
- 第一次上电耗时可能超过框架默认的 3s 等待窗口，因此产品属性设置了
  `bluetooth.gd.start_timeout=8000`（`ProductConfig.mk`）。
- 连续开关不会踩 `hci_sock` 的 `EBUSY`：本方案根本不绑定内核
  `HCI_CHANNEL_USER`。

## UWE5622 的重复 Command Status

UWE5622 固件对不支持的 vendor 命令会先回 `Command Complete`，再补一条同一
opcode 的 `Command Status`。例如 GD 栈启动时会用 `LE_ADV_FILTER(0xFD57)` 探测
APCF 能力，固件回：

```text
Command Complete LE_ADV_FILTER(0xfd57), status UNKNOWN_HCI_COMMAND(0x01)
Command Status(0x0f) LE_ADV_FILTER(0xfd57)
```

栈在 Complete 时已经把命令从 HCI 队列移除，随后这条多余的 Status 会触发
`hci_layer.cc` 的 `without a waiting command` abort。本 HAL 在事件转交前做一次
针对性去重：记录最近 100ms 内转交过的 vendor `Command Complete` opcode，丢弃
紧跟其后的同 opcode `Command Status`（日志里会出现
`dropping duplicate Command Status for vendor opcode ...`）。

注意 `bluetooth.ble.vnd.included=false` 只能关掉 legacy BTM 的 vendor 能力读取；
GD 的 `le_scanning_manager` 仍会无条件读取 vendor capabilities 并发送这条探测
命令，所以不能用该属性规避，必须在 HAL 去掉重复事件。

### Remote Name Request 的多余 Status

同一固件也会对标准命令 `Remote Name Request(0x0419)` 补发多余或迟到的
`Command Status`。GD 在 `rnr_multiple_name_request` 打开后会用
`requests_.contains(address)` 查找在途请求，收到无人等待的 Status 会直接断言
并 abort：

```text
system/gd/hci/remote_name_request_impl.cc:187
on_start_remote_name_request_status: assert failed: requests_.contains(address)
```

`Command Status` 事件不携带 BD_ADDR，无法按地址匹配，因此 HAL 按 opcode 维护
在途计数：

- `sendHciCommand()` 看到 `0x0419` 加一，看到 `Remote Name Request Cancel(0x041A)` 减一；
- 收到 `0x0419` 的 Command Status 时计数为 0 就丢弃并记日志
  `dropping unexpected Command Status for Remote Name Request (0x0419)`；
- 收到 `0x0419` 的 Command Complete（失败路径）时也把计数销掉。

正常命令的 Status/Complete 序列照常转交。

## 依赖的其它模块

| 组件 | 说明 |
|---|---|
| `sprdbt_tty.ko` | 创建 `/dev/ttyBT0`、注册蓝牙 rfkill，板级模块（内核树 `drivers/net/wireless/uwe5622/tty-sdio/`） |
| `uwe5622_bsp_sdio.ko` | SDIO 核与固件下载 |
| `wcnmodem.bin` / `bt_configure_*.ini` | 安装在 `/vendor/firmware/`，见同仓库 `source/prebuilts/firmware/README.md` |
| `android.hardware.bluetooth.hci` / `.async` | 上游静态库，提供 H4 组包与非阻塞 fd watcher |
| `audio.bluetooth.audio-impl` | 蓝牙音频 AIDL provider，由 `com.android.hardware.audio` 以共享库方式链接 |

设备节点与安全上下文：

- `/dev/ttyBT0` 在 `etc/ueventd.rc` 中设为 `0660 bluetooth:bluetooth`，文件标签
  复用 `hci_attach_dev`；
- `/dev/rfkill` 同样设为 `0660 bluetooth:bluetooth`，标签为本板新增的
  `rfkill_device`；
- HAL 可执行文件复用 AOSP 的 `hal_bluetooth_default_exec`，运行在
  `hal_bluetooth_default` 域（已经是 `hal_server_domain(..., hal_bluetooth)`）。

## 蓝牙音频

本板没有厂商音频 offload 实现，全部走 AOSP 软件通路：

- `android.hardware.bluetooth.audio-impl` 提供
  `android.hardware.bluetooth.audio.IBluetoothAudioProviderFactory/default`；
  `com.android.hardware.audio`（APEX）以 `shared_libs` 方式链接它，所以
  provider 随音频 HAL 注册。产品不重复安装该库，避免同一模块出现第二份
  文件与 VINTF 片段。
- `audio.bluetooth.default`（legacy `hw` 模块）一并打包，供仍走
  `hw_get_module` 的音频实现作为回退；AIDL 音频 HAL 不依赖它。
- 产品属性显式关闭 offload：
  `persist.bluetooth.a2dp_offload.disabled=true`、
  `persist.bluetooth.leaudio_offload.disabled=true`。

验证：

```bash
# 主机端
m android.hardware.bluetooth-service.6xyun
m vendorimage

# 设备端
service list | grep bluetooth
dumpsys bluetooth_manager
```

然后配对耳机，确认 A2DP 播放与 HFP 通话可闻；`dumpsys media.audio_flinger`
中应出现蓝牙输出流。若音频路由不生效，先检查
`/vendor/etc/audio_policy_configuration.xml` 是否包含
`bluetooth_audio_policy_configuration_7_0.xml`（已在产品配置中拷贝）。

## 排障

### 1. 服务是否起来

```bash
service list | grep -i bluetooth
logcat -s android.hardware.bluetooth.service.6xyun:*
```

正常日志顺序：

```text
Bluetooth HAL starting
bluetooth rfkill idx=N unblocked (was soft_blocked=1)
bluetooth rfkill powered on
HCI Reset successful
initialization complete
```

失败时 HAL 会回报 `HARDWARE_INITIALIZATION_ERROR` 或 `UNABLE_TO_OPEN_INTERFACE`，框架侧
`BluetoothManagerService` 会保持蓝牙关闭，不会阻塞开机。

### 2. 内核侧是否完成上电与厂商初始化

```bash
dmesg | grep -iE 'sprdbt|rfkill|start_marlin|Bluetooth vendor init|bt_configure'
```

期望看到 `Bluetooth vendor init done (PSKEY ... B, RF ... B)`。

### 3. 设备节点与权限

```bash
ls -l /dev/ttyBT0 /dev/rfkill
cat /sys/class/rfkill/*/name /sys/class/rfkill/*/soft
```

### 4. 裸 tty 验证（不经过 HAL）

先停掉 HAL 与蓝牙栈，避免占用 tty。tty 与 rfkill 节点都只给 `bluetooth`
组，`shell` 用户不能直接写，需要 root（userdebug/eng 上 `su 0`）：

```bash
stop vendor.bluetooth-6xyun
# 解除软阻塞（idx 以 /sys/class/rfkill 为准）
su 0 sh -c 'echo 0 > /sys/class/rfkill/rfkillN/soft'
# 发 H4 Reset 并读回
su 0 sh -c "printf '\x01\x03\x0c\x00' > /dev/ttyBT0"
su 0 timeout 2 hexdump -C /dev/ttyBT0
```

期望读到 `04 0e 04 01 03 0c 00`。读不到时不要继续 HAL 层排查，回到内核模块与
固件问题（见 `source/prebuilts/firmware/README.md`）。

注意：读取会与 HAL 争抢同一个 tty，验证前务必先 `stop` 服务并确认
框架侧蓝牙已关闭。

### 5. 连续开关

```bash
# 设置中关闭再打开蓝牙，重复 3 次
logcat -s android.hardware.bluetooth.service.6xyun:* BluetoothManagerService:*
```

本方案每次 close 会重新 soft-block 并 `stop_marlin`，下一次 initialize 重新
上电；不应出现 `EBUSY` 或 `ALREADY_INITIALIZED`。