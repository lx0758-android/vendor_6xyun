# Proposal

## Why

OrangePi-3B（RK3566）的硬件适配已经完成并验证在 AOSP Android 17（`CP2A.260605.016`）上可构建、可开机。现在目标平台切换为 LineageOS 24.0：虽然底层同为 Android 17，但 LineageOS 在构建继承体系、内核构建脚本、recovery 分支、上游仓库补丁基线和产品集成方式上都有差异，直接复用会产生构建失败、recovery UI 编译失败、编码器补丁冲突和 OTA/recovery 行为不一致等问题。需要一次系统性的迁移，使设备在 LineageOS 24.0 上获得与 AOSP 17 同等的构建和硬件行为。

## What Changes

- 接入 LineageOS 仓库体系：通过本地 manifest 挂载 `vendor/6xyun` 与 `system/cros-codecs`，由 `post-sync` 钩子维护 `kernel-6.18`、`u-boot` 软链接并幂等重放上游补丁。
- 改造产品定义：产品继承 LineageOS 24.0 公共产品配置（WiFi-only 平板形态），保留 64 位主架构与 32 位辅助架构、中文默认语言/时区和现有产品标识行为，并支持 LineageOS 风格产品目标选择。
- 适配 LineageOS 构建规则：
  - 用 `TARGET_PREBUILT_KERNEL` 与 `BOARD_KERNEL_IMAGE_NAME` 接入现有预编译内核、模块、DTB/DTBO 发布目录，不改变内核与引导程序适配。
  - 显式约束 recovery 构建形态，确保恢复资源仍只进入 `vendor_boot`，不生成独立 recovery 镜像，也不引入 recovery 分区。
- 重写设备侧 recovery UI 以适配 LineageOS `bootable/recovery` 的 `ScreenRecoveryUI`/`TextMenu` API，在 800x480 面板上保持菜单可滚动、可用。
- 重基并验证 `vendor/6xyun/source/patches/aosp` 下的上游补丁栈：
  - `external/drm_hwcomposer`、`external/minigbm`、`hardware/interfaces` 继续按栈应用；
  - `external/v4l2_codec2` 针对 LineageOS fork 的 AIDL 迁移与已有编解码改动重新移植；
  - `system/cros-codecs` 补入 AOSP main 仓库并验证补丁与解码能力。
- 在不改变既有 `device/*`、`kernel/*`、`bootloader/*` 规格所描述硬件行为的前提下，完成 LineageOS 构建产物与设备回归验证。

## Capabilities

### New Capabilities

- `device/lineage-integration`: 定义 OrangePi-3B 在 LineageOS 24.0 下的仓库接入、产品构建、预编译内核接入、recovery 兼容、上游补丁管理和既有硬件能力保持要求。

### Modified Capabilities

- `device/product-definition`: 将产品继承要求从 AOSP 64 位通用产品与通用 Ramdisk 调整为 LineageOS 24.0 公共产品配置，并保持双架构、产品标识、默认区域设置等既有要求。

## Impact

- 仓库与管理脚本：`.repo/local_manifests/6xyun.xml`、`vendor/6xyun/.hook/`、`vendor/6xyun/post-sync.py`、`vendor/6xyun/vendorsetup.sh`
- 产品构建配置：`vendor/6xyun/product/AndroidProducts.mk`、`vendor/6xyun/product/orangepi_3b/ProductConfig.mk`、`vendor/6xyun/product/orangepi_3b/BoardConfig.mk`
- 设备源码：`vendor/6xyun/source/bootable/recovery/`、`vendor/6xyun/source/patches/aosp/`
- 上游源码（仅通过补丁管理，不直接提交改动）：`external/drm_hwcomposer`、`external/minigbm`、`external/v4l2_codec2`、`hardware/interfaces`、`system/cros-codecs`
- 不修改：内核源码树、U-Boot 源码树、分区表、引导链、HAL 行为规格
