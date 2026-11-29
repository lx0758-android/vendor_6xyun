# Tasks

## 1. 触摸上报稳定性（代码已在工作区，按设计核对与验证）

- [x] 1.1 核对 `raspits_ft5426.c/.h` 与设计 D1-D4 一致：整帧 31 字节突发读、事件标志校验、ID 槽位、5 点、按轴量程一半的跳变门控、单次死区 + 全触摸 tracking、释放防抖、10ms 周期；`scripts/checkpatch.pl -f` 无 error/warning
- [x] 1.2 构建内核并确认模块正常加载：在 `kernel-6.18` 执行 `tools/bazel build //common:orangepi3b_dist` 成功，打包 `m bootimage vendor_bootimage` 后 `dmesg` 无 `ft5426` probe 失败或 I2C 读错误刷屏
- [x] 1.3 `getevent -lt /dev/input/event*` 验证：单指滑动轨迹连续且跟手（无固定滞后、无 2px 阶梯）；按住不动时无新位置事件；两根手指各自落在独立 `ABS_MT_SLOT`
- [x] 1.4 回归既有触摸契约：挂起恢复后触摸可用、驱动卸载不卡住、拔掉面板时系统无幽灵 input 设备（对应 `device/touch-input` 既有场景）

## 2. 熄屏手势可行性门槛

- [x] 2.1 面板熄屏（`input keyevent 26`）后确认 FT5426 仍在线：读取 `FW_VER` 的调试入口或观察 `getevent` 是否仍有触点事件；结论写入设计风险条目。若确认控制器随面板掉电，停止第 3-6 组并回到规格讨论，不继续实现

## 3. 驱动侧双击手势

- [x] 3.1 在 FT5426 驱动增加 `gesture_wake` 设备属性与手势状态机：`gesture_wake=1` 时拦截普通 MT 上报，识别双击后发 `KEY_WAKEUP` 按下/抬起并同步，`gesture_wake=0` 时恢复普通上报；验证：手势模式下 `getevent` 只有 `KEY_WAKEUP`，无 `ABS_MT_*` 帧
- [x] 3.2 落实双击参数（单次按压 ≤250ms、位移 ≤24px、间隔 ≤350ms、中心距 ≤48px、唤醒后 600ms 冷却），集中放在头文件；验证：单击不产生唤醒键，双击只产生一次唤醒键
- [x] 3.3 手势模式下连续读失败仍按 D4 释放触点，驱动卸载/挂起路径不因手势状态机卡住；验证：卸载模块与 `echo mem` 恢复后重复加载无异常

## 4. 电源 HAL 手势模式

- [x] 4.1 `Power::setMode` 处理 `DOUBLE_TAP_TO_WAKE`，`isModeSupported` 返回 true；缓存 `DOUBLE_TAP_TO_WAKE` 与 `INTERACTIVE` 两个状态，取 conjunction 写入 `gesture_wake` 节点，服务启动时先写 0；验证：`logcat` 能看到写入值与失败原因，`dumpsys power` 的模式状态与设置一致
- [x] 4.2 运行期切换验证：亮屏时改设置再熄屏，节点值随之变化；关闭设置后熄屏节点保持 0

## 5. 产品配置、权限与 selinux

- [x] 5.1 overlay 增加 `config_supportDoubleTapWake=true`；验证：设置 → 显示中出现"点按唤醒"，默认关闭（`Settings.Secure.DOUBLE_TAP_TO_WAKE` 为 0）
- [x] 5.2 `init.orangepi_3b.rc` 在 `on boot` 对 `/sys/devices/platform/fe5a0000.i2c/i2c-1/1-0038/gesture_wake` 执行 `chown system system` 与 `chmod 0660`；验证：`ls -l` 显示 `system system` 与 `0660`
- [x] 5.3 sepolicy 为节点路径增加专用类型（`file.te` + `genfs_contexts`），`hal_power_default` 获得读写、`vendor_init` 获得 `setattr` 以完成 `chown/chmod`；验证：`ls -Z` 标签正确，`dmesg`/`logcat` 无 `avc: denied` 写到该节点

## 6. 端到端集成验证

- [x] 6.1 熄屏 + 开启双击唤醒：双击点亮显示并回到锁屏；单击不点亮；连续三次双击不出现重复唤醒抖动
- [x] 6.2 关闭双击唤醒或点亮屏幕：触摸行为与改造前一致，手势模式下不残留拦截
- [x] 6.3 多点回归：双指缩放、双指点击、快速滑动、静止按住四项主观验收，对照第 1 组数据无回退
- [x] 6.4 重启后设置保持，HAL 启动初值为 0 不误拦截首次触摸

## Workflow follow-up

- 全部任务完成后运行 `openspec validate`，再按项目评审要求归档，归档后确认 `openspec/specs/device/touch-input/spec.md` 与 `openspec/specs/device/power-hal/spec.md` 已合并本次 delta。