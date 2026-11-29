# Tasks

> 本项目禁止 Agent 执行编译与设备操作。因此任务分为两类：实现任务以“代码/配置落地 + 可在主机完成的静态校验”为完成标准；构建产物与设备行为统一在“系统集成验证”组中由用户执行并确认。

## 1. 板载模拟声卡内核能力

- [x] 1.1 在 `kernel-6.18/common/arch/arm64/configs/orangepi3b_gki.fragment` 的 Sound 段增加 `CONFIG_SND_SOC_RK817=m` 与 `CONFIG_SND_SIMPLE_CARD=m`；验证：两项各出现一次且均为 `=m`，未新增内建声明
- [x] 1.2 在 `kernel-6.18/common/BUILD.bazel` 的 `_ORANGEPI3B_MODULE_OUTS` 登记 `snd-soc-rk817.ko`、`snd-soc-simple-card-utils.ko`、`snd-soc-simple-card.ko`；验证：三项位于 `sound/soc` 段并保持排序，路径与模块 Makefile 输出一致
- [x] 1.3 在 `vendor/6xyun/product/orangepi_3b/BoardConfig.mk` 显式声明音频模块加载顺序（rk817 → simple-card-utils → simple-card）；验证：顺序列表覆盖 3 个模块、依赖先于被依赖模块、只追加实际存在的模块，且不再包含 HDMI 模块
- [x] 1.4 确认设备树无需改动：核对 `rk3566-orangepi-3b.dtsi` 的 `sound` 节点（`simple-audio-card` + `i2s1_8ch` + `rk809`）与 `&i2s1_8ch` 的 pinctrl/clocks，验证：sound 节点引用的 cpu/codec 均存在，`rk809` 有 `#sound-dai-cells` 与 `clock-names = "mclk"`，`&i2s1_8ch` 已 okay 并配置 pinctrl

## 2. HDMI 音频能力

- [x] 2.1 在 `kernel-6.18/common/arch/arm64/configs/gki_defconfig` 的显示子系统段增加 `CONFIG_DRM_DW_HDMI_I2S_AUDIO=y`（随内建的 `ROCKCHIP_DW_HDMI` 一同内建）；验证：该配置为 `=y`，板级 fragment 中不存在同名 `=m`
- [x] 2.2 清理模块形态残留：板级模块清单与加载顺序中不再出现 `dw-hdmi-i2s-audio.ko`、`snd-soc-hdmi-codec.ko`；验证：`BUILD.bazel` 与 `BoardConfig.mk` 中均无这两个模块条目
- [x] 2.3 在 `kernel-6.18/common/gki/aarch64/symbols/6xyun` 补齐模拟音频模块所需的 54 个符号（ASoC 注册与解析、DAPM 控制、OF graph、clk/gpio、字符串函数）；验证：每个符号都存在于 `gki/aarch64/abi.stg`，新增项只涉及音频/OF/clk/gpio/字符串，未删除任何已有符号

## 3. 模拟输出默认路由

- [x] 3.1 在 `vendor/6xyun/product/orangepi_3b/etc/audio/audio_route.conf` 声明板载默认路由（`card=1`、`Playback Mux=HP`、`Master Playback Volume=255 255`；本板只有 3.5mm 耳机输出；该控件带 xinvert，255 对应寄存器 0x00=0dB，0 对应 0xff=-95dB 静音），并在 `ProductConfig.mk` 中安装到 `/vendor/etc/audio/`；验证：配置键值与 RK817 实际控件名一致，多值控件按空格分隔，复制规则目标路径与 init 服务读取路径相同
- [x] 3.2 在 `vendor/6xyun/source/hardware/audio/` 新增与板卡无关的 `audio-route-setup` 工具（读取配置并设置混音器控件），并在 `init.orangepi_3b.rc` 的 `post-fs-data` 阶段一次性启动；验证：工具不含板卡专有控件名、打开混音器带重试、日志写入 logd、失败不阻塞开机，ProductConfig 已加入该模块
- [x] 3.3 在 `vendor/6xyun/product/orangepi_3b/sepolicy/` 新增 `audio_route` 域与最小权限，并在 `file_contexts` 标注可执行文件；验证：域只允许访问 `audio_device` 控制节点与 `vendor_configs_file` 配置，未授予 capability 或 PCM 访问

## 4. 音频策略与设备清单

- [x] 4.1 修改 `vendor/6xyun/product/orangepi_3b/etc/audio_policy_configuration.xml`：移除 `Echo Reference` 端口与其路由，保留 `Speaker`、`Built-In Mic`；验证：XML 良构，文件中不再出现 `Echo Reference`，`attachedDevices` 与 `devicePorts` 一致
- [x] 4.2 在同一策略文件中补充 HDMI 输出端口（`AUDIO_DEVICE_OUT_HDMI`，`address="CARD_0_DEV_0"`）与到 `primary output` 的路由，并给 `Speaker` 显式地址 `CARD_1_DEV_0`；验证：XML 良构，`AUDIO_DEVICE_OUT_HDMI` 与 `address` 属性均被 XSD 允许，默认输出仍为 `Speaker`
- [x] 4.3 由用户在设备上核对策略与路由配置中的声卡编号与运行时 `/proc/asound/cards` 一致；实测结果为 `card0=HDMI`、`card1=Analog RK809`，与 `Speaker=CARD_1_DEV_0`、`HDMI Out=CARD_0_DEV_0`、`audio_route.conf` 的 `card=1` 一致，无需调整
- [x] 4.4 在 `vendor/6xyun/product/orangepi_3b/manifest.xml` 增加 `android.hardware.audio.core` 的 `IModule/usb` 声明；验证：XML 良构，声明版本与 APEX 内清单一致（version 4），未改动 APEX 内容

## 5. 系统集成验证

- [ ] 5.1 由用户构建内核（`tools/bazel build //common:orangepi3b_dist`），再打包 `m bootimage vendor_bootimage vendorimage` 并刷写重启；验证 `/proc/asound/cards` 同时列出模拟声卡与 HDMI 声卡，`/dev/snd/` 下存在对应 PCM 设备节点，`modules.load` 含三个模拟音频模块
- [ ] 5.2 插入 CTIA 标准的 4 段耳机或 3 段耳机并播放系统提示音与媒体音频，验证声音从耳机输出且音量调节生效；同时确认 `audio-route-setup` 在开机日志中执行成功
- [ ] 5.3 使用带麦克风的 CTIA 耳机（或 OMTP 耳机 + 转换头）验证录音与录屏音频：先用 `tinycap` 直接录 `card1` 确认 ADC 通路，再用 `screenrecord --audio` 验证 Android/HAL 采集通路，拉回主机 `ffprobe` 确认音频流并试听
- [ ] 5.4 连接 HDMI 显示器并选择 HDMI 输出播放，验证声音从 HDMI 输出且未连接时默认输出仍正常
- [ ] 5.5 插入 USB 音频设备验证其出现在可用输出设备中并可播放，拔出后验证输出回落且音频服务不崩溃
- [ ] 5.6 回归检查：音频服务在多次开关机与输出切换后不反复重启，日志无持续性的 PCM 打开失败或策略注册失败，无与音频相关的 `avc: denied`

## Workflow follow-up

- 实现与验证完成后，按项目评审要求归档本变更，并同步 `device/audio-stack` 与 `kernel/config-layering` 主规格。
- 归档后确认 `kernel/board-audio` 与 `device/audio-outputs` 已写入主规格目录。