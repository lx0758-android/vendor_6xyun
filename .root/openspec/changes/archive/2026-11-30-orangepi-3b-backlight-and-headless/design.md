# Design

## Context

见 `proposal.md` - Why。可核实的状态与现场证据：

- 面板背光由桥接板 ATtiny 的 `REG_PWM` 控制，面板驱动把它注册为标准 backlight（`/sys/class/backlight/rpi_touchscreen`），HWC 通过 `SysfsBacklightController` 写该节点。
- HWC 服务以 `user system`、`group graphics drmrpc` 运行（`external/drm_hwcomposer/hwc3/hwc3-drm.rc`）；backlight sysfs 默认是 `root:root 0644`，HWC 写入返回 `EACCES (13)`。内核日志为 `Failed to set brightness to ... (13)`、`Failed to turn backlight on at ... (13)`。
- 拖动亮度滑块时框架连续下发亮度步进；每一步的 composer brightness 命令都失败。实测：运行时手动 `chmod 0660` 前滑块持续闪；`chmod` 后同一操作不闪；重启后权限丢失，闪恢复；再次 `chmod` 又不闪。
- `cmd display set-brightness` 的参数是 0.0~1.0 的 float；之前用 `20`/`90` 做的“不闪”对照是超范围值，实际没有产生有效亮度变化，因此不能作为对照。
- 未接 DSI 时，`dw_mipi_dsi_rockchip_host_attach()` 没有机会调用 `component_add()`；而 `rockchip_drm_match_add()` 会把已 probe 的 DSI 平台设备加入 master 的 component match，master 永远等不到该 component，`/dev/dri/card0` 不出现。
- 当前 `androidboot.selinux=permissive`，因此 `EACCES` 只能来自 Unix 文件模式，不是 SELinux。

约束：

- 不在驱动里按“这块克隆屏不能调光”写死；是否固定由板级设备树声明。
- 不改 AOSP 上游；设备侧改动放在 `vendor/6xyun/product` 与内核板级改动。
- 不引入幽灵显示设备（无面板时不暴露 DSI connector）。
- 有屏时的模式、密度、触摸行为不得改变。

## Goals / Non-Goals

**Goals:**

- 拖动亮度滑块、`settings put system screen_brightness` 均不再造成可见闪屏。
- 面板背光在硬件不支持调光时保持一个稳定电平，同时保留标准 backlight 接口与熄屏/亮屏语义。
- 未接 DSI 面板时系统仍能启动：有 HDMI 则 HDMI 为主显示，无 HDMI 则 headless null-display。
- 无面板时不产生可枚举的幽灵 DSI 显示。

**Non-Goals:**

- 不做真正的 PWM 调光支持（硬件不支持）。
- 不隐藏或移除 Settings/SystemUI 的亮度滑块；滑块仍可操作，但视觉亮度固定。
- 不做 DSI 面板运行中热插拔后的重新绑定；无面板开机后接入 DSI 需重启。
- 不把 SELinux 转为 enforcing，也不补齐 enforcing 下的 backlight sepolicy。
- 不改 HDMI 模式选择、密度映射、触摸方向等既有行为。

## Decisions

### D1：固定背光电平由设备树声明，驱动收敛并去重

在面板驱动增加可选属性 `raspberrypi,fixed-backlight-level = <N>`。声明后：

- `update_status()` 把所有非 0 请求收敛为 N，0（blank/熄屏）仍写 0；
- 记录 `last_pwm`，与上次写入值相同时直接返回，不产生 I2C 写；
- `get_brightness()` 返回固定电平（或已写入的实际值）。

板级 `rk3566-orangepi-3b-v1.1.dts` 对克隆面板声明 `<255>`。

备选：

| 方案 | 问题 |
| --- | --- |
| 驱动里直接写死“不可调光” | 绑定具体硬件，原版可调光面板会被误伤 |
| `max_brightness = 1` | 框架低亮度会映射到 0，可能把背光关掉，反而产生闪 |
| 不注册 backlight | 恢复模式 `max_brightness` 缺失，丢失标准接口 |
| 只改框架隐藏滑块 | 不能阻止 `settings`/其他调用方继续下发亮度 |

### D2：HWC 背光权限由 vendor init 下发

在 `init.orangepi_3b.rc` 的 `on post-fs-data` 中把 `brightness` 与 `bl_power` chown 为 `system:system`、chmod `0660`。

选 `post-fs-data` 而不是 `on boot`：`on boot` 里的 `class_start hal` 可能先于 vendor rc 的同名 action 执行，导致 HWC 初始化后的首批亮度写入仍失败；`post-fs-data` 晚于 `late-fs` 的模块加载、早于 `boot`。

备选：

| 方案 | 问题 |
| --- | --- |
| `ueventd.rc` 规则 | backlight 的真实 inode 在 `/sys/devices/.../backlight/...`，class 路径是 symlink，匹配规则容易落空 |
| 驱动里 chown 到固定 uid | 把 Android 用户模型写进内核驱动，违反分层 |
| 仅靠 SELinux 放行 | 当前是 permissive，且不能解决 `root:root 0644` 的 DAC 限制 |

### D3：DSI 无客户端超时兜底，bind 时跳过 encoder

`dw_mipi_dsi_rockchip_probe()` 在成功 probe 后启动 2 秒 `delayed_work`：

- 面板正常 attach 时 `host_attach()` 先 `cancel_delayed_work_sync()`，行为与原来完全一致；
- 超时仍无客户端时，worker 把 `usage_mode` 置为 DSI 并 `component_add()`，master 得以绑定；
- `dw_mipi_dsi_rockchip_bind()` 发现 `panel_attached == false` 时直接返回成功，不创建 DSI encoder/connector；
- `unbind()` 用 `dsi_bound` 保护，跳过 encoder 的路径不会去释放未启用的时钟/电源。

为什么不在 `rockchip_drm_match_add()` 里直接跳过无客户端的 DSI：带屏时面板要到 `late_initcall` 的 deferred probe 才 attach，而 master probe 更早，会在匹配阶段把“带屏”误判成“无屏”，导致 DSI 永久不绑定。

备选：

| 方案 | 问题 |
| --- | --- |
| 匹配阶段跳过无客户端 DSI | 时序上会误杀带屏场景（见上） |
| 无面板时注册 stub panel/bridge | 会创建 0 模式的幽灵 DSI connector，违反“不暴露不存在的显示” |
| 让 DSI 在 probe 时无条件 component_add | master 会在面板 attach 前就绑定，DSI encoder 永远建不起来 |

### D4：闪屏的根因是“命令失败”，不是 PWM 本身

两条独立问题叠加：

1. 没有权限时，HWC 的 composer brightness 命令每步都失败；连续步进的失败路径表现为整屏闪。
2. 权限放开后，如果仍按请求写 `REG_PWM`，这块克隆面板会对 PWM 变化产生闪；固定电平 + 去重后不再写。

因此 D1 与 D2 必须同时存在：只修权限会退化为 PWM 闪；只修固定电平则命令仍失败，闪依旧。

现场验证：chmod 后用 `cmd display set-brightness 0.1/0.9`，内核记录 `bl_update req=210..250 mapped=255 last=255`，无 I2C 写、无闪；重启后闪恢复，再 chmod 又消失。

## Risks / Trade-offs

- [无屏开机要等 2 秒才出现 card0] → 只影响无屏启动，SurfaceFlinger 启动远晚于该窗口；超时值集中在 `DW_DSI_NO_CLIENT_TIMEOUT_MS`，可调。
- [面板 probe 晚于 2 秒超时] → 本次开机 DSI 不可用，但 HDMI/headless 仍可启动；重启恢复。面板驱动为内建，正常在 `late_initcall` 立即 attach。
- [亮度滑块变成无视觉效果] → 与“硬件不支持调光”一致；需要隐藏滑块时另做 UI 变更。
- [init rc 硬编码 `rpi_touchscreen` 名称] → 面板驱动改名时需同步；名称属于板级配置，放在产品 init rc。
- [当前 SELinux permissive] → 以后转 enforcing 时需要为 backlight sysfs 定义类型并给 HWC 域写权限，同时补 HWC 可执行文件标签；本次不处理。
- [同一背光控制器被分配给所有显示] → 上游 drm_hwcomposer 的已知限制；固定电平下不会造成可见差异。

## Migration Plan

1. 内核侧：构建 `tools/bazel run //common:orangepi3b_dist`，再 `m bootimage`，刷 `boot.img`。
2. 设备侧：`m vendorimage`，通过 fastbootd 刷 `vendor.img`（或整包 `m` 后刷 `super.img`）。
3. 验证：
   - `/sys/class/backlight/rpi_touchscreen/{brightness,bl_power}` 为 `system:system 0660`；
   - 拖动亮度滑块、`settings put system screen_brightness` 不闪；
   - `actual_brightness` 保持 255（熄屏 0），`brightness` 随请求变化；
   - 不接 DSI 排线开机，`/dev/dri/card0` 存在，`dumpsys SurfaceFlinger --display-id` 出现 `HEADLESS-MODE`（无 HDMI）或 HDMI 为主显示。
4. 回退：还原上述三个内核文件与 init rc 即可；回退后恢复“亮度无效+闪屏”和“无屏无法启动”的旧行为。

## Open Questions

无。