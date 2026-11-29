# Proposal

## Why

Orange Pi 3B 的 DSI 面板背光由桥接板 ATtiny 经 I2C 控制，手上的克隆面板并不支持 PWM 调光。HWC 写 backlight sysfs 又被权限拒绝（EACCES），拖动亮度滑块时连续的 composer 亮度命令不断失败，表现为整屏明暗跳变/黑一下。

不接 DSI 屏时，DSI 控制器会一直等待永远不会 attach 的面板组件，Rockchip DRM master 无法绑定，`/dev/dri/card0` 不出现，SurfaceFlinger/合成器/gralloc 全部起不来，系统无法启动。

## What Changes

- 面板背光驱动支持设备树属性 `raspberrypi,fixed-backlight-level`：非 0 亮度请求收敛为同一固定电平，相同值不重复写 `REG_PWM`；板级 DTS 对不支持调光的克隆面板声明该属性。
- vendor init 在 `post-fs-data` 阶段把 HWC 需要的 `/sys/class/backlight/rpi_touchscreen/{brightness,bl_power}` 设为 `system:system 0660`，保证 composer 的亮度命令成功返回。
- Rockchip DSI 主机在开机后限定时间内没有 DSI 客户端 attach 时，自行注册为 DRM component；component bind 在无面板时跳过 DSI encoder，使 DRM master 仍能绑定。
- 无 DSI 时由 HDMI 作为主显示；HDMI 也不存在时由 drm_hwcomposer 的 headless null-display 作为虚拟主显示完成开机，不暴露幽灵 DSI connector。

## Capabilities

### New Capabilities

- `kernel/display-stack`: 内核显示驱动契约：DSI 面板背光设备与固定电平模式、DSI 主机在无客户端时的 component 兜底、无面板时不暴露幽灵显示。

### Modified Capabilities

- `device/display-outputs`: 面板背光增加固定电平模式与 HWC 可写约束；新增无任何显示输出时以无头模式完成开机的行为。

## Impact

- 内核：`drivers/gpu/drm/panel/panel-raspberrypi-touchscreen.c`、`drivers/gpu/drm/rockchip/dw-mipi-dsi-rockchip.c`、`arch/arm64/boot/dts/rockchip/rk3566-orangepi-3b-v1.1.dts`
- 设备：`vendor/6xyun/product/orangepi_3b/init/init.orangepi_3b.rc`
- 运行时影响：亮度滑块不再产生实际亮度变化（固定电平）；无 DSI 时 DRM 设备约延迟 2 秒出现并进入 HDMI/无头显示；有屏时的模式、密度、触摸路径不变。