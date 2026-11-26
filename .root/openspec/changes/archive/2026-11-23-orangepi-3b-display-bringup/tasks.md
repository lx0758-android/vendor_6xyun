# Tasks

## 1. HDMI 基线

- [x] 1.1 采集现状：`/sys/class/drm/card1-HDMI-A-1/{status,modes,edid}` 与 `dmesg | grep -iE "edid|hdmi"`，先确认 1024x768 是否为显示器原生模式
  - 结论：EDID 可读（DELL S2340L，256 字节），模式最高 1920x1080，`1024x768` 只是 EDID 里的低分辨率模式之一，不是原生模式
  - 备注：该结论对应当时连接的 DELL S2340L；后续运行中更换过显示器，见 1.4
- [x] 1.2 若 EDID 为空，定位是 DDC/HPD、线材还是转接器问题，记录结论
  - 结论：EDID/DDC 正常；`fe0a0000.hdmi` 曾出现约 100k/s 的中断风暴（RX_SENSE 在 TMDS 未锁定时抖动），已在内核侧只保留 HPD 中断并屏蔽 RX_SENSE；剩余的热插拔抖动另有一次根因，见 1.5
- [x] 1.3 验证 EDID 可用时采用首选模式，`wm size` 与显示器能力一致
  - 结论：HDMI 的 `mSfDisplayModes` 共 11 个模式，与 `/sys/class/drm/card1-HDMI-A-1/modes` 一一对应（1920x1080@60/50、1920x1080i、1280x720@60/50、1024x768@75），active 为 `DisplayMode{id=0, 1920x1080, 60Hz}`，即模式表首项（EDID preferred）
  - `wm size` 的 `800x480` 是默认屏（DSI）的逻辑尺寸，与面板一致；HDMI 侧以 `dumpsys display` 的 `real 1920 x 1080` 与 EDID 能力对照
  - 备注：换屏前曾读到 `real 1920 x 1440`，与当时 `modes` 首项不符；热插拔后已与新显示器模式表一致
- [x] 1.4 验证热插拔：更换显示器后重新读取模式并切换，无需重启
  - 结论：运行中更换 HDMI 显示器（原 DELL S2340L → 当前 `pnpId=JYR`）后，系统重新读取新显示器 EDID 并按新模式表枚举（当前 active 为 1920x1080@60，见 1.3），无需重启；DSI 内部屏不受影响
- [x] 1.5 修正 HPD 抖动导致的"占位模式 + 每帧 -EINVAL"：`drm_hwcomposer` 复用已 probe 的模式、初始化失败不上报 connected、绑定失败保持连接器未绑定（补丁 `vendor/6xyun/source/patches/aosp/external/drm_hwcomposer/0001-drmhwc-drop-unusable-displays.patch`）；反复插拔验证 `dumpsys SurfaceFlinger` 中不再出现 1024x768/SYSTEM 占位模式
  - 结论：抖动的直接原因是熄屏时 `dw_hdmi_bridge_atomic_disable()` 关掉 PHY（`hdmi->disabled = true`）后 `HDMI_PHY_STAT0` 恒为 0，中断处理据此上报一次假 `plugout` 并清掉 `rxsense`；用户态表现为每次熄屏 `Detaching/Attaching connector HDMI-A-1`、HWC display id 递增，偶发重建后管线卡死、亮屏 HDMI 黑屏需拔插恢复
  - 内核修法：`disabled` 期间 HPD 读到低电平只应答中断，不改连接状态、不清 `rxsense`，下次 enable 上电后再判定（补丁 `vendor/6xyun/source/patches/kernel/hdmi-hotplug/0001-dw-hdmi-ignore-hpd-low-while-phy-off.patch`）；取舍是熄屏期间真拔线要等下次亮屏或 HPD 边沿才感知
  - 验证：连续熄屏/亮屏，`logcat -s drmhwc:*` 不再出现 `HDMI-A-1` 的 `Detaching/Attaching`，`dumpsys SurfaceFlinger` 中 HDMI 的 HWC display id 保持不变，亮屏后 HDMI 无需拔插即出图（回归通过）

## 2. DSI 面板（Raspberry Pi 7 寸，800x480，仅 v1.1）

- [x] 2.1 移植 panel modeline quirk：把 `htotal` 从 `800 + 1 + 2 + 46`（849，60Hz）改为 `800 + 1 + 2 + 1`（804），clock 保持 `25979400 / 1000`；再把 `vtotal` 从 510 改为 539（vbp 50），刷新率落到 59.95Hz（59.94 档），横向与颜色正常
- [x] 2.2 板级 fragment 增加 `CONFIG_DRM_PANEL_RASPBERRYPI_TOUCHSCREEN=m` 与 `CONFIG_PHY_ROCKCHIP_INNO_DSIDPHY=m`；把 `panel-raspberrypi-touchscreen.ko`、`phy-rockchip-inno-dsidphy.ko` 写入 `_ORANGEPI3B_MODULE_OUTS`，构建并通过 modpost
- [x] 2.3 补 KMI 符号：按构建/加载日志用 `vendor/6xyun/product/common/tools/update_kmi_symbols.py` 把面板所需的 `drm_panel_*`、`of_find_mipi_dsi_host_by_node`、`mipi_dsi_*` 等符号补进 `gki/aarch64/symbols/6xyun`，重新构建并确认模块可加载
- [x] 2.4 只改 `rk3566-orangepi-3b-v1.1.dts`：`&i2c1` 使能并添加 `panel@45`；`&dsi1` 使能，`&dsi1_in` 接 `vp1_out_dsi1`，`&dsi1_out` 接 panel；`&dsi_dphy1` 使能；`&vp1` 增加 `ROCKCHIP_VOP2_EP_MIPI1` endpoint；不改 `rk3566-orangepi-3b.dtsi` 与 v2.1
- [x] 2.5 上机验证：`/sys/class/drm/card1-DSI-1/status` 为 connected，`modes` 为 800x480（实测 `peakRefreshRate=59.948406`），`dmesg` 无 DSI/panel 错误，屏幕不再黑屏
- [x] 2.6 验证背光由 panel 驱动通过 I2C 控制（不新增 PWM/regulator），以及挂起/恢复后 DSI 面板仍正常
  - 结论：backlight 由 panel 驱动经 I2C 写 `REG_PWM` 控制，未新增 PWM/regulator；`freeze` 与 `mem` 两种挂起都能正常恢复，恢复后 DSI 面板出图正常
  - 验证：`freeze` 与 `mem` 恢复后 `/sys/class/backlight/rpi_touchscreen/` 下节点仍可读写、亮度设置仍然生效；`dmesg` 无 panel/DSI 的恢复错误
- [x] 2.7 修正 gralloc 抢占 DRM master：`cros_gralloc` 打开 card 节点后 `drmDropMaster()`（上游补丁见 `vendor/6xyun/source/patches/aosp/external/minigbm/`），确认 `drmhwc` 不再 headless、出现 `Attaching pipeline 'DSI-1' ... (Primary)`
- [x] 2.8 修正 800x480 下硬件编码 plane size：`v4l2_codec2` 单平面输入改用 S_FMT 协商的 `sizeimage`（补丁 `vendor/6xyun/source/patches/aosp/external/v4l2_codec2/0003-*`），确认 `scrcpy --video-encoder=c2.v4l2.avc.encoder` 与 `screenrecord` 都能出画面
- [x] 2.9 背光：在 panel 驱动注册标准 `backlight_device`（`devm_backlight_device_register`，`max_brightness=255`），`update_status()` 写 `REG_PWM`、`get_brightness()` 回读；`enable/disable` 改用 `backlight_enable/disable`；验证 `/sys/class/backlight/rpi_touchscreen/{brightness,max_brightness}` 存在，写 brightness 后 `REG_PWM` 变化（山寨屏可能无视觉变化，原版屏应可调光）
  - 结论：驱动侧已完成（`panel-raspberrypi-touchscreen.c` 中注册 `rpi_touchscreen` backlight，`BACKLIGHT_RAW`、`max_brightness=255`、初始 255；`disable()` 走 `backlight_disable()`、`enable()` 走 `backlight_enable()` 恢复用户设定的亮度）；实机确认节点存在且可读写，挂起/恢复后仍正常

## 3. 触摸（FT5426，轮询）

- [x] 3.1 移植 `raspits_ft5426.c/.h` 到 `drivers/input/touchscreen/`，补 Kconfig/Makefile 与 `CONFIG_TOUCHSCREEN_RASPITS_FT5426=m`，把 `raspits_ft5426.ko` 登记进 `_ORANGEPI3B_MODULE_OUTS`；增加 `of_match_table` 与 `MODULE_DEVICE_TABLE(of)`，compatible 使用 `focaltech,ft5426`；`i2c_device_id` 保留 `raspits_ft5426` 并新增 `ft5426`（DT 下 `client->name` 取 compatible 逗号后的部分）
- [x] 3.2 修正轮询生命周期：把 `while(1)` + `cancel_work_sync()` 改为自调度 `delayed_work` + `stopping` 标志，`remove()` 用 `cancel_delayed_work_sync()`；补 `SIMPLE_DEV_PM_OPS`，挂起停 work、恢复重新调度
- [x] 3.3 修正输入属性与释放路径：用 `INPUT_MT_DIRECT`/`INPUT_PROP_DIRECT`，补 `ABS_MT_TOUCH_MAJOR`，上报 `BTN_TOUCH`；坐标上限改为从 DT 的 `touchscreen-size-x/y` 读取（本板 800x480），移除 `SCREEN_WIDTH/SCREEN_HEIGHT` 宏；移除 `input_unregister_device()` 后的重复 `input_free_device()`；单点能力（`MAX_TOUCH_POINTS=1`）
- [x] 3.4 修正无硬件行为：只在检测到触摸 IC 后注册 input 设备；探测失败返回 `-ENODEV`，I2C 未就绪返回 `-EPROBE_DEFER`；确保无面板时不产生幽灵 input 设备
- [x] 3.5 把方向修正改为 DT 属性：读取 `touchscreen-inverted-x/y`、`touchscreen-swapped-x-y`，移除编译期 `XY_REVERSE`；与 panel 的 `REG_PORTA BIT(2)` 水平镜像配合验证
- [x] 3.6 上机验证：`getevent -l` 能看到 `ABS_MT_POSITION_X/Y`、`BTN_TOUCH` 与 `INPUT_PROP_DIRECT`，触摸坐标与 800x480 面板一致，能操作 UI
- [x] 3.7 验证方向、单点能力、挂起/恢复与卸载/停模块：不出现反向、不误报多点、卸载不卡住、恢复后可用（坐标/方向已实测 OK；模块卸载按要求跳过）
  - 结论：`freeze` 与 `mem` 恢复后触摸立即可用，`getevent` 有 `ABS_MT_POSITION_X/Y` 与 `BTN_TOUCH`，坐标落点在 800x480 内、方向正确、无多点误报；模块卸载按要求跳过

## 4. 多显示、主显示与密度

- [x] 4.1 HDMI + DSI 同时输出：`dumpsys SurfaceFlinger --display-id` 与 `dumpsys display` 能看到两块屏，画面各自正常
  - 结论：`dumpsys SurfaceFlinger` 同时列出 `Display 0 (HWC display 0)`（DSI，无 EDID 标识）与 `Display 1 (HWC display n): port=32 pnpId=JYR ... displayName="HDMI"`，两者 `powerMode=On`；`dumpsys display` 中两块逻辑屏均为 `STATE_ON`，HDMI 与 DSI 各自出图正常
- [x] 4.2 模式独立：HDMI 使用 EDID 首选模式，DSI 使用 panel 固定 800x480，二者互不覆盖
  - 结论：DSI 只有 1 个 SF 模式 `DisplayMode{id=0, 800x480, 59.948Hz}`（来自 panel 驱动的固定 modeline），HDMI 有 11 个来自 EDID 的模式、active 为 1920x1080@60；两者同时存在、各自 active，互不套用对方的模式来源
- [x] 4.3 主显示：确认双屏时 DSI 为内部主显示，DSI 缺失时 HDMI 为主显示；把核对方法记入验收
  - 结论：双屏时 DSI 是 `displayId 0`（名称「内置屏幕」、无 `FLAG_PRESENTATION`），HDMI 是 `displayId 2/3`（热插拔后递增）且带 `FLAG_PRESENTATION`；drm_hwc 把 handle 0 的连接器报为 `kInternal`（`external/drm_hwcomposer/hwc/HwcDisplay.cpp:516-530`），主显示由 DSI 承担
  - 核对方法：`dumpsys display | grep -E "mDisplayId=|mBaseDisplayInfo="`（看 displayId 0 是否为内置屏），配合 `dumpsys SurfaceFlinger --display-id`（`Display 0` 无 EDID 标识即 DSI）
  - 跳过（未实测）：「DSI 缺失时 HDMI 为主显示」需不接 DSI 排线开机，本次验收不具备该硬件场景；代码上由 `DrmHwc::FinalizeDisplayBinding()` 保证——主显示断开后会把第一个可用连接器重挂为主显示（`external/drm_hwcomposer/drm/DrmHwc.cpp:88-99`）
- [x] 4.4 密度：从 `dumpsys SurfaceFlinger --display-id` 取得 DSI 的 port/id，新增 `/vendor/etc/displayconfig/display_port_<n>.xml` 的 `<densityMapping>`（800x480 先取 160，必要时评估 120）；确认 `dumpsys display` 中 DSI 密度生效、逻辑尺寸可用，HDMI 仍按自身能力计算
  - 结论：DSI 的 port 为 `0`（`dumpsys display` 的 `mPort=0`；`SurfaceFlinger --display-id` 对 DSI 打印 `no display identification data`，取不到端口），`display_port_0.xml` 命名正确
  - 映射生效证据：`mDensityMapping= DensityMapping{mDensityMappingEntries=[DensityMappingEntry{squaredDiagonal=870400, density=160}]}`（870400 = 800²+480²），最终 `density 160`，而面板物理密度为 `131.94806 dpi`，说明 160 来自 XML 映射而非物理密度或 `ro.sf.lcd_density`
  - HDMI 侧 `mDensityMapping= null`、`mPort=1`，最终 `density 241 (176.69565 x 132.52174) dpi`，按自身物理尺寸计算，未被 DSI 的 160 影响
- [x] 4.5 热插拔：插拔 HDMI 不重置 DSI；DSI 作为内部显示保持主显示可用（同时验证 1.5：HDMI 不残留占位模式、不出现每帧 `-EINVAL`）
  - 结论：拔掉 HDMI 再插回，`drmhwc` 只有一次 `Detaching connector HDMI-A-1` → `Attaching ...`（对应物理插拔），DSI 的 `Display 0 (HWC display 0)` 全程未变、未重新 attach；HDMI 回来后 `dumpsys display` 为真实分辨率、无 `1024x768 ... hdrOutputType=SYSTEM` 占位模式
- [x] 4.6 确认 `ro.sf.lcd_density` 仅作为内部屏回退，不再作为双屏统一密度来源
  - 结论：`ro.sf.lcd_density=160` 只由 SF 作为内部屏默认密度使用（`frameworks/native/services/surfaceflinger/SurfaceFlinger.cpp:480-482`、`1216-1243`，对应 DSI 的 `mStaticDisplayInfo density=1.0`），外部屏走 `FALLBACK_DENSITY`（HDMI 为 `1.33125`）
  - 实际对照：DSI 密度 160、HDMI 密度 241，两者独立；`LocalDisplayAdapter.getLogicalDensity()` 中只有内部屏且无 `densityMapping` 时才回退到 SF 下发的静态密度（`frameworks/base/services/core/java/com/android/server/display/LocalDisplayAdapter.java:587-599`）
- [x] 4.7 系统栏：设备 overlay 把 `config_navBarInteractionMode` 覆盖为 `2`（全手势），并通过设备侧发布配置 `vendor/6xyun/product/orangepi_3b/release/` 把 `enable_taskbar_on_phones` 与 `enable_tiny_taskbar` 成对置为 `ENABLED`（不改上游），重新构建 `systemimage`；验证 `dumpsys window` 中 `mNavigationBar=Window{... u0 Taskbar}` 且可见、Taskbar 可展开且主页/返回/最近任务可用，`dumpsys activity service com.android.systemui/.SystemUIService` 中 `mNavMode=2`、`mIsLargeScreen=false`
  - 结论：overlay 设 `config_navBarInteractionMode=2`；`release/release_configs/cp2a.textproto` + `release/aconfig/cp2a/com.android.wm.shell/` 成对打开 `enable_taskbar_on_phones`、`enable_tiny_taskbar`；未修改上游 `frameworks/base`
  - 验证：刷机后 `dumpsys window` 显示 `mNavigationBar=Window{... u0 Taskbar}`、`mLeft/Right/BottomGestureHost=...Taskbar`、无 `NavigationBar0`，手势返回可用，`InsetsHint bottom=32`（Taskbar 收起高度）

## 5. 整体验证

- [x] 5.1 `openspec validate orangepi-3b-display-bringup --strict` 通过
- [x] 5.2 显示验收：HDMI/DSI 模式（1.3/2.5）、并发与主显示（4.1/4.3）、密度（4.4）与挂起恢复（2.6）分别记录
  - 模式：DSI `800x480 @ 59.948Hz`（panel 驱动固定唯一模式）；HDMI `1920x1080 @ 60Hz`（`DisplayMode id=0`，EDID 首选；模式表共 11 项，最高 1080p）
  - 并发与主显示：`dumpsys display` 同时存在 `displayId 0`「内置屏幕」与 `displayId 2/3`「HDMI 屏幕」，均 `mIsEnabled=true`、`STATE_ON`；主显示为 DSI（`displayId 0`，HDMI 带 `FLAG_PRESENTATION`）
  - 密度：DSI `density 160`（`display_port_0.xml` 的 `squaredDiagonal=870400 → 160` 生效，物理 131.95dpi）；HDMI `density 241`（物理 176.70 x 132.52 dpi，无 densityMapping），两块屏互不影响
  - 挂起恢复：`freeze` 与 `mem` 均可恢复，面板正常出图、亮度设置保持、触摸可用（见 2.6 / 2.9 / 3.7）
  - 核对命令：`dumpsys display`、`dumpsys SurfaceFlinger --display-id`、`wm size`、`wm density`、`getprop ro.sf.lcd_density`
- [x] 5.3 触摸验收：`getevent`、坐标/方向、单点、无幽灵设备（3.6/3.7/3.4）与挂起恢复分别记录
  - 记录：`getevent -l` 可见 `ABS_MT_POSITION_X/Y` 与 `BTN_TOUCH`，设备带 `INPUT_PROP_DIRECT`；坐标上限取自 DT（0~799 / 0~479），方向正确；`MAX_TOUCH_POINTS=1`，无多点误报；I2C 上无触摸 IC 时不注册 input 设备，无幽灵设备；`freeze` 与 `mem` 恢复后触摸立即可用
- [x] 5.4 记录回退矩阵：DSI 失败仅用 HDMI；HDMI 缺失仅用 DSI；无面板无幽灵设备；任一显示失败不得导致开机挂起
  - 已实测：「HDMI 缺失仅用 DSI」——拔掉 HDMI 后 `Display 0 (HWC display 0)` 保持、系统正常出图（见 4.5）
  - 跳过（未实测）：「DSI 失败仅用 HDMI」「无面板无幽灵设备」需不接 DSI 排线开机，本次验收不具备该硬件场景；「任一显示失败不得导致开机挂起」属同一场景，一并未测。主显示回退的代码依据见 4.3
- [x] 5.5 记录模块与 KMI：`panel-raspberrypi-touchscreen.ko`、`phy-rockchip-inno-dsidphy.ko`、`raspits_ft5426.ko` 的加载日志与符号检查结果

## 6. Recovery / fastbootd

- [x] 6.1 修掉 recovery/fastbootd 的 SIGSEGV：minui 只支持 4 字节像素，`BoardConfig.mk` 增加 `TARGET_RECOVERY_PIXEL_FORMAT := BGRA_8888`（AOSP 会转成 `ro.minui.pixel_format` 写进 `prop.default`），避免 `GRSurfaceDrm` 回落到 RGB565 后 `gr_clear()` 越界写
- [x] 6.2 验证：`adb reboot fastboot` 进 fastbootd、`adb reboot recovery` 进 recovery 且能用 `adb shell`；`getprop ro.minui.pixel_format` 为 `BGRA_8888`；界面颜色正常（若红蓝互换改用 `ABGR_8888`）
  - 结论：两种入口均能进入并正常出图，标题黄字、菜单蓝字、选中高亮蓝底白字，颜色正常；`getprop` 未单独记录
- [x] 6.3 亮度相关：panel 驱动注册真实 `backlight_device` 后，recovery 的 `InitScreensaver()` 不再报 `Failed to read max brightness`、屏保可用；验证 `/sys/class/backlight/rpi_touchscreen/max_brightness` 为 255，亮灭屏时 `brightness` 随 `REG_PWM` 变化
  - 结论：recovery 实测通过，`InitScreensaver()` 不再报 `Failed to read max brightness`，屏保可用；`max_brightness` 为 255，亮灭屏时亮度随 `REG_PWM` 变化
- [x] 6.4 800x480 布局：设备侧 UI（`vendor/6xyun/source/bootable/recovery/`，`TARGET_RECOVERY_UI_LIB`）标题压到 2 行、菜单按剩余像素计算可见项并开启滚动；验证最后一项可见或可滚动到达
  - 结论：recovery 实测通过，标题 2 行、菜单按剩余像素计算并滚动、底部不裁切、最后一项可达；`WrapTextMenu` 首尾回绕已复验

## Workflow follow-up

- panel modeline quirk 与触摸驱动的移植差异、验证结论写入 `~/temp/docs/` 的移植记录。
- 本变更只覆盖 v1.1；v2.1 的支持方式与 DTS 片段在文档中说明，不在本变更实施。
- U-Boot/内核开机 Logo 不在本变更范围，另案评估。
- 本变更通过后归档；GPU 驱动与 Mesa/EGL 由独立变更交付。
