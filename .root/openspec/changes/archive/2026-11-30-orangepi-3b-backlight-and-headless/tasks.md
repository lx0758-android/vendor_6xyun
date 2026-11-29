# Tasks

> 本变更的代码已在实机完成并验证；下列任务按完成状态记录，作为归档依据。

## 1. 面板固定背光电平

- [x] 1.1 面板驱动解析 `raspberrypi,fixed-backlight-level`，非 0 请求收敛为固定电平、0 仍写 0，并用 `last_pwm` 跳过重复 I2C 写（`drivers/gpu/drm/panel/panel-raspberrypi-touchscreen.c`）；验证：代码审查 + 实机 `actual_brightness` 保持 255、拖动滑块不再写 `REG_PWM`
- [x] 1.2 板级 DTS 对克隆面板声明 `raspberrypi,fixed-backlight-level = <255>`（`rk3566-orangepi-3b-v1.1.dts`）；验证：构建出的 v1.1 dtb 含该属性，v2.1 不含

## 2. HWC 背光写权限

- [x] 2.1 vendor init 在 `on post-fs-data` 将 `/sys/class/backlight/rpi_touchscreen/{brightness,bl_power}` 设为 `system:system 0660`（`init.orangepi_3b.rc`）；验证：实机 `ls -l /sys/class/backlight/rpi_touchscreen/` 权限正确，HWC 日志不再出现 `EACCES (13)`
- [x] 2.2 验证权限修复前后差异：权限缺失时滑块持续闪，`chmod` 后同一操作不闪；重启丢失权限后闪恢复；验证：实机复现三次，日志记录于 design.md

## 3. 无 DSI 面板启动

- [x] 3.1 DSI 控制器在限定时间无客户端 attach 时通过 `delayed_work` 自行 `component_add`，`bind` 在 `panel_attached == false` 时跳过 encoder，`unbind` 用 `dsi_bound` 保护（`dw-mipi-dsi-rockchip.c`）；验证：代码审查 + 不接 DSI 排线开机
- [x] 3.2 无 DSI 时确认 `/dev/dri/card0` 存在、SurfaceFlinger 以 HDMI 或 `HEADLESS-MODE` 1024x768 主显示完成开机，且不出现幽灵 DSI connector；验证：`/dev/dri/`、`dumpsys SurfaceFlinger --display-id`
- [x] 3.3 带 DSI 面板时确认行为不回归：面板正常 attach、DSI 仍为内部主显示，HDMI 并发与热插拔不受影响；验证：接屏开机与双屏验证

## 4. 集成与回归

- [x] 4.1 内核构建 `tools/bazel run //common:orangepi3b_dist` 通过，`m bootimage vendorimage` 通过；验证：产物时间戳与镜像内容核对
- [x] 4.2 背光回归：拖动亮度滑块、`settings put system screen_brightness` 均不闪；`brightness` 随请求变化，`actual_brightness` 固定为 255（熄屏 0）；验证：实机操作 + sysfs 读数
- [x] 4.3 无屏回归：不接 DSI 排线可正常进入系统，adb 与系统服务可用；验证：实机开机 + adb

## Workflow follow-up

- 代码评审通过后归档本变更，合并 delta 到 `openspec/specs/device/display-outputs/spec.md`。
- 若后续转为 SELinux enforcing，另起变更补 backlight sysfs 类型与 HWC 域写权限。