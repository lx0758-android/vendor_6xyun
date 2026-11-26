# Design

## Context

见 proposal.md - Why。当前可核实的状态：

- HDMI：`&hdmi` 已 `okay`，VOP2 的 VP0 映射到 HDMI（`rk3566-orangepi-3b.dtsi:195-209`、`:718-722`）；`wm size` 为 1024x768，需要先确认显示器原生模式。
- DSI：SoC 的 `dsi0`/`dsi1` 节点存在但默认 `status = "disabled"`（`rk356x-base.dtsi:773`、`:801`）；`dsi_dphy1` 在 `:1794`；`i2c1` 在 `:1243-1254`，其 pinctrl 已默认指向 `i2c1_xfer`（GPIO0_B3/B4）。板级 DTS 没有 DSI、panel、触摸、背光节点，`CONFIG_PHY_ROCKCHIP_INNO_DSIDPHY` 与面板驱动都没有启用。
- 板级接口：DSI 座为 `LCD1`（30-pin FPC），只引出 DSI1 的 D0/D1/CLK 三对差分、`I2C1_SCL_M0/SDA_M0`、`VCC_3V3` 与 GND。原理图确认**没有触摸中断网络**（无 `TP_INT`/`TOUCH_INT`/`CTP_INT`），触摸只能轮询。同一 I2C1 还连到摄像头座 `CAM1`，两者共用总线，不是与 40-pin 冲突。
- 面板：目标为 Raspberry Pi 7 寸触摸屏，800x480，DSI1（1 lane，RGB888），I2C1 上 attiny `panel@0x45` 与触摸 FT5426 `@0x38`；背光由 attiny 通过 I2C 控制，板级只提供 3V3 与 DSI 信号。
- AOSP 6.18 已有 `panel-raspberrypi-touchscreen.c`，其 modeline 是 Raspberry Pi 固件值：`htotal = 800 + 1 + 2 + 46`（849）、`vtotal = 510`、`clock = 25979400 / 1000`，即精确 60Hz；该值在本板的克隆面板上会造成横移与颜色通道错位，需要改为短水平消隐（804）。
- 触摸：AOSP 6.18 树内 `edt-ft5x06.c` 已支持 `focaltech,ft5426`（`:1525`），自带 `INPUT_MT_DIRECT`（`:1327`）与 PM ops（`:1472`），但驱动要求有效 IRQ；本板没有引出 INT，因此不能直接使用，需轮询驱动。
- 多显示：`drm_hwcomposer` 的 `DrmConnector::IsInternal()` 已把 DSI 当内部显示，`DrmHwc` 维护多显示映射并处理热插拔；DSI 与 HDMI 可以同时存在。
- 设备树交付：AOSP 侧 boot.img 打包的是**多个 base DTB**（`vendor/6xyun/product/orangepi_3b/BoardConfig.mk:86-92`），U-Boot 按板版本选择 `adtb_idx=0/1`（`u-boot/boot/image-fdt.c:590`、`u-boot/board/xunlong/orangepi-3b-rk3566/orangepi-3b-rk3566.c:13-14,63-64`），当前启动链不使用设备树 overlay。因此显示节点必须写进 base DTS。

约束：

- 内核是 6.18.32 + AOSP 补丁的 mixed build，板级只能加模块，bool 选项要动 `gki_defconfig`；
- 不引入厂商闭源显示栈；
- 所有能力必须有可回退路径；
- 只覆盖 v1.1 板，v2.1 不改 DTS。

## Goals / Non-Goals

**Goals:**

- DSI 面板正常点亮，800x480，无黑屏；
- 触摸在 Android 上可被 Input 识别，单点、坐标与面板方向一致；
- HDMI 与 DSI 可同时输出，各自使用正确的模式，DSI 作为内部显示优先作为主显示；
- 密度按 per-display 配置可用，不出现 UI 不可用；
- 任一显示失败时另一块仍可用，开机不挂起；无面板时不产生幽灵显示/输入设备。

**Non-Goals:**

- 不做 U-Boot 或内核开机 Logo；
- 不做 GPU 驱动与 Mesa/EGL（已由独立变更交付）；
- 不做 10bit、高刷、自适应同步；
- 不做 DSI 转 eDP/LVDS 桥接；
- 不引入新的显示 HAL；
- 不做多点触摸；
- 不做 v2.1 的 DTS 适配。

## Decisions

### D1：DSI1 + VP1，HDMI 保持 VP0

- 面板接 DSI1（`rk356x-base.dtsi:801`），使用 `dsi_dphy1`（`:1794`）；VOP2 用 VP1 驱动 DSI1（`ROCKCHIP_VOP2_EP_MIPI1`）；
- HDMI 继续使用 VP0，二者可同时输出；
- 显示节点直接写入 `rk3566-orangepi-3b-v1.1.dts`，只影响 v1.1；v2.1 的 DTB 保持不动，U-Boot 的 `adtb_idx` 映射也不需要改；
- 板级 DTS 直接使能 `&dsi1`、`&dsi_dphy1`、`&vp1`，不依赖 U-Boot overlay；
- 若后续发现 VP1/VP0 并发受带宽或 plane 限制，再评估降低 HDMI 分辨率或改用 VP2，但必须保留可回退配置。

### D2：把 htotal 改为 804（短水平消隐）

- 主线的 modeline 是 Raspberry Pi 固件值：`htotal = 800 + 1 + 2 + 46`（849）、`vtotal = 510`、`clock = 25979400 / 1000`，即精确 60Hz。但本板的克隆面板在这个值下**画面横移且颜色通道错位（整体发紫）**，实测在 U-Boot 与内核两个阶段都复现；
- 改为 `htotal = 800 + 1 + 2 + 1`（804）、`clock` 不变后，横向对齐、颜色正常；因此这是该面板必需的本地差异，不是"可选优化"；
- 再把 `vtotal` 从 510 拉到 `480 + 7 + 2 + 50`（539），把刷新率从 63.36Hz 拉回标准 59.94 档：`25,979,400 / (804 × 539) = 59.95Hz`，实测 `peakRefreshRate=59.948406`；只加垂直消隐，不影响横向与颜色（实测底部重复行数不变）；
- 代价：水平消隐只剩 12 个 lane byte clock，低于 DW DSI 主控每分量 10 个（HSA + HBP 共 20）的下限，表现为每帧开头 2~4 行在屏幕底部重复出现（见 Risks）；
- 桥（TC358762 克隆）由 ATtiny 固件配置，**不接受主机写入的时序**（VSDELAY 0~4095 无差异，寄存器回读仅低字节可信），无法从桥侧补偿；像素时钟也必须保持 25,979,400 Hz（换成 25MHz 同样横移并串色）；
- U-Boot 面板驱动必须使用同一个 804；两边不一致时桥的残留状态会带进内核，导致两个阶段一起异常。

### D3：面板、DSI PHY 与触摸以模块交付，并补 KMI 符号

- 板级 fragment 增加 `CONFIG_DRM_PANEL_RASPBERRYPI_TOUCHSCREEN=m`、`CONFIG_PHY_ROCKCHIP_INNO_DSIDPHY=m`、`CONFIG_TOUCHSCREEN_RASPITS_FT5426=m`；
- `rockchipdrm.ko` 已经包含 VOP2、DW-HDMI 与 DW-DSI host（`drivers/gpu/drm/rockchip/Makefile:9-22`），无需新增 bool；`CONFIG_DRM_MIPI_DSI` 已在 GKI vmlinux 内建；
- 把 `panel-raspberrypi-touchscreen.ko`、`phy-rockchip-inno-dsidphy.ko`、`raspits_ft5426.ko` 写入 `_ORANGEPI3B_MODULE_OUTS`；
- 面板模块会用到 `drm_panel_add/remove`、`__devm_drm_panel_alloc`、`of_find_mipi_dsi_host_by_node`、`mipi_dsi_device_register_full/unregister`、`mipi_dsi_attach/detach` 等符号；当前 `gki/aarch64/symbols/6xyun` 未全部登记，构建/加载报缺符号时用 `vendor/6xyun/product/common/tools/update_kmi_symbols.py` 从日志提取并补齐，再重新构建；
- `CONFIG_INPUT_TOUCHSCREEN`、`CONFIG_INPUT_EVDEV` 已在 GKI 内建，不需要改 `gki_defconfig`。

### D4：FT5426 触摸驱动按轮询交付并修正已知缺陷

原理图确认 DSI 座没有 INT 网络，触摸只能轮询。移植 `raspits_ft5426.c/.h` 到 `drivers/input/touchscreen/`，补 Kconfig/Makefile，并在移植时修正：

- **退出条件**：原实现用 `while(1)` + `cancel_work_sync()`，卸载/停模块会永久等待。改为自调度 `delayed_work` + `stopping` 标志，`remove()` 里 `cancel_delayed_work_sync()`；
- **挂起恢复**：补 `SIMPLE_DEV_PM_OPS`，suspend 时停 work 并置标志，resume 时重新调度；避免系统挂起后继续访问已 suspend 的 I2C；
- **输入属性**：`input_mt_init_slots(..., INPUT_MT_DIRECT)` 或显式 `__set_bit(INPUT_PROP_DIRECT, propbit)`；补 `input_set_abs_params(ABS_MT_TOUCH_MAJOR)`；显式或通过 `input_mt_report_pointer_emulation()` 上报 `BTN_TOUCH`；坐标范围来自 DT 的 `touchscreen-size-x/y`（本板 800x480），不在驱动里写死 `SCREEN_WIDTH/SCREEN_HEIGHT`；
- **释放路径**：移除 `input_unregister_device()` 之后的 `input_free_device()`，或改用 `devm_input_allocate_device()`；
- **能力声明**：本期 `MAX_TOUCH_POINTS = 1`，只声明单点，不虚报多点；树内 `edt-ft5x06` 支持 10 点，但需要 IRQ，不在本期路径；
- **无硬件行为**：只有检测到触摸 IC 后才注册 input 设备；IC 探测失败时返回 `-ENODEV`，不留下幽灵触摸屏；如果 I2C 控制器尚未就绪，返回 `-EPROBE_DEFER`；
- **方向可配置**：不再用编译期 `XY_REVERSE` 写死 180°，改为读取 DT 的 `touchscreen-inverted-x/y`、`touchscreen-swapped-x-y`。面板驱动在 `enable()` 里写 `REG_PORTA BIT(2)`（水平镜像，`panel-raspberrypi-touchscreen.c:312`），触摸方向必须与之配合验证；
- **DT 匹配**：增加 `of_match_table` 与 `MODULE_DEVICE_TABLE(of)`，compatible 使用 `focaltech,ft5426`；`i2c_device_id` 同时保留 `raspits_ft5426` 并新增 `ft5426`（DT 下 `client->name` 会取 compatible 逗号后的 `ft5426`）。这样以后若飞线接 INT，可直接切到树内 `edt-ft5x06`，DT 不用改；
- **轮询节奏**：约 60Hz（17ms）自调度，不使用忙循环；CPU 占用在可接受范围内，验收时记录。

### D5：板级设备树只落 v1.1

- 修改 `arch/arm64/boot/dts/rockchip/rk3566-orangepi-3b-v1.1.dts`，不改共享的 `rk3566-orangepi-3b.dtsi`，也不改 v2.1；
- `&i2c1`：`status = "okay"`，新增 `panel@45`（`raspberrypi,7inch-touchscreen-panel`）与 `touch@38`（`focaltech,ft5426`）；`i2c1` 的 pinctrl 已在 base dtsi 中；
- `&dsi1`：`status = "okay"`；`dsi1_in` 接 `vp1_out_dsi1`，`dsi1_out` 接 panel 的 endpoint；
- `&dsi_dphy1`：`status = "okay"`；
- `&vp1`：新增 `vp1_out_dsi1` endpoint，`reg = <ROCKCHIP_VOP2_EP_MIPI1>`；
- 用 base DTS 的 label 写法（`&dsi1_in`、`&dsi1_out`、`&vp1`），不要重定义 `vop_out` 整个节点；`vop2.h` 的宏由 dtsi 间接包含，不重复 include；
- 背光由 panel 驱动通过 I2C 控制，不新增 `pwm-backlight` 节点（panel 驱动注册标准 `backlight_device`，见 D14）；电源沿用板级 3V3，不新增 regulator；
- `&vop` 的 `DCLK_VOP1` 父时钟已在板级 dtsi 中设为 `PLL_VPLL`（`rk3566-orangepi-3b.dtsi:709-710`），不需要再改；
- I2C1 与 `CAM1` 共用：摄像头与屏同时接时注意地址与总线负载，0x38/0x45 不能与摄像头地址冲突。

### D6：显示模式、主显示、多显示与密度

- HDMI 有 EDID 时使用首选模式；无 EDID 时使用安全默认模式，并保留 `status`/`modes`/`edid` 诊断；
- DSI 没有 EDID，模式来自 panel 驱动；**不得**因为"读不到 EDID"而回退到通用默认模式；
- HDMI 与 DSI 并发时各自维护模式与合成，热插拔 HDMI 不应重置 DSI；
- 主显示：DSI 是内部显示，优先作为主显示；DSI 不存在或探测失败时，HDMI 作为主显示。该行为必须在 `dumpsys SurfaceFlinger --display-id` / `dumpsys display` 中可核对；
- 密度：
  - Android 的内部显示默认取 `ro.sf.lcd_density`（`SurfaceFlinger.cpp:1237-1245`），不会自动按面板物理尺寸算；当前 240 对 7 寸 800x480 过大；
  - 用 `/vendor/etc/displayconfig/display_port_<port>.xml`（或 `display_id_<id>.xml`）里的 `<densityMapping>` 按对角线匹配设置密度（`DisplayDeviceConfig.java:1113-1137`、`DensityMapping.java:54-77`）；`default.xml` 是所有显示的默认值，不是 per-display；
  - 800x480 建议 `density=160`；若 UI 过大再评估 120。最终值以实机可用为准；
  - HDMI 是外部显示，密度由系统按 xdpi/ydpi 计算（`LogicalDisplay.java:587-589`），不受 `ro.sf.lcd_density` 影响；
  - `ro.sf.lcd_density` 保留为内部屏回退值；per-display 配置存在时以配置为准。

### D7：显示与触摸失败可回退

- DSI 面板/PHY 探测失败时，HDMI 仍可完成开机与显示；
- HDMI 未接时，DSI 仍可作为主显示；
- 无面板/无触摸时，模块可以加载但不得 probe 成设备；不得出现幽灵 DSI connector 或幽灵 input 设备；
- 任一显示初始化失败不得导致 init/SurfaceFlinger 挂起，错误必须可在 `dmesg` 与 DRM sysfs 中定位；
- v2.1 未启用 i2c1/dsi1，面板与触摸模块不会 probe，HDMI 行为不变。

### D8：gralloc 不得持有 DRM master（否则 HWC 无法 modeset）

- 现象：DSI 已是 `connected` + `800x480`，但 `drmhwc` 打印 `DRM/KMS master access required` 后进入 headless 假显示（1024x768），所有 CRTC 保持 `enable=0`，屏幕黑；
- 根因：内核在第一个打开 card 节点的进程上隐式成为 master（`drm_auth.c` 的 `drm_master_open()` → `drm_new_set_master()`）。`cros_gralloc_driver.cc` 的 `init_try_nodes()` 先试 render 节点，失败后退到 card 节点；本机 `renderD128` 是 panfrost，minigbm 无对应 backend，于是退到 `card1`（rockchip dumb backend）并永久持有 master；HWC 的 `drmSetMaster()` 因 `dev->master` 非空返回 `-EBUSY`（`DrmDevice.cpp:116-119`）；
- dumb buffer 相关 ioctl 都带 `DRM_RENDER_ALLOW`（`drm_ioctl.c:707-709`），gralloc 不需要 master；
- 处理：按同仓库 `minigbm_helpers.c:330-337` 已有的做法，在 `cros_gralloc_driver.cc` 打开 card 节点后调 `drmIsMaster()`/`drmDropMaster()`；上游改动以 `vendor/6xyun/source/patches/aosp/external/minigbm/0001-cros-gralloc-drop-drm-master.patch` 管理，由 `vendor/6xyun/.hook/patches.py` 幂等应用；
- 验证：`/sys/kernel/debug/dri/1/clients` 中 gralloc 进程不再是 master，`drmhwc` 出现 `Attaching pipeline 'DSI-1' ... (Primary)`，对应 CRTC `enable=1`。

### D9：硬件编码在 800x480 下的 plane size 不一致

- 现象：DSI 点亮后 `scrcpy` / `screenrecord` 都用 `c2.v4l2.avc.encoder` 失败，`VIDIOC_QBUF` 返回 `EINVAL`；
- 证据：驱动 `S_FMT` 协商 `fourcc=AR24 800x480 bpl=3328 sizeimage=1597440`，而 `v4l2_codec2` 提交的 plane length 是 `3200*480=1536000`；videobuf2 在 `__prepare_dmabuf()` 里用 `plane->length < min_length` 直接返回 `-EINVAL`（`videobuf2-core.c:1413-1419`），发生在驱动的 `buf_prepare` 之前；
- 根因：minigbm 的 dumb buffer 分配把宽度按 64 像素对齐（`drv_helpers.c` 的 `MESA_LLVMPIPE_TILE_SIZE`），800 不是 64 的倍数，真实 pitch 为 `ALIGN(800,64)*4=3328`；`v4l2_codec2` 的单平面路径用 `allocationSize()` 假设紧凑 stride。1024/1920 等 64 对齐宽度不会暴露，因此此前在 1024x768 的 headless 显示下正常；
- 处理：`v4l2_codec2` 单平面路径改用 S_FMT 协商出的 `sizeimage`（`mInputLayout->mPlanes[0].mSize`）与紧凑大小中的较大值作为 plane size，`bytesused` 保持实际数据长度；上游改动以 `vendor/6xyun/source/patches/aosp/external/v4l2_codec2/0003-v4l2-encoder-plane-size.patch` 管理；
- 该问题与 DRM master 无关：PRIME 导出/导入和 dumb buffer 的 ioctl 都只要求 `DRM_RENDER_ALLOW`（`drm_ioctl.c:679-680,707-709`）。

### D10：HPD 抖动时不得向客户端暴露"无法出图"的 HDMI 显示

- 现象：HDMI 已识别（EDID 与模式齐全），但接上后要么一直无信号，要么偶发"突然有输出"；`dumpsys SurfaceFlinger` 里 HDMI 屏的 `activeMode` 变成 `1024x768@60 hdrOutputType=SYSTEM`；
- 证据：`DisplayDeviceRepository` 每 1~2 秒输出一次 `Display device added/removed`，`PHY irq` 里 `PHY_STAT0` 的 HPD 位反复跳变；`drmhwc` 每帧打印 `AtomicSetState: Invalid display frame or source crop`、`Composite failed for pipeline HDMI-A-1`、`Failed to commit pset ret=-22`；
- 根因（两层）：① `ResourceManager::UpdateFrontendDisplays()` 已经 probe 过连接器，`HwcDisplayConfigs::Init()` 又 probe 一次，热插拔在两次 probe 之间抖动时第二次拿到 0 个模式，`Init()` 失败后 `hwc_configs` 里只剩 `GenFakeMode(0,0)` 生成的 1024x768 占位模式；② `HwcDisplay::SetPipeline()` 在 `Init()` 失败后仍向客户端上报 `kConnected`，SurfaceFlinger 于是拿到一块只有占位模式的屏。该显示从未成功提交过 `display_mode`，`DrmAtomicStateManager::whole_display_rect_` 为空，client target 层每帧被判 `-EINVAL`，永远不出图；
- 处理：`HwcDisplayConfigs::Init()` 改为复用已 probe 的模式、仅在为空时才重新 probe；`HwcDisplay::SetPipeline()` 在 `Init()` 失败时清理管线并上报 `kDisconnected`（主显示除外）；`DrmHwc::BindDisplay()` 与 `ResourceManager::UpdateFrontendDisplays()` 在失败时保持连接器未绑定，等下一次热插拔重试；上游改动以 `vendor/6xyun/source/patches/aosp/external/drm_hwcomposer/0001-drmhwc-drop-unusable-displays.patch` 管理；
- 验证：反复插拔 HDMI、给显示器断电再上电，HDMI 屏在 `dumpsys SurfaceFlinger` 中要么是真实 EDID 模式，要么干脆不出现；不应再出现 1024x768/SYSTEM 占位模式与 `Invalid display frame or source crop`；
- 兜底策略：若压测后 HPD 抖动依旧频繁（几百毫秒级的反复跳变），下一步再给内核侧 `dw-hdmi` 的 HPD 加去抖，当前先由 HWC 侧兜底，避免一次改动同时动内核与 HWC。

- 兜底策略：若压测后 HPD 抖动依旧频繁（几百毫秒级的反复跳变），下一步再给内核侧 `dw-hdmi` 的 HPD 加去抖，当前先由 HWC 侧兜底，避免一次改动同时动内核与 HWC。

### D11：小屏触屏设备使用「全手势 + Tiny Taskbar」替代三键导航栏

- 需求：本机只有触摸输入、没有物理按键，必须常驻屏幕内系统栏；
- 事实链（为什么三键模式下一个栏都没有）：
  - `config_showNavigationBar` 已用静态 RRO 覆盖为 `true`（`vendor/6xyun/product/orangepi_3b/overlay/frameworks/base/core/res/res/values/config.xml`），`cmd overlay lookup` 也返回 `true`，但屏上无栏；
  - `NavigationBarControllerImpl.supportsTaskbar()`（`frameworks/base/packages/SystemUI/src/com/android/systemui/navigationbar/NavigationBarControllerImpl.java`）为 `mIsLargeScreen || !mIsPhone || enableTaskbarOnPhones()`；本机 800x480/160dpi（`smallestScreenWidthDp=480`）不是大屏、不是折叠屏，唯一成立的分支是 aconfig flag `com.android.wm.shell.enable_taskbar_on_phones`（cp2a 继承 `bp1a` 的 `ENABLED`），于是 SystemUI 移除导航栏、改初始化 `TaskbarDelegate`；
  - 而 Launcher 是否真正绘制 Taskbar 由 `DeviceProperties.kt` 的 `isTaskbarPresent = (isLargeScreen || (taskbarOrBubbleBarOnPhones && isGestureMode)) && isTaskbarDrawnInProcess` 决定；本机 `isLargeScreen=false`、`navigation_mode=0`（三键）、`enable_tiny_taskbar`/`enable_bubble_bar_on_phones` 均未开，于是 Launcher 不创建 Taskbar；
  - 结果：SystemUI 移除了导航栏并把位置让给 Taskbar，Taskbar 又没人绘制；
- 可选路线与取舍：

  | 路线 | 做法 | 代价 |
  | --- | --- | --- |
  | A 大屏 + Taskbar | 把 `smallestScreenWidthDp` 抬到 >600（800x480 需密度 ≤128，`WindowManagerProxy.java` 用严格大于 600） | 整个 UI 缩小 20%~25%，布局/网格/SystemUI 全部进入平板形态，回归面最大 |
  | B 全手势 + Tiny Taskbar（**采用**） | 打开 `enable_tiny_taskbar`，并把默认导航模式改为手势 | 没有三键，全部改为手势 + Taskbar；纯配置，可随时回退 |
  | C 三键 + 经典导航栏 | 关闭 `enable_taskbar_on_phones` | 放弃 Taskbar 的桌面式体验；"三键 + Taskbar"在 AOSP 中没有任何一侧会绘制，想同时要只能改 Launcher 判据 |

- 处理（**只在设备侧**，不改上游）：
  - 导航模式：设备 overlay 增加 `<integer name="config_navBarInteractionMode">2</integer>`（2 = 全手势）。SystemUI `NavigationModeController.getCurrentInteractionMode()` 与 Launcher `WindowManagerProxy.getNavigationMode()` 读的都是这个资源，一处覆盖两处同时生效；
  - aconfig 值集：利用 AOSP 支持的厂商发布配置扩展点，在 `vendor/6xyun/product/orangepi_3b/release/` 下与 AOSP 同名贡献 `release_configs/cp2a.textproto`，追加一个值集，把 `enable_taskbar_on_phones` 与 `enable_tiny_taskbar` 都显式置为 `ENABLED`；两者必须成对：只开前者是"D11 现象"，只开后者会同时出现手势条和 Taskbar；
  - 依据：`build/make/core/release_config.mk` 用 `device/*/*/release/release_config_map.textproto` 通配符加载；`release_configs.go` 的 `Finalize()` 按 map 顺序合并同名 release config 的贡献（`build/release` 在前，`device/` 在后），`release_config.go:283-291` 把值集按序去重拼进 `RELEASE_ACONFIG_VALUE_SETS`，aconfig 工具（`build/make/tools/aconfig/aconfig/src/commands.rs`）按 `--values` 顺序解析、同名 flag 后值覆盖前值；目录结构与自检命令见 `vendor/6xyun/product/orangepi_3b/release/README.md`；
  - 这两个 flag 都是编译期常量：改完需重新构建包含 SystemUI 与 Launcher 的分区（`systemimage`），仅重刷 `product` 不够；导航模式资源属于 framework-res，随 `systemimage` 重建；
- 回退到三键导航：把 overlay 的 `config_navBarInteractionMode` 改为 `0`，并把值集里的两个 flag 都改为 `DISABLED`（三键模式下 `enable_tiny_taskbar` 本身不参与判定，一并关掉是为了与 README 的切换表保持一致），仅重刷 `product` 不够，仍需重建 `systemimage`；
- 三种系统栏形态（手势 + Taskbar / 仅手势条 / 三键）的完整切换表与验证命令见 `vendor/6xyun/product/orangepi_3b/release/README.md` 的「系统栏形态切换」一节。

### D12：recovery 的 minui 只支持 4 字节像素，必须显式配 pixel_format

- 现象：加入 DSI 后 `adb reboot fastboot`（以及 `adb reboot recovery`）立刻 SIGSEGV，日志停在 `LoadWipeDataMenuText()` 之后，没有 `Starting recovery (pid ...)`，也没有 adb shell；
- 排除项：`Failed to read max brightness` 只是没有背光设备（面板只有 on/off，任务 2.9）导致屏保被禁用；`*_text` 位图加载失败是 AOSP 不再随包发布这些 PNG（`LoadWipeDataMenuText()` 明确忽略），`/res/images` 中确认有 91 张 `loop*.png`、`font.png` 与图标；`getline failed` 是日志子进程在父进程死后的收尾；
- 定位过程：recovery 的 minui 错误只写 `/tmp/recovery.log`、不进 kmsg，先临时加了 SIGSEGV handler 把 `pc`/`si_addr`/`/proc/self/maps` 打到 kmsg，再对**同一次构建**的 `librecovery_ui.so` 反汇编，命中 `gr_clear()` 里的 `str w10, [x0, x12, lsl #2]`；
- 根因：`gr_clear()`/`gr_blit()`/`gr_text()` 全按 `uint32_t` 逐像素写入，而 minui 只支持 4 字节像素（`gr_init()` 里 `if (pixel_bytes != 4)` 只打印警告不中止）。本机未设置 `ro.minui.pixel_format`，`GRSurfaceDrm::Create()` 回落到 `DRM_FORMAT_RGB565`（2 字节/像素），于是 `gr_clear()` 每行写 3200 字节而非 1600，整屏多写 768000 字节，越过 dumb buffer 的映射末尾后写入相邻只读页 → SIGSEGV。实测 `surface size=768000(0xBB800)`、`data=0x76eea09000`，崩溃地址 `0x76eeac5000` 正是 `data+size` 按页对齐后的下一页；
- 为什么加显示后才暴露：之前 recovery 只有 HDMI 一个连接器，HDMI 未接时 `gr_init()` 找不到可用显示并退到 `StubRecoveryUI`，根本不走 DRM 绘制；DSI 让 minui 真正建起 dumb buffer，才开始写像素；
- 处理：用 AOSP 预留的板级变量指定像素格式，`vendor/6xyun/product/orangepi_3b/BoardConfig.mk` 增加 `TARGET_RECOVERY_PIXEL_FORMAT := BGRA_8888`；`build/make/core/sysprop_config.mk` 会把它转成 `ro.minui.pixel_format` 写进 `ADDITIONAL_VENDOR_PROPERTIES`，随 `vendor/build.prop` 进入 `prop.default`。`BGRA` 与 `gr_color()` 的 `ARGB8888` 字节序一致且为 4 字节，不改上游；
- 验证：`adb reboot fastboot` 能进 fastbootd，`adb reboot recovery` 能进 recovery 并可用 `adb shell`；`getprop ro.minui.pixel_format` 为 `BGRA_8888`；若颜色异常（红蓝互换）则改用 `ABGR_8888`，崩溃与否则只取决于字节数。

### D13：800x480 下 recovery 菜单按可用高度绘制并支持滚动

- 现象：recovery 界面能正常显示，但屏幕底部的菜单项被裁掉（800x480 横屏）；
- 计算依据：minui 每个文本行 `char_height_ + 4 = 26px`；标题由 `ro.build.fingerprint` 按 `:` 拆成 3 段、加上 `Android Recovery` 共 4 行（104px）；主菜单 13 项 × 26px + 帮助 1 行 + 上下横线约 484px，超过 480px，`DrawItems()` 直接从 `y` 往下画，超出的条目不会被绘制；
- 处理：用 AOSP 预留的 `TARGET_RECOVERY_UI_LIB` 提供设备侧 UI（`vendor/6xyun/source/bootable/recovery/`）：`ScreenRecoveryUI(true)` 开启可滚动菜单、`SetTitle()` 只保留「Android Recovery」与版本行（省 52px）、重写 `CreateMenu()` 按真实剩余像素计算可见行数，超出部分交给菜单滚动并显示 `Current item: x/y`；
- 滚动带来的行为差异：`TextMenu::Select()` 只在**不可滚动**时才做首尾回绕，滚动模式下 `sel >= count` 会钳在最后一项，于是「在最后一项按“下”回到第一项」失效。设备侧 `WrapTextMenu` 在越界时先回绕到合法下标、再交给 `TextMenu::Select()`（让 `menu_start_` 继续跟随），两种行为都保留；不改 `bootable/recovery`；
- 验证：`adb reboot recovery` 后菜单最后一项（Power off）可见或可用音量键滚动到达，底部不再有被裁掉的条目；在最后一项按“下”能回到第一项；`adb reboot fastboot` 的 fastbootd 界面不受影响。

### D14：为面板注册标准 backlight 设备，真实写入 REG_PWM

- 事实：7 寸面板的背光由桥接板上的 ATtiny 控制，DSI 座只引出 I2C，亮度寄存器是 `REG_PWM`；手头的山寨面板会钳制/忽略 PWM（写 255 回读 `0x8b`，肉眼无亮度变化），但原版面板可能支持调光，所以驱动不应按“这块屏不能调”来写死；
- 处理：在 panel 驱动注册标准 `backlight_device`（`devm_backlight_device_register`，`max_brightness = 255`，初始 `brightness = 255`）：`update_status()` 把 `backlight_get_brightness()` 的结果写进 `REG_PWM`（blank 时写 0），`get_brightness()` 回读 `REG_PWM`；`enable()`/`disable()` 改用 `backlight_enable()`/`backlight_disable()`，亮灭屏语义与原来写 255/0 一致；注册放在控制器版本校验与上电时序之后，探测失败不留残余设备；
- 收益：Android 框架与 recovery 有标准 `brightness`/`max_brightness` 接口，`InitScreensaver()` 不再报 `Failed to read max brightness`；原版面板可直接调光，山寨面板只是“写了没效果”，驱动不做假数据；
- 代价：需要一个 KMI 符号 `devm_backlight_device_register`（`backlight_enable/disable/get_brightness` 都是内联，不额外占用符号）；Kconfig 用 `depends on BACKLIGHT_CLASS_DEVICE` 而不是 `select`——`DRM_WAVESHARE_BRIDGE` 依赖 `BACKLIGHT_CLASS_DEVICE` 又 `select DRM_PANEL_BRIDGE`/`DRM_PANEL`，从面板侧再 `select` 会构成 kconfig 递归依赖；`gki_defconfig` 里 `CONFIG_BACKLIGHT_CLASS_DEVICE=y`，不受影响；
- 验证：`/sys/class/backlight/rpi_touchscreen/{brightness,max_brightness}` 存在；写入不同 `brightness` 后回读 `REG_PWM` 随之变化；recovery 日志不再出现 `Failed to read max brightness`；
- 已知上游限制：`drm_hwcomposer` 的背光关联是“第一个可用设备配给所有显示”（`HwcDisplay.cpp` 里有 `TODO(seanpaul)`），有 HDMI 时两路显示都会拿到这块面板的背光控制器。当前只影响“调 HDMI 亮度会改到 DSI 面板”，不致命；先记录，不为此新增补丁。

## Risks / Trade-offs

- [htotal 必须用 804] → 固件的 849（60Hz）在本面板上横移并串色；换面板时重新核对，不把该值扩散到其他 panel。像素时钟必须保持 25,979,400 Hz。
- [底部 2~4 行重复是 804 的代价] → 消隐 12 lane byte clock 低于主控下限，每帧开头几行会在底部重复；实测与 vtotal（506/510）、vfp（7/8/9）无关，桥不可写，主机侧无法修正，作为已知限制记录。
- [U-Boot 与内核的 timing 不一致] → 桥由先配置的一方锁定，且不接受主机写入；两边必须同为 804，否则残留状态会带进内核，两个阶段一起横移/串色。
- [VP0 + VP1 并发受 VOP2 带宽/plane 限制] → 先验证 800x480 + 1080p 组合；不满足时降低 HDMI 分辨率/刷新率，保留单屏回退。
- [FT5426 轮询驱动占用 CPU、卸载可能卡住] → 改为 delayed_work + 退出标志 + PM 回调；验收时观察 CPU 与卸载/挂起。
- [I2C1 与 CAM1 共用] → 摄像头与屏同时接时确认地址不冲突、总线负载可接受；必要时记录限制。
- [触摸方向/坐标与面板不一致] → 面板有水平镜像，触摸方向用 DT 的 inverted/swapped 属性修正，`getevent -l` 与屏幕指针双重验证。
- [两块屏密度不同导致 UI 不可用] → DSI 用 per-display `densityMapping`，HDMI 由系统计算；无法配置时明确以 DSI 主显示为准并记录限制。
- [只改 v1.1 导致 v2.1 不支持该屏] → 明确写在验收与文档里；后续需要在 v2.1 DTS 追加同样节点。
- [HDMI HPD 硬件事后仍抖动] → HWC 侧已保证不暴露无法出图的显示；若抖动依旧频繁，再评估内核 `dw-hdmi` 的 HPD 去抖，并优先用原生 HDMI 显示器/电视排除转接器因素。
- [背光设备被配给所有显示] → `drm_hwcomposer` 目前把第一个背光设备关联给每个显示（上游 TODO）；多显示时调 HDMI 亮度会落到 DSI 面板。当前接受该限制，待上游按 connector 匹配后再收敛。
- [手机形态 Taskbar 依赖实验 flag 与手势模式] → `enable_tiny_taskbar` 是 aconfig 实验开关，`isTaskbarPresent` 还要求手势模式；设备侧用 overlay 固定 `config_navBarInteractionMode=2`、值集固定两个 flag 成对开启，纯配置可回退；`enable_bubble_bar` 在本 release 为 ENABLED 但 `enable_bubble_bar_on_phones` 未开，不影响 Taskbar 判定。

## Migration Plan

1. HDMI 基线：采集 EDID/模式，验证首选模式与热插拔；
2. DSI 面板：改 modeline、启用 PHY/panel 模块、补 KMI 符号、在 v1.1 DTS 加节点，验证 800x480 点亮；
3. 触摸：移植并修正 FT5426 轮询驱动，验证 `getevent`、单点、方向、挂起与卸载；
4. 多显示与密度：HDMI + DSI 并发、主显示、热插拔、per-display 密度；
5. 回退：DSI 失败仅用 HDMI；HDMI 缺失仅用 DSI；无面板无幽灵设备；不改 GPU 变更的实现。

## Open Questions

- 800x480 的最终密度取 160 还是 120，需要实机看 UI 比例后定。
- HDMI 与 DSI 并发时是否需要限制 HDMI 的分辨率或刷新率，需要实测 VP0+VP1 带宽/plane。
- FT5426 多点触摸是否值得后续做（硬件支持，本期单点）。
- v2.1 是否需要支持该屏；本期不做，后续按同一 DTS 片段追加。
