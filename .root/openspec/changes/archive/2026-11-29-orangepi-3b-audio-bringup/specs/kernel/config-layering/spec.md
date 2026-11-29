# Spec Delta

## MODIFIED Requirements

### Requirement: GKI 侧只承载平台使能级改动

GKI 配置 MUST 只允许与 SoC 平台使能相关的改动（CPU 架构支持、PCIe 主机控制器、IOMMU、显示子系统使能）、串口控制器可用性修复，以及依赖显示子系统内部导出接口的 HDMI 音频通路。其余外设驱动 MUST 通过板级配置以模块形式提供。

#### Scenario: 平台使能项位于 GKI

- **WHEN** 检查 GKI 配置中的本地改动
- **THEN** 改动仅涉及 SoC 架构、PCIe 主机控制器、IOMMU、显示子系统使能、串口 UART 计数与 HDMI 音频通路

#### Scenario: 外设驱动不进入 GKI

- **WHEN** 需要启用某外设驱动，且它不依赖显示子系统内部接口
- **THEN** 该驱动出现在板级配置中并以模块形式构建，GKI 配置不新增该驱动

#### Scenario: HDMI 音频接口的例外

- **WHEN** 音频接口依赖的符号只由内建的显示子系统提供，且这些符号不在模块可用白名单中
- **THEN** 该音频接口随显示子系统内建，并记录在 GKI 允许项中；对应的编解码器与 machine driver 仍按板级模块交付