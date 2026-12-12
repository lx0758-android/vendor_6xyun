# 相机组件说明

本目录收敛 Orange Pi 3B（RK3566）相机链路的 Android 侧组件。内核侧驱动与补丁在
`vendor/6xyun/source/patches/kernel/camera-isp-v21/`。

## rkaiq

- **用途**：Rockchip 的 3A / IQ 引擎，负责 AE、AWB、AF 与 IQ 文件加载。构建产物为
  `rkaiq_3A_server`、`librkaiq.so`、`librkisp.so`。3A 独立运行，通过
  `/dev/video9`（统计）与 `/dev/video10`（参数）与 rkisp 交互。
- **来源**：Radxa Android 14 BSP 压缩包 `camera_engine_rkaiq-radxa_andorid14_rkr6_u1`
  （AIQ v6.0x6.1）。引入时做了精简（剔除 `IspFec`、`iqfiles`、`rkisp2x_tuner`、
  `tests`、`rkaiq_tool_server`、`smart_ir`、`tools`、`cmake`），并适配 Android 17 的
  Soong / make 规则。
- **状态**：已上机验证。3A 服务可启动，1080p 下 AE 约 1 秒收敛，AWB 稳定在中性。

## hal

- **用途**：本项目自研的最小 AIDL camera HAL，实现 provider / device / session，直接消费
  rkisp、RGA、Hantro JPEG 的 V4L2 节点。规划见 OpenSpec
  `orangepi-3b-camera-isp-bringup` 的 design D12 / D13。
- **来源**：本项目自研，无外部来源。
- **状态**：P1 代码已完成（AIDL V2 provider/device/session + rkisp 单流 NV12 预览），待编译与上机验证。详见 `hal/README.md`。
