# Design

## Context

- 本设备的 U-Boot 是主线 `v2027.01-rc2` 加本地提交（含 Android 启动链、AVB 关闭、BL31/BL32 兼容、内存重排），不是 Rockchip 厂商 U-Boot。
- 该树**没有** RK3566/RK3568 的 VOP2 驱动；`drivers/video/rockchip/` 只有 RK3288/3328/3399 的 VOP。
- DSI 控制器驱动已存在且支持 `rockchip,rk3568-mipi-dsi`（`drivers/video/rockchip/dw_mipi_dsi_rockchip.c`，`UCLASS_VIDEO_BRIDGE`），DSI D-PHY 驱动也已存在。
- 7 寸面板只有内核驱动（`common/drivers/gpu/drm/panel/panel-raspberrypi-touchscreen.c`），U-Boot 侧没有对应面板/桥驱动；背光由面板板上的 ATtiny 经 I2C 0x45 的 `REG_PWM` 控制。
- 现有内存布局把 OP-TEE 保留区放在 DRAM 中部（`0x08400000..0x0A400000`），启动缓冲区在其上下；U-Boot 的帧缓冲由 `video_reserve()` 从 DRAM 顶部向下分配，这是本设计必须核算的约束。
- v1.1 板型设备树带 DSI 面板节点，v2.1 板型没有；U-Boot 已按 GPIO 自动识别板型并选择对应 DTB。
- 系统（内核）阶段的显示契约已由 `device/display-outputs` 描述，本次不改变它。
- 实测（v1.1）：本树 `CONFIG_SYS_CONSOLE_IS_IN_ENV=y`。`console_init_r()` 会把 stdin/stdout/stderr 三路的 iomux 结果求和，任一路为空/失败就整体退回 serial-only（`common/console.c`）；默认环境缺 `stdin` 时，即使 `stdout=serial,vidconsole` 已把视频控制台并入，也会被一并丢弃。恢复方式是三路显式给全（`stdin=serial`、`stdout/stderr=serial,vidconsole`），并启用 `PRE_CONSOLE_BUFFER` 把控制台就绪前的日志回放到屏幕。
- 实测（8 GiB 板型）：帧缓冲位于 `0xEF800000-0xEFFE9000`（8100 KiB，DRAM 顶部向下），与 TZDRAM/fastboot 区段无重叠；HDMI 采用显示器 EDID 首选模式 1280x800@71 MHz；`avdd-0v9`/`avdd-1v8` 两路 RK809 LDO 在 probe 时被显式使能。
- 实测（DSI 白屏）：tc358762 的寄存器写必须走 HS（`mipi_dsi_msg.flags = 0`，与内核 `mipi_dsi_generic_write()` 一致）。移植初期给写/读都加了 `MIPI_DSI_MSG_USE_LPM`，DSI 控制器对每次写都返回成功，但桥芯片没有收到配置，表现为背光已亮、VOP 侧 `dsp_en=0x00300000`/`dsp_ctrl=0` 均正确、屏幕纯白（TFT 无有效 DE 时的常态）。
- 实测（DSI 状态读数）：video 模式下 `pwr=0x1`、`mode=0x0`、`vid=0x3f00`、`size=0x320`、`color=0x5`、`phy` 的 `PHY_LOCK` 为 1，说明控制器与 D-PHY 本身工作正常；LP 模式下的桥回读只得到超时（`Read payload FIFO is empty`），不能作为"桥损坏"的证据。

- 实测（DSI 白屏）：lane 比特率必须留协议开销余量；`dw_mipi_dsi_rockchip.c` 以 `fout = fout * 10 / 8` 把 624 Mbps 提升到 780 Mbps 后画面正常，否则 DPI FIFO 欠载表现为整屏全白。
- 实测（掉电冷启动）：DSI1 D-PHY 的 0.9V/1.8V 模拟供电来自 RK809 的 `vdda0v9_image`/`vcca1v8_image`，二者默认不使能；HDMI 探测会顺带打开同一组 rail，造成"冷启动失败、HDMI 之后自愈"。在板级 overlay 给两路加 `regulator-boot-on` 后，掉电冷启动首次即可锁定 D-PHY PLL。

## Goals / Non-Goals

**Goals:**

- 引导程序在内核加载前点亮一块显示，显示 logo 与控制台。
- 内置 DSI 优先，HDMI 作为回退；失败可见、不阻塞启动。
- 显示所用帧缓冲不破坏既有启动内存约定。
- 跳转内核前把显示资源干净地交还系统。

**Non-Goals:**

- 不实现 HDMI 与 DSI 同时输出（上游 VOP2 驱动只支持单显示）。
- 不在 U-Boot 阶段支持触摸。
- 不修改 AOSP、内核或分区表，不引入新的 logo 分区。
- 不迁移到 Rockchip 厂商 U-Boot。

## Decisions

### D1：在主线 U-Boot 上 backport 上游 VOP2 系列，而不是更换引导程序

上游 2026-07 的 `video: rockchip: VOP2 and HDMI output for RK3568`（9 补丁）已覆盖 VOP2 与 RK3568 HDMI，更早的 v6 系列覆盖 DSI video bridge。选择 backport 的理由是保留现有 Android 启动链、BL31/BL32 兼容和内存重排；厂商 U-Boot 虽自带全套显示，但会与这些本地能力全部冲突，迁移成本远大于移植成本。

**补丁来源（已核对，非本地既有代码）**：这两组补丁从未合入 U-Boot 主线，官方仓库的 `master`/`next`/`WIP/*` 均无 `rk_vop2.c`，也没有对应 topic 分支。可用来源是 Patchwork 的 series（推荐，整体下载、顺序完整）：

| 系列 | Patchwork series | 内容 | 发送者 / 作者 | 状态 |
|---|---|---|---|---|
| v6（2025-11-08） | `481393` | 12 补丁：VOP2、DSI video bridge、`dw-mipi-dsi` 修复、BOE 面板模板、RK3568 HDMI | 发送者 Dang Huynh；作者 Dang Huynh + Ondrej Jirman | `deferred` |
| 9 补丁（2026-07-19） | `514476` | 9 补丁：VOP2、VP 预重定位、RK3568 HDMI、VPLL 及 5 个 HDMI 冷启动修复 | 发送者 Daniel Golle；1-4 作者 Dang Huynh，5-9 作者 Daniel Golle | `superseded` |

下载方式：

```bash
curl -o /tmp/vop2-9.mbox  https://patchwork.ozlabs.org/series/514476/mbox/
curl -o /tmp/vop2-v6.mbox https://patchwork.ozlabs.org/series/481393/mbox/
```

### D2：分两阶段推进，HDMI 先行、DSI 后置

HDMI 路径没有面板/背光/桥的额外变量，先用它验证 VOP2、时钟、内存布局与内核交接；DSI 面板再叠加 `UCLASS_PANEL`、DSI 桥初始化与 I2C 背光。这样任一阶段失败都能停在"至少 HDMI 可用"的状态。备选方案是一次性做完双路显示，但排障面过大。

### D3：显示优先级用可选设备树属性表达，不修改上游默认顺序

上游按 `ports` 子节点顺序逐个尝试，DT 中 HDMI(`vp0`) 在 DSI(`vp1`) 之前。设计新增可选属性 `rockchip,vp-priority = <vp_index ...>`，缺省时完全保持上游行为；板级 overlay 设为 `<1 0>` 实现"内置屏优先"。备选方案是直接反转遍历顺序（会影响所有板子）或重排 DT 节点（脆弱、不可读），均不采用。

### D4：面板存在性通过 I2C ID 判定，而不是 GPIO 或固定假设

面板驱动 probe 时读取 I2C 0x45 的 `REG_ID`，仅接受已知固件版本（`0xde`/`0xc3`），失败返回 `-ENODEV`，由 VOP2 的端口循环自动回退到 HDMI。这样面板未接、排线松动、I2C 异常都能统一落到回退路径，无需额外硬件检测线。

### D5：面板驱动复用 U-Boot 现有 panel + DSI bridge 框架

面板实现为 `UCLASS_PANEL`，在 `probe` 中填充 `mipi_dsi_panel_plat`（1 lane、RGB888、video+sync-pulse+LPM），在 `enable_backlight` 中先 `mipi_dsi_attach()`，再按内核时序配置桥寄存器并写 `REG_PWM`。DSI 控制器继续用现有 `UCLASS_VIDEO_BRIDGE` 驱动，不新造一套 DSI 框架。背光直接使用 DM I2C（`CONFIG_DM_I2C` 已开启），不引入 backlight 子设备。

面板 timing 与 Linux 面板驱动完全一致：`pixelclock = 25,979,400 Hz`、`hactive/hfront/hback/hsync = 800/1/1/2`（htotal 804）、`vactive/vfront/vback/vsync = 480/7/50/2`（vtotal 539），即 `25,979,400 / (804 × 539) = 59.95Hz`（59.94 档）。只扩展垂直消隐，不影响横向与颜色；`htotal` 与像素时钟保持不变。**不要**改用 Raspberry Pi 固件的 849（60Hz）：该克隆面板在 849 下画面横移且颜色通道错位，而桥由 ATtiny 固件配置、不接受主机写入的时序，无法在桥侧补偿。U-Boot 与内核必须使用同一个值，否则桥的残留状态会从 U-Boot 带进内核（两阶段一起出现横移/串色）。像素时钟同样必须保持 25,979,400 Hz。

### D6：帧缓冲上限显式配置，并对超限 EDID 模式做回退

`VIDEO_ROCKCHIP_MAX_XRES/YRES` 在开启 HDMI 后默认变为 3840x2160（32 MiB 帧缓冲），会把 U-Boot 重定位区压到 `kernel_comp_addr_r` 尾部。设计显式设为 1920x1080（对齐后 8 MiB，余量约 18 MiB），并在选择 EDID 模式时拒绝超过上限的模式、回退到安全模式。不采用"把上限设成 4K 再平移所有启动缓冲区"的方案，因为那会牵动 OP-TEE/fastboot 的内存约定，风险更大。

### D7：logo 用构建期内置位图，不新增分区

利用 U-Boot 现有的 `tools/logos/$(BOARD).bmp` 选择规则，新增 `orangepi-3b-rk3566.bmp` 即可；`CONFIG_VIDEO_LOGO` 在视频控制台初始化时绘制。备选方案 `CONFIG_SPLASH_SCREEN` 需要从存储加载 BMP，而当前分区表没有合适的分区，故不采用。

### D8：退出前显式关闭显示资源

启用 `CONFIG_VIDEO_REMOVE` 与 VOP2 的 remove 路径，关闭 ESMART 平面并下电 D-PHY/桥。上游补丁已注明"不关平面会让内核 VOP IOMMU 失败"，这是必须保留的行为而不是可选优化。

### D9：VOP2 需要显式支持 MIPI1（DSI1）

上游 VOP2 的 MIPI 模式只置位 MIPI0（`BIT(4)`），而 v1.1 的内置屏接在 **DSI1/VP1**：使能位是 `BIT(20)`，接口 mux 是 bits 22:21，极性字段与 MIPI0 共用（`V_MIPI_POL`）。设计新增 `VOP_MODE_MIPI1`，并用 VP 端点的 `reg`（`ROCKCHIP_VOP2_EP_MIPI1 = 6`）在 `rk_display_init()` 区分 MIPI0/MIPI1。对照内核 `rockchip_vop2_reg.c` 的 `RK3568_SYS_DSP_INFACE_EN_MIPI1` 与 `RK3568_SYS_DSP_INFACE_EN_MIPI1_MUX`。

### D10：DSI 物理层与模拟供电必须独立于"热启动遗留状态"

D-PHY 的可靠点亮不能依赖上一次运行遗留的状态，两处都是冷启动正确性的必要条件而非优化：

- **lane 比特率留余量**：`dw_mipi_dsi_rockchip.c` 用 `fout = fout * 10 / 8` 为协议开销留出余量，避免 DPI FIFO 欠载导致整屏全白；
- **显式使能模拟电源**：在板级 overlay 给 `vdda0v9_image`/`vcca1v8_image` 加 `regulator-boot-on`，避免掉电冷启动时 D-PHY PLL 无供电（HDMI 探测顺带打开同一组 rail，正是"冷启动失败、HDMI 之后自愈"的来源）。

## Risks / Trade-offs

- [上游补丁未合入主线，`git am` 冲突] → 驱动逻辑手工 rebase；板级改动一律不带入。
- [视频控制台不被启用] → `console_init_r()` 对 stdin/stdout/stderr 的 iomux 结果做整体求和，缺 `stdin` 会把已成功的 `stdout=serial,vidconsole` 一并回退为 serial-only；板级默认环境必须三路给全，并用 `PRE_CONSOLE_BUFFER` 回放早期日志。设备端 saved env 会覆盖默认值，需同步（`env default -a` / `saveenv`）。
- [DSI 失败后的资源清理] → 面板层关闭 `POWERON`/`PWM` 并延时（断电复位桥）；桥驱动在 `attach()`/`set_bl()` 失败时调用 `generic_phy_power_off()` 下电 D-PHY（inno 关闭 lane/LDO/PLL/bandgap 与时钟）。拔掉面板实测：日志止于 `ATtiny I2C read failed` / `panel device error`，无 PHY/FIFO 残留，随后按端口优先级尝试 HDMI。
- [DSI timing 在上游仍有已知问题] → 以内核已验证的 timing/寄存器序列为准，按"背光→画面→颜色"逐级验证。
- [链接失败（`display_*` 未定义）] → 强制 `CONFIG_DISPLAY=y`、`CONFIG_VIDEO_BRIDGE=y`。
- [4K HDMI 模式撑爆帧缓冲] → D6 的钳制/回退，并在日志中输出实际模式与帧缓冲区间。
- [DSI 半初始化后回退 HDMI 受影响] → D4/D8 的清理路径；失败时复位桥并下电 D-PHY。
- [U-Boot 与内核交接闪屏] → 允许短暂黑屏/切换，但不得持续花屏；以内核 DRM 探测日志作为验收依据。
- [内存重排影响既有启动链] → 分阶段验证：先只看显示，再完整启动 Android；回滚只需关闭 `CONFIG_VIDEO` 或 overlay 中的 `status`。

## Migration Plan

1. Phase A：backport VOP2 + HDMI，仅在 v1.1/v2.1 上验证 HDMI 输出与完整 Android 启动，不启用 DSI。
2. Phase B：加入 DSI 面板驱动、桥/背光与 `vp-priority=<1 0>`，验证内置屏优先与 HDMI 回退。
3. Phase C：加入 logo 与控制台、核对内存布局、验证内核接管；实测结果回写本设计与规格。
4. 回滚：从 defconfig 移除 `CONFIG_VIDEO*`，或把板级 overlay 中相关节点改回 `disabled`；不改动其他启动配置即可恢复原行为。

## 验证记录（截至 2026-11-26）

- v1.1 + 内置 7 寸 DSI：掉电冷启动首次点亮，800x480，画面正常（lane ×10/8 后不再全白）。
- 控制台：早期日志、`Net`、提示符与回车回显均上屏，串口同时可用（`stdin=serial` + `PRE_CONSOLE_BUFFER`）。
- 拔掉 DSI 排线：`ATtiny I2C read failed` → `panel device error` → 无 PHY/FIFO 残留；随后触发 HDMI 回退，但无 HDMI 显示器，停在 HPD（-19）。桥初始化中断后的 D-PHY 下电由代码审查覆盖，未做故障注入。
- HDMI 回退/内置屏优先：已确认——同时接 HDMI 与 DSI 时只亮内置屏；拔掉 DSI 时 HDMI 点亮。v2.1 板型与自定义 logo 不在本次范围。
- 内核交接（DRM 探测无 IOMMU/平面错误）、recovery/fastbootd 显示、连续冷启动：已确认。

## Open Questions

- 自定义 logo 素材是否已有？没有则先用默认 logo 打通链路，后续只替换位图文件，不影响设计。