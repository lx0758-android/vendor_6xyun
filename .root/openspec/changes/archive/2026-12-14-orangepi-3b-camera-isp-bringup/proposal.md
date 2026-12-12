# Proposal

## Why

Orange Pi 3B 的 `CAM1` 已引出 2-lane MIPI CSI，板载 OV5647 是 RAW Bayer 传感器，必须经过 RK3566 的硬件 ISP v2.1 才能得到可用的预览与拍照画面。当前 6.18 内核没有 RK3566 ISP/VICAP 驱动，产品也没有任何 camera provider/HAL，Camera2 完全不可用。

本变更以“硬件 ISP”为唯一图像处理路径，目的是把相机能力做成可验收的产品能力，而不是停留在“能抓到裸流”的实验状态。规格以 RK3566 与 OV5647 的公开数据手册为基线，先冻结能力边界，再实施。

## What Changes

- **内核相机栈**：将 Rockchip 6.1 BSP 的 `rkisp` V21、`rockchip-csi2-dphy`、OV5647 sensor 驱动移植到板级 6.18 内核；补齐 `VIDEOBUF2_CMA_SG`、`rk-camera-module` uAPI 等依赖；启用 ISP/DPHY/VI 电源域与相关配置。
- **板级设备树**：在 CAM1 上启用 OV5647（I2C1、0x36、PDN `GPIO2_C6`、2-lane），补齐 `csi2_dphy1`、`rkisp_vir0` 与 media 拓扑。
- **Android 相机栈**：引入 Rockchip AIDL camera provider/HAL 与 `camera_engine_rkaiq`，安装 isp21 OV5647 IQ 文件，配置 `camera3_profiles`、camera 特性 XML、VINTF manifest。
- **系统集成**：补充 `/dev/video*`、`/dev/media*`、rkaiq 所需节点与 SELinux 策略，更新 ueventd 与产品包列表。
- **规格冻结**：后置主摄 camera 0；预览/录像 1920×1080@30 NV12；拍照 2592×1944@15 JPEG；固定焦距；不支持 HDR、AF 马达、闪光灯、4K、1080p60、5MP30；720p60 暂不纳入基线。
- **验收**：以 `media-ctl` 拓扑、`v4l2-ctl` 长稳抓帧、Camera2 预览/拍照、AE/AWB 收敛、open/close 稳定性为可量化通过标准。

## Capabilities

### New Capabilities

- `device/camera-stack`: Android 侧相机能力契约，包括 camera provider/HAL、Camera2 暴露的相机 ID/朝向/模式、3A 与非目标边界、系统集成和可观测的验收行为。
- `kernel/camera-stack`: 内核侧相机链路契约，包括 OV5647、MIPI DPHY、ISP v2.1、VICAP 的拓扑、格式/分辨率/帧率上限、电源与错误处理、设备树与配置要求。

### Modified Capabilities

<!-- 无：现有 device/system-hal-set 只定义开机必需服务，相机不属于该集合；
     device/product-definition 的“本阶段不引入硬件服务”是历史阶段快照，
     其自身已声明后续阶段通过独立变更追加服务，因此不修改既有规格。 -->

## Impact

- **内核**：`kernel_android-17-6.18` 的 Rockchip media/PHY/I2C 目录与 DTS；新增相机补丁集，可能需要 GKI 配置或符号白名单。
- **AOSP/vendor**：引入 Rockchip `camera_aidl`、`camera_engine_rkaiq`、`libhwjpeg` 等 HAL/库；产品树新增 camera 包、配置与权限。
- **系统集成**：`vendor/6xyun/product/orangepi_3b/` 的 manifest、sepolicy、ueventd、init rc（如有）与产品 mk。
- **测试资产**：`v4l2-ctl`、`media-ctl`、Camera2/CameraX 冒烟用例；不新增生产应用。
- **不在范围**：HDR、4K、双摄、1080p60、5MP30、RAW Capture、可动对焦、闪光灯、软件 ISP 兜底。
