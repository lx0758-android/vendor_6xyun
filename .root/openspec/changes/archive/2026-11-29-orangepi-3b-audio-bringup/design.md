# Design

## Context

动机见 `proposal.md`。与实现相关的现状约束：

- Android 侧使用 AOSP AIDL Audio HAL（`hardware/interfaces/audio/aidl/default`），`primary` 模块映射为 `default`（`AudioPolicyConfigXmlConverter.cpp:184-186`），由 `ModulePrimary` → `StreamPrimary` → `StreamAlsaMonoPipe` 走 tinyalsa。
- 默认声卡与设备号硬编码为 `card 0 / device 0`（`primary/PrimaryMixer.h:31-32`）；设备端口地址若形如 `CARD_x_DEV_y`，则由 `StreamPrimary::getCardAndDeviceId` 解析覆盖（`primary/StreamPrimary.cpp:180-197`）。
- 仅当没有连接设备、电话/FM 通路，或属性 `ro.boot.audio.tinyalsa.ignore_output` / `simulate_input` 为真时才使用 stub 驱动（`primary/StreamPrimary.cpp:199-214`）。
- 板级设备树已经声明 `simple-audio-card`（`rk3566-orangepi-3b.dtsi:135-149`）、`&i2s1_8ch`、`&hdmi_sound status = "okay"`；RK809 通过 MFD 的 `rk817s` cells 暴露 `rk817-codec`（`drivers/mfd/rk8xx-core.c:111-130,760-770`）。
- 板级配置分层规则要求三态驱动以模块形式声明（`openspec/specs/kernel/config-layering/spec.md`），板级没有独立内核镜像，内建声明会被丢弃；但该规则不改变显示子系统及其 HDMI 音频通路在共享内核中内建的现状。
- RK817 驱动没有耳机插入检测，输出由 `Playback Mux` 在 `HP` / `SPK` 之间二选一（`sound/soc/codecs/rk817_codec.c:98-108`）。

## Goals / Non-Goals

**Goals:**

- 用最小改动让内核注册板载模拟声卡与 HDMI 声卡，其中模拟通路按分层规则作为板级模块，HDMI 通路随显示子系统内建。
- 让 Android 音频策略与实际声卡一一对应，默认输出可用。
- 让无耳机检测的硬件按产品配置选择确定的模拟输出通路，且该选择可被覆盖。
- 打通 USB 音频热插拔的发现链路。

**Non-Goals:**

- 不 fork AOSP Audio HAL，不引入厂商音频 HAL。
- 不实现耳机插入检测与自动切换（硬件没有检测通路，且不属于本变更）。
- 不处理电话、蓝牙音频编解码细节；蓝牙模块保持现状。
- 不调整音频效果、空间音频、低延迟策略。

## Decisions

### 决策 1：模拟音频做板级模块，HDMI 音频随显示子系统内建

在 `kernel-6.18/common/arch/arm64/configs/orangepi3b_gki.fragment` 增加：

```
CONFIG_SND_SOC_RK817=m
CONFIG_SND_SIMPLE_CARD=m
```

并在 `kernel-6.18/common/arch/arm64/configs/gki_defconfig` 的显示子系统段增加：

```
CONFIG_DRM_DW_HDMI_I2S_AUDIO=y
```

理由：

- `SND_SOC_RK817` 提供 RK809 的编解码器，`SND_SIMPLE_CARD` 提供设备树声卡绑定，属普通外设，按分层规则必须作为板级模块。
- HDMI 音频接口虽然自身是 tristate，但它调用的 `dw_hdmi_audio_enable` / `dw_hdmi_audio_disable` 只由内建的 `dw-hdmi.c` 导出，且这些符号**不在** `gki/aarch64/abi.stg` 中，无法加入模块符号白名单，所以模块形态必然加载失败。
- 显示子系统（`DRM_ROCKCHIP`、`ROCKCHIP_DW_HDMI`）本来就已在本项目的 GKI 配置中内建，HDMI 音频接口属于该子系统的组成部分，随其内建不改变分层边界；同时为 `kernel/config-layering` 增加对应例外条款。
- 内建后 `SND_SOC_HDMI_CODEC` 由 select 自动内建，无需单独声明。

另需补充模拟模块的符号白名单：`snd-soc-rk817.ko` 与 `snd-soc-simple-card.ko` 引用多个 `snd_soc_*`、`snd_*` 符号，这些符号在 GKI ABI 中存在但不在 `gki/aarch64/symbols/6xyun` 白名单里。使用 Kleaf 的符号列表更新目标自动生成，不手工拼凑。

备选方案：把模拟音频也内建进 GKI。被否决，因为违反分层规则，且板级内建在 mixed build 下会被丢弃。

### 决策 2：声卡编号由设备树节点顺序决定，策略显式声明并运行时核对

模拟声卡（`sound` 节点）与 HDMI 声卡（`hdmi_sound` 节点）共用同一个 `simple-audio-card` machine driver。两个声卡在同一驱动内按平台设备创建顺序注册，即设备树节点顺序，而不是模块加载顺序：

- `hdmi_sound` 定义在平台基础设备树 `rk356x-base.dtsi`，`sound` 定义在板级 `rk3566-orangepi-3b.dtsi`，因此 HDMI 预期先注册为 card0，模拟为 card1。
- 音频策略中两个输出均显式声明 `CARD_x_DEV_0`，板级路由配置声明对应的 `card=`，不依赖 HAL 的默认 card0。
- 该顺序不是稳定 API，验收时用 `/proc/asound/cards` 核对；不一致时只调整策略与路由配置中的编号。

模块加载顺序仍然被显式声明，但目的只是让编解码器先于 machine driver 注册，避免 `-EPROBE_DEFER` 导致声卡注册时机漂移。

备选方案：让 HAL 运行时动态探测声卡编号。被否决，因为 AOSP HAL 只从策略配置读取地址，动态探测需要 fork HAL，超出本变更范围。

### 决策 3：默认输出路由通过产品配置注入，不写进内核或上游 HAL

RK817 的 `Playback Mux` 默认选择耳机通路，而本硬件没有插入检测。做法：

- 在产品树放置一份板级音频路由配置，声明模拟通路要选择的控件名与取值（本板为 `Playback Mux = HP`，因为只有 3.5mm 耳机输出；同时把 `Master Playback Volume` 写到 `255 255`）。该控件带 xinvert：ALSA 值 255 -> 寄存器 0x00 -> 0dB，ALSA 值 0 -> 寄存器 0xff -> -95dB，因此“0”反而是静音。避免在脚本里硬编码 RK817 的控件名。
- 用 init 的一次性服务，在音频模块加载完成后按该配置设置一次；服务失败不阻塞开机，只记录错误。
- 该类服务以最小权限运行，所需 SELinux 规则放在厂商 sepolicy 目录。

备选方案：fork AOSP HAL 在 `StreamPrimary::start()` 中设置路由。被否决：改动上游代码，且会把板卡专有控件名写进通用 HAL；留作后续需要动态切换时的演进方向。

### 决策 4：策略文件只声明真实端口

修改 `vendor/6xyun/product/orangepi_3b/etc/audio_policy_configuration.xml`：

- 保留 `Speaker`、`Built-In Mic`，移除不具备硬件支持的回声参考端口及其路由。
- 新增 HDMI 输出端口（`AUDIO_DEVICE_OUT_HDMI`）与到 `primary output` 的路由，仅作为可用输出，不设为默认。
- 保留已有的 USB、蓝牙、次混音 include。

### 决策 5：USB 模块通过厂商清单声明

AOSP APEX 自带的清单把 `IModule/usb` 注释掉了（`hardware/interfaces/audio/aidl/default/android.hardware.audio.service-aidl.xml`），且 APEX 内容不可改。做法是在 `vendor/6xyun/product/orangepi_3b/manifest.xml` 增加 `android.hardware.audio.core` 的 `IModule/usb` 声明；USB 策略模块已由现有 include 提供，无需新增二进制。

### 决策 6：音量控制接受软件音量

HAL 的混音器只匹配 AOSP 约定控件名（`alsa/Mixer.cpp:38-45`）。RK817 有 `Master Playback Volume`，可支持主音量；没有 `Headphone Playback Volume` / `PCM Playback Volume`，因此按通道硬件音量返回“不支持”，由 AudioFlinger 软件混音控制。该行为不影响出声，本变更接受。

需要注意 RK817 音量控件的 `xinvert`：ALSA 值 255 对应寄存器 0x00（0dB），ALSA 值 0 对应寄存器 0xff（-95dB）。板级配置必须写 255 才表示最大增益；HAL 的 percent 接口由 tinyalsa 负责该换算。

音频链路与改动点：

```mermaid
flowchart TB
    subgraph kernel[内核侧改动]
        F[板级 fragment: =m]
        G[GKI defconfig: HDMI 音频内建]
        F --> RK[snd-soc-rk817.ko]
        F --> SC[snd-soc-simple-card.ko]
        G --> HD[dw-hdmi + HDMI 音频内建]
        RK --> CARD0[模拟声卡]
        SC --> CARD0
        HD --> CARD1[HDMI 声卡]
    end
    subgraph android[Android 侧改动]
        P[audio_policy_configuration.xml<br/>Speaker + HDMI + USB]
        M[manifest.xml<br/>IModule/usb]
        R[板级路由配置 + init oneshot]
        P --> HAL[AIDL Audio HAL]
        M --> HAL
        R --> CARD0
    end
    CARD0 --> HAL
    CARD1 --> HAL
    HAL --> OUT[模拟输出 / HDMI / USB]
```

声卡编号由设备树节点顺序决定，上图中的 CARD0/CARD1 是预期值，需在设备上核对。

## Risks / Trade-offs

- **声卡编号与预期不一致** → 策略与路由配置都显式写明 card 号，验收时用 `/proc/asound/cards` 核对；不一致时只改这两处配置，不靠听感判断。
- **模拟模块被符号白名单拦下** → 构建前用 Kleaf 的符号列表更新目标补齐 `gki/aarch64/symbols/6xyun`，并复核差异只包含 ASoC 相关符号。
- **init 设置路由的时机** → 一次性服务在音频模块加载完成后执行；设置失败只记录日志，不阻塞开机；验收时以控件读回值确认。
- **SELinux 拒绝** → 为路由服务建立最小权限域并补充厂商 sepolicy；验收时检查审计日志无 `avc: denied`。
- **RK817 无耳机检测** → 默认固定为产品配置的模拟通路（本板为耳机），插入耳机不会触发自动切换；产品配置可以覆盖默认路由，后续如需自动切换需硬件检测或额外 GPIO 方案。
- **3.5mm 插座为 CTIA，耳机标准可能不匹配** → 插座按 CTIA（L/R/GND/MIC）接线；若使用 OMTP 耳机（地在外壳），耳机地会落到插座的 MIC 脚上，两个单元形成 L−R 差分，表现为同相内容抵消、人声与低频缺失、左右分不清。需使用 CTIA 或 3 段耳机，或使用方向正确的 OMTP→CTIA 转换头。
- **插座 GND 与 HP_SNS 之间开路（实测）** → 该板 `PJ1` 的 GND 触点与 RK809 第 40 脚 `HP_SNS` 不通，导致耳机地悬空，同样表现为差分。修复方式是从插座 GND 飞线到系统地或短接 `R123`（0Ω）。该问题可能是批次通病，量产前必须对该网络做导通测试。详细信息见 `~/temp/docs/2026-11-29_orangepi-3b-earphone-gnd-open.md`。
- **HDMI 音频依赖显示链路** → HDMI 未连接或链路未就绪时 HDMI 端口不可用属预期；策略中保留端口但默认输出不指向它。
- **软件音量与硬件主音量并存** → 部分设备可能表现为音量曲线不线性；这是 AOSP HAL 的既有行为，不在本变更修正。

## Migration Plan

1. 更新板级内核 fragment 与 GKI 显示配置，登记模块清单，补齐模块符号白名单，然后重新构建内核与包含模块的启动镜像。
2. 推送模块与加载表，重启后确认声卡注册。
3. 更新产品配置、音频策略、清单与路由服务，重新构建 vendor 镜像并推送。
4. 重启音频服务与系统界面，验证默认输出、HDMI 与 USB。
5. 回滚策略：还原 fragment 与产品文件后重新构建；音频改动均为增量，未改动上游代码与分区布局。

## Open Questions

- 投屏工具的具体形态与是否为系统应用，待实现阶段确认；验收时使用系统自带的录屏能力等价验证音频采集。
- 是否需要在后续变更中引入耳机检测（依赖板卡可用 GPIO 与硬件确认），不影响本变更。