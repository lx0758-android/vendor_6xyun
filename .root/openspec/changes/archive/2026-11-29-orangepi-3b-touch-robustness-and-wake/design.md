# Design

## Context

- 触摸硬件是面板侧 FT5426，挂在 `i2c1`（`fe5a0000.i2c`，地址 `0x38`），与面板控制器 `0x45` 共用总线。板级 DSI 座没有触摸中断网络，触摸只能轮询，见 `openspec/changes/archive/2026-11-23-orangepi-3b-display-bringup/design.md:9`。
- 现有驱动 `kernel-6.18/common/drivers/input/touchscreen/raspits_ft5426.c` 每 17ms 轮询一次，先读 `TD_STATUS` 再单独读 P1，未校验事件标志，只声明单点。
- FT5426 的寄存器布局与树内 `edt-ft5x06.c` 一致：`0x02` 是触点数量，从 `0x03` 起每个触点 6 字节（`XH/XL/YH/YL/WEIGHT/MISC`），事件标志在 `Pn_XH` 的 bit7:6，触点 ID 在 `Pn_YH` 的 bit7:4。
- 本机为常供电设备，产品 overlay 固定 `config_useAutoSuspend=false`，`PowerManagerService` 不会调用 `nativeSetAutoSuspend(true)`；SystemSuspend 服务虽然存在，但只在手动 `echo mem` 时才会挂起。该策略由 `openspec/specs/device/suspend-policy/spec.md` 约束。
- 电源 HAL 位于 `vendor/6xyun/source/hardware/power/`，以 `user system` 运行；当前 `setMode` 不处理 `DOUBLE_TAP_TO_WAKE`，`isModeSupported` 也返回 false。产品 overlay 未声明 `config_supportDoubleTapWake`，因此设置页不显示"点按唤醒"。
- 工作区里的驱动改动已经完成一部分（未提交），本设计以该实现为基线，后续任务以验证和补齐为主。

## Goals / Non-Goals

**Goals:**

- 触摸上报在同一控制器帧内自洽，多指槽位稳定，静止与单帧尖刺不上屏。
- 在不修改 AOSP 上游的前提下，走 AOSP 既有的"框架开关 → Power HAL 模式 → 触摸控制器"链路实现双击唤醒。
- 双击唤醒只在系统未挂起的前提下生效，行为边界在规格中写明，不做硬件改动。

**Non-Goals:**

- 不飞线触摸 INT，不把驱动改成中断驱动，不支持从 deep suspend 唤醒。
- 不做触摸手势集合（上滑/下滑/画圈等），只做双击。
- 不引入内核侧坐标校准或与具体面板绑定的常量；坐标范围继续来自设备树。
- 不改面板驱动、不改 `edt-ft5x06` 上游驱动。

## Decisions

### D1：整帧突发读 + 事件标志 + 触点 ID 槽位

一次 `i2c_transfer` 从 `0x02` 连读 `1 + 6×5 = 31` 字节，状态与 5 个触点记录来自同一帧；逐点检查 `Pn_XH` 的 bit7:6，只接受 DOWN（0）与 CONTACT（2）；用 `Pn_YH` 高半字节的触点 ID 选槽位，ID 越界或重复时退回空闲槽位。

替代方案：继续分两次读、只加事件标志校验。这样能修掉抬手误报，但刹不住"状态与坐标跨帧"的瞬移，也修不了两指串位，因此舍弃。

### D2：声明 5 点并维护独立槽位

FT5426 本身支持 10 点；7 寸面板实际很少超过 5 指，而每多一个点每条帧多 6 字节总线开销。取 5 点，`input_mt_init_slots(..., 5, INPUT_MT_DIRECT)`，每个触点按 ID 固定槽位，槽位消失时单独上报抬起。

替代方案：继续单点交付。这会保留"两指时 P1 在两个手指之间跳"的根因，与本次规格冲突，舍弃。

### D3：绝对跳变门控 + 单次死区（零延迟滤波）

中值滤波固定延迟一个采样周期，实测滑动迟滞明显；先试的"速度自适应门控"在控制器上报率低于轮询率时会把连续两帧相同的样本算成 `step=0`，随后把真实的快速位移当尖刺持续丢弃，实测出现"基本滑不动"，已弃用。最终采用两条最保守、只作用于异常样本的规则：

- **跳变门控（按量程）**：单次位移超过该轴量程的一半才丢弃并保留上一次接受值（本板 X 为 400px、Y 为 240px，10ms 内相当于 40000px/s，手指不可能达到）；其余样本一律直接上报，快速甩动不会被拦。此前用固定 48px 阈值时，快速甩动每帧位移就超限，样本被持续丢弃、位置冻结，系统把甩动当成"按住不动"，实测表现为"滑太快就不滑"。
- **单次死区**：只在"按下后尚未移动"时生效，小于 3px 的变化不上报，用来压掉静止抖动；一旦本次触摸发生过移动，剩余时间全部按 1px 跟随，不再退回死区，避免控制器更新间隙重新进入死区导致拖动一顿一顿。
- **释放防抖**：触点连续 2 次轮询缺失才上报抬起，避免控制器偶发漏帧把一次拖动切成多次点击。

替代方案：3 点中值。每次固定延迟一个采样周期，正是之前"迟滞大"的来源。
替代方案：速度自适应门控。依赖相邻样本的步长，在重复样本存在时误判，已实测否决。

### D4：轮询周期回到 10ms

8ms 采样在控制器约 100Hz 时会产生大量重复样本，也让门控/防抖的判定依赖"相邻两帧相同"这类时序细节；实测这一轮改动出现了拖动卡死。回到 10ms 与控制器同频，每帧基本都有新数据；31 字节在 100kHz 总线上约 3ms，占空比约 30%，面板 `0x45` 的背光写入仍有余量。连续 3 次读失败时主动释放所有触点，避免相机共用总线抖动时"手指卡住"。

### D5：双击判定放在内核驱动

驱动在熄屏手势模式下自行维护按下/抬起时间与位移，满足条件后上报 `EV_KEY/KEY_WAKEUP` 的按下与抬起，并同步一次。判定参数：单次按压不超过 250ms、按下到抬起的位移不超过 24px、两次按压间隔不超过 350ms、两次触点中心距离不超过 48px、唤醒后 600ms 冷却。参数集中在驱动头文件，便于按面板手感调整。

替代方案一：在框架层加双击判定。需要改 `frameworks/native` 上游，违反项目约束。
替代方案二：由某个 vendor 应用读取触摸事件再触发唤醒。触摸设备的访问受 SELinux 限制，且熄屏期间触摸事件仍需经过应用层，延迟与权限成本都更高。

### D6：手势使能通道用驱动 sysfs 节点 + Power HAL

驱动在 i2c 设备上暴露 `gesture_wake`（0/1）节点。Power HAL 缓存"用户是否开启双击唤醒"与"是否处于交互态"两个状态，节点值取二者 conjunction：仅当"已开启且熄屏"时为 1。HAL 在 `setMode(DOUBLE_TAP_TO_WAKE, ...)` 与 `setMode(INTERACTIVE, ...)` 后都重新计算并写入，服务启动时先写 0。

选这条链路的原因：AOSP 的双击唤醒契约就是 `config_supportDoubleTapWake → PowerManagerService → nativeSetPowerMode → Power HAL`（`PowerManagerService.java:1673`、`:1708-1713`），HAL 是唯一被框架授权的下传点；屏幕状态也只有框架会主动告知（`setInteractive` → `Mode.INTERACTIVE`）。

替代方案：驱动自己订阅 DRM 面板事件判断屏幕状态。可行，但会让触摸驱动与面板驱动产生耦合，且仍需要一个用户设置的入口；把它拆成"HAL 负责策略、驱动负责手势"更清晰。

### D7：手势模式下拦截普通触摸

`gesture_wake=1` 时驱动不向上层报普通 MT 事件，只做双击判定；识别到双击后发唤醒键并进入冷却，`gesture_wake` 归零后恢复普通上报。这样熄屏期间的单击不会进入前台，也避免"熄屏触摸唤醒应用"的副作用。

替代方案：熄屏时照常上报触摸，只额外补发唤醒键。这样单击会落到前台（虽然界面不可见），存在误触风险，舍弃。

### D8：节点权限与 SELinux

驱动属性由 i2c client 的 `dev_groups` 创建，默认 `0644 root:root`；而 HAL 以 `system` 运行，无法直接写。采用两层处理：

1. 板级 `init.orangepi_3b.rc` 在 `on boot` 对该节点执行 `chown system system` 与 `chmod 0660`；
2. 板级 sepolicy 为节点真实路径 `/devices/platform/fe5a0000.i2c/i2c-1/1-0038` 增加专用类型（`genfscon`），并只给 `hal_power_default` 读写权限；`vendor_init` 额外获得该文件的 `setattr`，因为 AOSP 对 `vendor_init` 只给了 `sysfs_type` 的 `rw_file_perms`，不含 `chown/chmod` 需要的 `setattr`。

不用 ueventd 的 `sysfs` 规则：规则的生效点是设备 uevent，而驱动的 `dev_groups` 属性在 `device_add` 之后才创建；虽然驱动绑定时会再发一次 `KOBJ_BIND`，但内核模块在 first stage 就从 vendor ramdisk 加载，此时 vendor 的 `ueventd.rc` 往往尚未可用，规则是否生效依赖启动阶段细节。`on boot` 的 `chown/chmod` 在 second stage 执行，节点与权限上下文都已就绪，结果确定。

也不把节点做成全局可写或让整个 Power HAL 以 root 运行，避免扩大权限面。

### D9：产品开关与默认值

`vendor/6xyun/product/orangepi_3b/overlay/frameworks/base/core/res/res/values/config.xml` 增加 `config_supportDoubleTapWake=true`，让设置页出现开关；`Settings.Secure.DOUBLE_TAP_TO_WAKE` 默认仍为 0，由用户主动开启。

### D10：数据通路与时序

```mermaid
sequenceDiagram
    participant HAL as Power HAL
    participant DRV as ft5426 驱动
    participant IC as FT5426
    participant Input as InputReader
    participant PMS as PowerManagerService

    PMS->>HAL: setMode(DOUBLE_TAP_TO_WAKE, true)
    HAL->>DRV: gesture_wake = 0（仍亮屏）
    PMS->>HAL: setMode(INTERACTIVE, false)
    HAL->>DRV: gesture_wake = 1
    DRV->>IC: 每 10ms 突发读 0x02..0x20
    IC-->>DRV: 状态 + 5 个触点（同帧）
    Note over DRV: 事件标志校验 → 槽位 → 双击判定
    DRV->>Input: KEY_WAKEUP 按下/抬起
    Input->>PMS: 唤醒键
    PMS->>HAL: setMode(INTERACTIVE, true)
    HAL->>DRV: gesture_wake = 0
    DRV->>Input: 恢复普通 MT 上报
```

## Risks / Trade-offs

- **[熄屏后 FT5426 可能随面板一起掉电]** → 已实测排除：面板 `disable()` 只写 attiny 的 `REG_POWERON=0`，触摸控制器仍由 3V3 供电并继续上报，熄屏双击可以点亮显示（任务 2.1 结论）。
- **[手动 `echo mem` 挂起后双击失效]** → 产品默认不自动挂起（`device/suspend-policy`），规格已把该边界写明；后续若启用自动挂起，需要先补触摸 INT 线。
- **[手势模式误拦截触摸]** → 屏幕点亮时框架必然调用 `Mode.INTERACTIVE=true`，HAL 会立即把节点写 0；驱动在 resume/rebind 时也会复位为 0。
- **[i2c 总线负载升高]** → 每条帧从 5 字节升到 31 字节，占空比约 30%；若实测影响面板背光写入，把点数降到 3 或把周期放宽到 12ms（两者都在头文件中可调）。
- **[单次死区带来慢速拖动的起步台阶]** → 死区为 3px，本次触摸一旦移动就不再回退到死区；若仍嫌起步"粘"，把 `FT5426_START_MOVE_PX` 降到 2，代价是静止时可能出现 2px 抖动。
- **[5 点声明改变既有能力]** → 需要双指缩放/双指点击回归验证，确认没有把单点时代的手势行为破坏。
- **[新增 sysfs 节点与 sepolicy]** → 标签、`genfscon` 路径、init `chown` 三者任一遗漏都会让 HAL 写入失败；任务中安排一次 `dmesg`/`logcat` 的写入失败检查。

## Migration Plan

- 驱动、Power HAL、overlay、init rc、sepolicy 都是板级改动，可随整机镜像一次交付；回滚只需把 `config_supportDoubleTapWake` 置回 false，并让 HAL 不再写节点（手势节点默认 0，等价于功能不存在）。
- 触摸稳定性部分与双击唤醒相互独立：即使手势功能回退，新的帧读取与滤波逻辑仍可保留。
- 归档时由 OpenSpec 把 delta 合并进 `device/touch-input` 与 `device/power-hal` 主规格。

## Open Questions

- 无。熄屏后触摸控制器是否掉电已由实测确认：控制器保持在线，双击唤醒可用。