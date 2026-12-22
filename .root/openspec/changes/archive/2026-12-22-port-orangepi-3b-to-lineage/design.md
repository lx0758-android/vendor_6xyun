# Design

## Context

- 参考实现位于 `../android_17/vendor/6xyun`，已在 AOSP Android 17（`CP2A.260605.016`）完成 OrangePi-3B 适配；当前 LineageOS 24.0 工作区同为 Android 17 基线（`android-17.0.0_r1`），Lineage 分支为 `lineage-24.0`。
- 当前工作区已准备：
  - `.repo/local_manifests/6xyun.xml`：挂载 `vendor/6xyun` 与 `system/cros-codecs`，并配置 `repo-hooks` 的 `post-sync` 钩子。
  - 根目录软链接 `kernel-6.18 -> ../kernel_android-17-6.18`、`u-boot -> ../../bootloader/u-boot`。
  - `vendor/6xyun/.hook/links.py` 与 `patches.py` 负责软链接和补丁重放。
- 产品树尚未适配 LineageOS：`ProductConfig.mk` 仍继承 `aosp_arm64.mk` 与 `generic_ramdisk.mk`；`BoardConfig.mk` 未定义 Lineage `kernel.mk` 需要的预编译内核变量；`recovery_ui.cpp` 仍按 AOSP `ScreenRecoveryUI(bool)` / 旧 `TextMenu` 构造签名编写。
- 补丁实测结果（以 Lineage 工作区干净 HEAD 的临时 worktree 验证）：
  - `external/drm_hwcomposer` 4/4、`external/minigbm` 7/7、`hardware/interfaces` 2/2 可按序干净应用。
  - `external/v4l2_codec2` 为 LineageOS fork（HEAD `6685af1`，含 AIDL 迁移、RGBA、HEVC level 转换等提交），设备补丁仅 `0001` 可直接应用，其余 7 个需重基。
  - `system/cros-codecs` 在 Lineage manifest 中缺失，需通过本地 manifest 引入；补丁 14 个。
- 约束：遵守 `AGENTS.md`，不直接修改上游仓库；所有修改集中在 `vendor/6xyun/product/` 与 `vendor/6xyun/source/`；Agent 不执行编译与设备操作。

## Goals / Non-Goals

**Goals:**

- 在 LineageOS 24.0 工作区完成可构建、可开机、可进入 Recovery/fastbootd 的 OrangePi-3B 产品。
- 复用现有内核发布产物、U-Boot、分区表、HAL、TEE 与硬件适配资产，不改变硬件行为规格。
- 保持上游仓库干净，所有上游改动继续以 `vendor/6xyun/source/patches/` 管理并可由 `post-sync` 幂等重放。
- 让产品定义、补丁与构建配置符合 LineageOS 约定，为后续可能的设备树规范化拆分留出空间。

**Non-Goals:**

- 不将设备树拆分为 `device/xunlong/orangepi_3b` 与 `vendor/xunlong`（后续独立变更）。
- 不将内核改为 Lineage 内联 Bazel/源码构建，不修改内核与 U-Boot 源码。
- 不新增硬件功能、不切换 SELinux 到 enforcing、不实现 Lineage 官方签名/发布流程。
- 不调整分区表布局；仅在产品镜像超限时按既有 BoardConfig 说明调整动态分区组尺寸。

## Decisions

### 1. 保留 `vendor/6xyun` 作为统一设备仓库（方案 A）

通过 `.repo/local_manifests/6xyun.xml` 接入现有仓库，产品树、源码、补丁与 openspec 文档统一留在 `vendor/6xyun` 下。相比立即拆分为 LineageOS 标准 `device/<vendor>/<device>` + `vendor/<vendor>` 结构，改动面更小，能直接复用现有钩子、路径和补丁脚本；目录规范化留待跑通并稳定后单独进行。

### 2. 产品继承切换到 LineageOS 公共产品配置

将 `vendor/6xyun/product/orangepi_3b/ProductConfig.mk` 直接作为 LineageOS 产品入口，由 `AndroidProducts.mk` 暴露 `lineage_orangepi_3b` 目标（不单独保留产品入口文件）：

- 基础继承：`core_64_bit.mk` + 非蜂窝 64 位基础产品（`full_base.mk`，以构建验证为准），保留现有 arm64 主架构与 arm 辅助架构。
- 引入现有 `ProductConfig.mk` 的设备配置与 `vendor/6xyun/source/tee/tee.mk`。
- 继承 `vendor/lineage/config/common_full_tablet_wifionly.mk`，获得 LineageOS 公共应用、属性、overlay、backuptool 等配置。
- 将 `PRODUCT_LOCALES` 的 `zh_CN` 前置与 `persist.sys.timezone=Asia/Shanghai` 放在所有继承之后，确保默认区域设置不被覆盖。
- `PRODUCT_NAME := lineage_orangepi_3b`、`PRODUCT_DEVICE := orangepi_3b`，保留 OrangePi-3B 的品牌、型号、制造商定义。
- `PRODUCT_PACKAGE_OVERLAYS`、release config map 继续生效；构建后用 `release-config` 同时加载 `build/release`、`vendor/lineage/release` 与设备 release map，确认 `cp2a` 下 Taskbar flag 与 Lineage 值集都保留。

### 3. 预编译内核按 Lineage `kernel.mk` 约定接入

Lineage 的 `vendor/lineage/build/tasks/kernel.mk` 通过 `build/make/core/Makefile` 的 `vendor/*/build/tasks/*.mk` 通配被包含，要求非空 `TARGET_PREBUILT_KERNEL` 或 `BOARD_KERNEL_IMAGE_NAME`，否则解析阶段报 `BOARD_KERNEL_IMAGE_NAME not defined.`。方案：

- 在 `BoardConfig.mk` 增加：
  - `BOARD_KERNEL_IMAGE_NAME := Image`
  - `TARGET_PREBUILT_KERNEL := $(KERNEL_DIR)/Image`
  - `TARGET_KERNEL_SOURCE :=`（设备树位于 `vendor/6xyun/...` 时 `TARGET_AUTO_KDIR` 的 `s/^device/kernel/` 不会改写路径，会回落到实际存在的产品目录并误判为存在内核源码树，因此显式清空强制走预编译分支）
- 处理与现有 `PRODUCT_COPY_FILES += $(KERNEL_DIR)/Image:kernel` 的重复规则关系：以构建验证为准，优先由 Lineage `kernel.mk` 的 `INSTALLED_KERNEL_TARGET` 规则生成 `$(PRODUCT_OUT)/kernel`，移除重复的复制项或确保不产生覆盖警告。
- 保留 `BOARD_PREBUILT_DTBIMAGE_DIR`、`BOARD_PREBUILT_DTBO`、`BOARD_PREBUILT_DTBOIMAGE`、模块清单与 `BOARD_VENDOR_RAMDISK_KERNEL_MODULES*` 配置不动；保留 `BOARD_USES_GENERIC_KERNEL_IMAGE := true` 与版本 4 boot header 配置。
- 不设置 `TARGET_KERNEL_CONFIG`，不引入内核源码树；默认 `TARGET_KERNEL_SOURCE` 不存在时由预编译分支处理。

### 4. Recovery 保持 `vendor_boot` 形态并重写 UI

- `BoardConfig.mk` 显式设置 `BOARD_USES_FULL_RECOVERY_IMAGE := false`，覆盖 `vendor/lineage/config/BoardConfigLineage.mk` 的默认 `?= true`，保持 `BOARD_MOVE_RECOVERY_RESOURCES_TO_VENDOR_BOOT := true`、不产生独立 recovery 镜像与 recovery 分区。
- 按 Lineage `bootable/recovery/recovery_ui/include/recovery_ui/screen_ui.h` 的 API 重写 `vendor/6xyun/source/bootable/recovery/recovery_ui.cpp`：
  - 使用无参 `ScreenRecoveryUI()`；
  - 使用 `TextMenu(bool wrappable, size_t max_length, headers, items, initial_selection, char_height, draw_funcs)` 构造，并通过 `SetMenuHeight`、`MenuStart`/`MenuEnd`、`ItemsCount` 等 Lineage 提供的接口控制 800x480 菜单高度与换行/滚动；
  - 保留 `SetTitle` 收敛标题行数与自定义菜单滚动的目标，但实现适配 Lineage API，避免依赖已移除的 `scrollable_menu` 参数。
- 保留 `TARGET_RECOVERY_UI_LIB := librecovery_ui_orangepi_3b` 与 `TARGET_RECOVERY_PIXEL_FORMAT := BGRA_8888`。

### 5. 上游补丁分层管理

- `drm_hwcomposer`、`minigbm`、`hardware/interfaces`：直接复用现有补丁栈与 `post-sync` 重放机制。
- `v4l2_codec2`：以 LineageOS fork 当前 HEAD 为新基线，逐项重做 `0002`～`0009` 中缺失能力，评估与 Lineage 已有提交的重复（RGBA 格式、HEVC level、AIDL 迁移）；保留 VEPU541 编码器所需的 RGBA 输入、HEVC 组件、plane size、AVC level 5.2、AFBC 输入、surface 重协商、设备枚举上限与 qbuf 日志能力。新补丁以“应用前一个补丁后的工作区”为蓝本生成，避免重复修改同一区域。
- `system/cros-codecs`：本地 manifest 继续引入 AOSP `main`；同步后验证 14 个补丁与 `main` 当前提交兼容，若上游漂移导致补丁不匹配，再记录并固定 commit 或更新补丁。
- 所有补丁在临时 worktree 中按序应用并 `diff` 与验证工作区比对，确认可由干净上游完整复现。

### 6. SELinux 与 LineageOS 附加项

- 保持现有 `BOARD_SEPOLICY_DIRS` 与设备策略文件；如需遵循 LineageOS 设备惯例，可切换为 `BOARD_VENDOR_SEPOLICY_DIRS` 并评估是否引入 `device/lineage/sepolicy/common`，但不改变现有 HAL 策略语义。
- 首轮回归保持 `androidboot.selinux=permissive`；SELinux 收紧不在本次范围。
- 核对 `VENDOR_SECURITY_PATCH` 兜底值与 Lineage `cp2a` 安全补丁字符串的一致性，优先由平台变量驱动，避免硬编码过期日期。

### 整体结构

```mermaid
flowchart LR
    M[.repo/local_manifests/6xyun.xml] --> V[vendor/6xyun]
    M --> C[system/cros-codecs]
    V --> H[post-sync 钩子]
    H --> L[kernel-6.18 / u-boot 软链接]
    H --> P[patches.py 幂等重放补丁]
    P --> U1[external/drm_hwcomposer]
    P --> U2[external/minigbm]
    P --> U3[hardware/interfaces]
    P --> U4[external/v4l2_codec2 重基补丁]
    P --> U5[system/cros-codecs 补丁]
    V --> PR[ProductConfig.mk<br/>lineage_orangepi_3b]
    PR --> PB[BoardConfig<br/>预编译内核 + recovery 策略]
    PB --> IMG[boot / vendor_boot / dtbo / super]
    V --> RU[Lineage API 兼容 recovery UI]
    RU --> IMG
```

## Risks / Trade-offs

- [Lineage `kernel.mk` 变量或规则冲突导致解析/构建失败] → 先仅添加 `TARGET_PREBUILT_KERNEL` 与 `BOARD_KERNEL_IMAGE_NAME`，清理 `Image:kernel` 重复复制规则后验证 boot/vendor_boot 产物，保留原有 DTB/DTBO/模块变量。
- [v4l2_codec2 在 Lineage fork 上重基引入编码回归] → 按能力点拆分补丁，每项对照现有 AOSP 验证用例回归 RGBA 输入、H.264/HEVC 编码、level、AFBC 与 surface 协商；必要时复用 Lineage 已有实现，不重复造轮子。
- [Lineage recovery API 与布局差异导致 UI 无法显示或编译失败] → 仅依赖 Lineage 公开头文件 API 重写，先在 800x480 下做菜单高度与标题行数验证，再实机确认所有菜单项可达。
- [Lineage 公共 overlay/SystemUI/Launcher 与设备 overlay、Taskbar aconfig flag 冲突] → 首启后逐项检查导航模式、Taskbar、默认语言与时区、亮度/Doze 等；保留设备覆盖的 overlayable 资源，不复写 Lineage 私有资源。
- [Lineage 产品加入更多应用导致动态分区组超限] → 首次构建检查 system/product 镜像尺寸；实测 system(约 1444 MiB)+vendor(约 272 MiB)+product(约 438 MiB) 超出原 2044 MiB 组上限，已将 `BOARD_DEFAULT_DYNAMIC_PARTITIONS_SIZE` 调整为 4094 MiB，复用现有 4 GiB super 容量（仅需重刷 super.img）。
- [外部内核/U-Boot 目录不在仓库树，换机器或新检出后缺失] → 保留钩子的跳过与提示逻辑；在文档中明确前置条件，必要时后续将内核对齐到 Lineage kernel platform 或补充同步说明（非本次范围）。
- [上游 Lineage 分支更新导致补丁上下文漂移] → `post-sync` 继续使用严格应用检查与临时 index 幂等逻辑，补丁重放失败显式报错；每次同步后按补丁验证流程确认。

## Migration Plan

1. 确认仓库接入：核对本地 manifest、`repo sync` 后软链接与补丁重放结果，先验证三大仓库补丁干净应用。
2. 产品配置改造：新增 LineageOS 产品入口与继承顺序，调整 locale 顺序；在 `BoardConfig.mk` 补齐预编译内核变量与 `BOARD_USES_FULL_RECOVERY_IMAGE := false`。
3. 补丁重基：完成 `v4l2_codec2` 补丁在新基线上的移植，验证 `system/cros-codecs` 补丁；确保 `post-sync` 幂等。
4. Recovery UI 适配：按 Lineage API 重写 `recovery_ui.cpp`，确保模块可被 recovery 链接。
5. 构建验证（由用户执行）：`source build/envsetup.sh && lunch lineage_orangepi_3b cp2a userdebug`，构建 boot/vendor_boot/dtbo/super 及 recovery 资源目标；检查分区体积、VINTF、SELinux 与补丁应用日志。
6. 设备回归（设备就绪后由用户执行）：按既有 `device/*` 规格验证开机、显示、触控、音频、WiFi/蓝牙、相机、编解码、GPU、TEE、USB、以太网、加密、recovery 与 fastbootd。
7. 回退策略：所有设备改动均在 `vendor/6xyun` 仓库内，按提交粒度回退；上游仓库始终保持干净，回退后重新执行 `post-sync` 即可恢复补丁或回到未迁移基线。
