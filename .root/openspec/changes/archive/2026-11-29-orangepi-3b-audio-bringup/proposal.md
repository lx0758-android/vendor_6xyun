# Proposal

## Why

当前设备"没有声音"并不是音频 HAL 使用了模拟实现：产品引入的是 AOSP 的 AIDL Audio HAL，其 `primary` 模块最终通过 tinyalsa 打开 `card0/device0` 的 ALSA PCM 设备。真正缺失的是内核侧的声卡——板级配置没有启用 RK809 编解码器（`CONFIG_SND_SOC_RK817`）和 machine driver（`CONFIG_SND_SIMPLE_CARD`），HDMI 音频所需的 `CONFIG_DRM_DW_HDMI_I2S_AUDIO` 也未启用。设备树中的 `sound` 与 `&hdmi_sound` 节点已经就绪，因此补齐内核模块后即可获得真实声卡和音频数据通路。

在此之前，规格明确要求"无采集与播放设备时不提供音频数据通路"，投屏与录屏以无音频方式运行属于预期行为。现在需要把这条占位性约束替换为真实的音频能力契约，并逐步打通板载模拟、HDMI 与 USB 三条输出通路。

## What Changes

- 板级内核配置以模块形式启用 RK809 编解码器与 simple-audio-card machine driver，使板载模拟通路注册出声卡。
- 共享内核启用 HDMI 的 I2S 音频接口与 HDMI codec：该接口依赖显示子系统内部导出、且不在模块白名单中的符号，只能随内建的 dw-hdmi 一起交付，因此在 GKI 配置中开启。
- 音频策略配置补齐 HDMI 输出端口与路由；板载模拟端口保持为默认输出。
- 增加设备侧路由配置：在硬件不带耳机检测能力的前提下，默认把编解码器输出切到产品配置指定的模拟通路（本板只有 3.5mm 耳机输出，因此选择耳机通路），并保留按产品配置覆盖的能力。
- 在设备清单中声明 USB 音频模块，使插入 USB DAC/耳机后系统能发现并使用；USB 通路依赖内核已有的 USB Audio 支持。
- 更新音频栈规格：删除"无声卡即不提供通路"的过渡性要求，改为"声卡存在时输出/采集通路可用，且投屏录音在音频通路可用后必须正常工作"。
- **BREAKING**（规格语义）：`device/audio-stack` 中"无采集与播放设备时不提供音频数据通路"的要求不再成立，投屏/录屏从"预期无音频失败"改为"必须能获取音频"。

## Capabilities

### New Capabilities

- `kernel/board-audio`：定义板级内核必须提供的声卡能力，包括模拟 codec/machine driver、HDMI 音频，以及它们以板级模块形式交付、由设备树绑定、不污染共享内核的约束。
- `device/audio-outputs`：定义系统对外暴露的音频输出设备集合（板载模拟、HDMI、USB）、默认输出选择、无耳机检测时的路由策略，以及输出设备与底层声卡的对应关系。

### Modified Capabilities

- `device/audio-stack`：删除"无音频硬件时不提供数据通路"的过渡要求，改为声卡可用后的数据通路与配置一致性要求。
- `kernel/config-layering`：为显示子系统的 HDMI 音频接口增加 GKI 内建的例外条款；模拟音频驱动仍必须作为板级模块交付。

## Impact

- 内核配置（板级）：`kernel-6.18/common/arch/arm64/configs/orangepi3b_gki.fragment`
- 内核配置（共享）：`kernel-6.18/common/arch/arm64/configs/gki_defconfig`（HDMI 音频接口内建）
- 内核模块清单：`kernel-6.18/common/BUILD.bazel`（`_ORANGEPI3B_MODULE_OUTS`）
- 内核模块符号白名单：`kernel-6.18/common/gki/aarch64/symbols/6xyun`
- 内核产物与加载表：`kernel-6.18/out/orangepi3b/dist/`（`snd-soc-rk817.ko`、`snd-soc-simple-card.ko`）
- 产品配置：`vendor/6xyun/product/orangepi_3b/ProductConfig.mk`
- 音频策略：`vendor/6xyun/product/orangepi_3b/etc/audio_policy_configuration.xml`
- 初始化与路由：`vendor/6xyun/product/orangepi_3b/init/init.orangepi_3b.rc`（及可能新增的板级音频配置）
- 设备清单：`vendor/6xyun/product/orangepi_3b/manifest.xml`
- 受影响的既有行为：投屏与录屏的音频采集从"预期失败"变为"应成功"；`device/audio-stack` 评审基线随之变化。
- 不涉及 AOSP 上游代码修改；所有改动集中在 `kernel-6.18` 板级配置与 `vendor/6xyun/product/`。