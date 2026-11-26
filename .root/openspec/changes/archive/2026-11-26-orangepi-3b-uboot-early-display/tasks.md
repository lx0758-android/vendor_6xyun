# Tasks

> 项目约定：Agent 不执行编译，也不操作设备。文中标注「用户验证」的步骤由用户
> 执行后把结果回填到对应产物或本文档；其余步骤的验证均为只读检查。

## 1. 上游补丁获取与 VOP2/HDMI backport

- [x] 1.1 从 Patchwork 取两组系列（见 `design.md` D1 的表格与命令），按项目"Agent 不提交代码"的约定用 `git apply` 落到工作区（不产生提交，提交由用户统一完成）：9 补丁系列只应用与本变更相关的 7 个（跳过 2/9 共享 dts、9/9 参考板配置），v6 只取 DSI 相关的 01-05、07（不重复应用其 VOP2/HDMI），验证：每个补丁 `git apply --3way` 通过或冲突已手工解决，`git status` 中的改动可归类为"上游补丁"与"本地适配"
- [x] 1.2 引入 `vop_rk3568.h`、`rk_vop2.c/.h`、`rk3568_vop.c`、`rk3568_hdmi.c`，并更新 `drivers/video/rockchip/Makefile`，验证：上述文件存在，Makefile 包含对应 obj 条目，`git diff --stat` 只涉及视频驱动
- [x] 1.3 应用 `clk_rk3568` 的 VPLL/`assigned-clocks` 与 `CLK_HDMI_REF` 修改，验证：diff 只涉及 VPLL 分频、`vpll_hz` 与 HDMI 参考时钟，未改动无关时钟
- [x] 1.4 在 `rk_vop2.c` 中实现可选属性 `rockchip,vp-priority` 的解析与端口排序，验证：属性缺省时遍历顺序与上游一致（代码审查 + 单测/日志可证），给定 `<1 0>` 时先尝试 VP1
- [x] 1.5 按上游讨论补齐 `CONFIG_DISPLAY`、`CONFIG_VIDEO_BRIDGE` 依赖，验证：`git grep` 确认 `display_in_use/display_read_timing/display_enable` 的引用都有对应配置依赖
- [x] 1.6 给出 Phase A 编译命令并交给用户，验证（用户验证）：`u-boot.bin` 与 `u-boot.itb` 构建成功，无链接错误

## 2. HDMI 使能与单路验证

- [x] 2.1 在 `configs/orangepi-3b-rk3566_defconfig` 增加视频与 HDMI 相关配置（先不加 DSI 项），验证：`vop2`/`hdmi` 相关符号齐全，且 `VIDEO_ROCKCHIP_MAX_XRES/YRES` 被显式写为 1920/1080
- [x] 2.2 在板级 overlay（`arch/arm/dts/rk3566-orangepi-3b-u-boot.dtsi`，v1.1/v2.1 共用）为 `&vop`、`&vop_mmu`、`&hdmi` 增加 `bootph-pre-ram`，验证：用户构建后 `dtc -I dtb -O dts build/arch/arm/dts/rk3566-orangepi-3b-v1.1.dtb` 中三个节点 `status = "okay"`
- [x] 2.3 验证 HDMI 早期显示，验证（用户验证）：HDMI 显示器在内核启动前出现引导画面，串口日志包含视频设备 probe 成功
- [x] 2.4 验证完整 Android 启动与内存布局，验证（用户验证）：系统正常启动；`bdinfo`/启动日志中的帧缓冲区间与 `include/configs/orangepi-3b-rk3566.h` 区段表无重叠
- [x] 2.5 把实测的帧缓冲地址、HDMI 实际模式与失败日志关键字回写 `design.md`，验证：`design.md` 的 Risks 与 Context 与实测一致
- [x] 2.6 在 `rk_vop2.c` 中对超过 `VIDEO_ROCKCHIP_MAX_*` 的 EDID 模式回退到 1024x768 安全模式，验证：回退逻辑在 `clk_set_rate()` 之前生效，日志同时给出原模式与上限
- [x] 2.7 把显示失败路径提升为 `dev_err`/`dev_warn`，成功路径与帧缓冲区间用 `dev_info`，并把 `CONFIG_LOGLEVEL` 设为 6，验证：串口可看到 `vpN: probing`、实际模式/时钟、`framebuffer 0x...` 与失败原因

## 3. DSI 面板驱动与背光

- [x] 3.1 新增 `drivers/video/panel-raspberrypi-touchscreen.c` 与对应 Kconfig/Makefile 条目，验证：Kconfig 符号存在，文件仅依赖 `PANEL`、`DM_I2C`、`VIDEO_MIPI_DSI`
- [x] 3.2 实现 `probe`：读取 I2C 0x45 的 `REG_ID`，仅接受 `0xde`/`0xc3`（`RPI_ID_V1/V2`），并填充 `mipi_dsi_panel_plat`（1 lane、RGB888、video+sync-pulse+LPM），验证：代码审查确认；未知 ID 返回 `-ENODEV`
- [x] 3.3 实现 `get_modes`，返回 800x480 固定模式，timing 与内核 `rpi_touchscreen_modes` 完全一致：`pixelclock 25,979,400 Hz`、`htotal 804`（hback 1）、`vtotal 539`（vback 50，59.95Hz）；验证：逐项比对内核 modeline，并确认未使用固件的 849（该值在此面板上横移并串色）
- [x] 3.4 实现 `enable_backlight`：先 `mipi_dsi_attach()`，再按内核顺序完成桥寄存器初始化，验证（用户验证）：背光点亮、画面正常
- [x] 3.5 实现 `set_backlight`：写 `REG_PWM` 并处理百分比到 0~255 的换算，验证：代码审查确认换算与钳位正确
- [x] 3.6 实现失败清理：面板缺失、ID 错误、桥初始化中断时复位桥并下电 D-PHY。面板层 `PWM=0/POWERON=0`+延时（断电复位桥）；桥驱动在 `attach()`/`set_bl()` 失败时 `generic_phy_power_off()`。验证：正常接面板回归 OK；拔线实测日志明确、无 PHY/FIFO 残留；HDMI 实际点亮待 4.2，桥中断下电以代码审查为准
- [x] 3.7 为 VOP2 增加 MIPI1(DSI1) 输出支持：`VOP_MODE_MIPI1` 使用 `BIT(20)` 使能与 mux bits 22:21，按端点 `reg` 区分 MIPI0/MIPI1，极性沿用共享字段，验证：代码审查与内核 `rockchip_vop2_reg.c` 的 `RK3568_SYS_DSP_INFACE_EN_MIPI1` 一致

## 4. DSI 板级配置与显示优先级

- [x] 4.1 在 v1.1 overlay 增加 `&i2c1`、`panel@45`、`&dsi1`、`&dsi_dphy1`、`&vp1` 与 `rockchip,vp-priority = <1 0>`，验证：v1.1 已随实机冷启动点亮内置屏（说明 DTB 节点生效）；v2.1 是否不含由 4.3 覆盖
- [x] 4.2 验证内置屏优先与 HDMI 回退（用户验证）：同时连接时只亮内置屏；拔掉 DSI 时 HDMI 点亮 —— 已确认
- [x] 4.3 （不适用）本变更仅面向 v1.1 内置 DSI，v2.1 板型不在本次验证范围（用户决定跳过）
- [x] 4.4 实测结果已回写 `design.md` 验证记录；v1.1 已验证，v2.1 不在本次范围

## 5. 早期反馈：logo 与控制台

- [x] 5.1 在 `orangepi-3b-rk3566.env` 显式给全三路：`stdin=serial`、`stdout/stderr=serial,vidconsole`；并在 defconfig 启用 `PRE_CONSOLE_BUFFER` 回放早期日志。注意：缺 `stdin` 会让 `console_init_r()` 把 stdin/stdout/stderr 的 iomux 结果整体判失败并退回 serial-only，连带丢掉已加入的 vidconsole。验证（用户验证）：冷启动日志、`Net`、提示符与回车回显均上屏，串口同时可用
- [x] 5.2 （不做）沿用默认 logo；用户决定不提供自定义位图
- [x] 5.3 在 `include/configs/orangepi-3b-rk3566.h` 补充"帧缓冲位于 DRAM 顶部"的区段说明与核算，验证：区段表包含帧缓冲条目，且与 2.4 的实测一致
- [x] 5.4 把 logo/控制台的实际表现回写 `design.md`：控制台根因、`stdin`/`PRE_CONSOLE_BUFFER`、早期日志/提示符/回显上屏均已记录在 Context 与“验证记录”

## 6. 内核交接与集成验证

- [x] 6.1 启用 `CONFIG_VIDEO_REMOVE` 并确认 VOP2 remove 路径生效（用户验证）：内核 DRM 探测成功，日志无 VOP IOMMU/平面相关错误 —— 已确认
- [x] 6.2 完整启动与冷启动重复验证（用户验证）：连续 3 次冷启动，引导画面、系统显示与 fastboot 能力均正常 —— 已确认
- [x] 6.3 验证交接过程（用户验证）：U-Boot 画面切换到系统显示时可以短暂黑屏，但无持续花屏或残留画面 —— 已确认
- [x] 6.4 验证 recovery 与 fastbootd 显示正常（系统阶段，确认未被引导阶段交接破坏）（用户验证）：`adb reboot recovery` 与 `adb reboot fastboot` 界面完整 —— 已确认
- [x] 6.5 回写规格与设计：最终行为、限制与回滚方式已更新到 `spec.md`（新增掉电冷启动/画面完整/控制台可交互场景）与 `design.md`（Context/Decisions/Risks/验证记录），`openspec validate orangepi-3b-uboot-early-display --strict` 通过

## 7. 实机问题修复与验证（用户已验证）

- [x] 7.1 DSI lane 比特率留余量：`dw_mipi_dsi_rockchip.c` 中 `fout = fout * 10 / 8`，修复内置屏全白（协议开销导致 DPI FIFO 欠载）
- [x] 7.2 DSI1 D-PHY 模拟供电：`vdda0v9_image` / `vcca1v8_image` 加 `regulator-boot-on`，修复掉电冷启动 D-PHY PLL 锁不上（此前仅热启动/HDMI 探测后正常）
- [x] 7.3 控制台上屏：见 5.1（`stdin=serial` 修复 + `PRE_CONSOLE_BUFFER`）

## Workflow follow-up

- 在本项目评审要求满足后归档本变更。
- 若自定义 logo 素材未就绪，可先归档"默认 logo"版本，后续以独立变更替换位图。