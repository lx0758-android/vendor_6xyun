# Tasks

## 1. 仓库接入与钩子

- [x] 1.1 核对 `.repo/local_manifests/6xyun.xml` 已正确挂载 `vendor/6xyun` 与 `system/cros-codecs`，并验证 `repo list` 或 manifest 解析输出包含两个项目、`system/cros-codecs` 目录可检出
- [x] 1.2 验证 `post-sync` 钩子可建立 `kernel-6.18` 与 `u-boot` 根目录软链接，且外部目录缺失时跳过并提示而不中断；验证 `readlink -f kernel-6.18 u-boot` 指向预期目录
- [x] 1.3 运行 `python3 vendor/6xyun/.hook/patches.py`（并重复一次）验证补丁重放幂等，输出显示已应用或成功且无失败项；确认 `vendorsetup.sh`/构建前补丁状态说明与实际流程一致
- [x] 1.4 更新或补充 `vendor/6xyun/.root/AGENTS.md` 或相关说明中关于 LineageOS 外部内核/U-Boot 目录前置条件的描述，并验证文档所述路径与实际工作区一致

## 2. LineageOS 产品与构建配置

- [x] 2.1 将 `vendor/6xyun/product/orangepi_3b/ProductConfig.mk` 改造为 LineageOS 产品入口，继承 `core_64_bit`、非蜂窝 64 位基础、`generic_ramdisk` 与 `vendor/lineage/config/common_full_tablet_wifionly.mk`，设置 `PRODUCT_NAME := lineage_orangepi_3b`、`PRODUCT_DEVICE := orangepi_3b` 并更新 `AndroidProducts.mk`；验证 `lunch lineage_orangepi_3b cp2a userdebug`（或 `lineage_orangepi_3b-cp2a-userdebug`）可被解析且 eng/userdebug/user 变体均存在
- [x] 2.2 调整产品配置继承顺序，将 `PRODUCT_LOCALES` 的 `zh_CN` 前置与 `persist.sys.timezone=Asia/Shanghai` 放在 LineageOS 公共配置之后，同时保留产品品牌、型号、制造商、Dalvik 堆、日志、TEE、硬件包等既有配置；验证导出产品变量中默认语言与时区、产品身份均符合规格
- [x] 2.3 修改 `BoardConfig.mk` 增加 `BOARD_KERNEL_IMAGE_NAME := Image` 与 `TARGET_PREBUILT_KERNEL := $(KERNEL_DIR)/Image`，并消除与 `PRODUCT_COPY_FILES += $(KERNEL_DIR)/Image:kernel` 的重复规则；验证构建系统解析不再报 `BOARD_KERNEL_IMAGE_NAME not defined` 且 `INSTALLED_KERNEL_TARGET` 来源为内核发布目录的 Image
- [x] 2.4 在 `BoardConfig.mk` 显式设置 `BOARD_USES_FULL_RECOVERY_IMAGE := false`，保留 `BOARD_MOVE_RECOVERY_RESOURCES_TO_VENDOR_BOOT := true`、`BOARD_BOOT_HEADER_VERSION := 4`、DTB/DTBO 与模块配置；验证板级配置导出值与设计一致且不会生成独立 recovery 镜像配置
- [x] 2.5 核对 `PRODUCT_PACKAGE_OVERLAYS`、设备 release config map、`VENDOR_SECURITY_PATCH` 兜底值与 Lineage 公共配置的兼容性；用 `out/release-config`（或当前工作区可用 host 工具）同时加载 `build/release`、`vendor/lineage/release` 与设备 map，验证 `cp2a` 下 Taskbar 相关 aconfig 值与 Lineage 值集均存在且无解析错误

## 3. 上游补丁重基与验证

- [x] 3.1 在临时 worktree 中依次应用 `external/drm_hwcomposer`、`external/minigbm`、`hardware/interfaces` 的全部设备补丁，验证全部应用成功且 `diff -ru`（排除 `.git`）与预期工作区一致
- [x] 3.2 以 LineageOS `external/v4l2_codec2` fork 当前 HEAD 为基线，重基设备编码器补丁（RGBA 输入、HEVC 组件、plane size、AVC level 5.2、AFBC 输入、surface 重协商、设备枚举上限与 qbuf 日志），评估并避免与 Lineage 已有 RGBA、HEVC level 与 AIDL 迁移提交重复；验证全部补丁按序应用、`patches.py` 幂等且临时 worktree diff 与验证状态一致
- [x] 3.3 确认 `system/cros-codecs` 已检出并在其当前 `main` 基线上按序验证 14 个设备补丁，必要时记录固定 commit 或更新补丁说明；验证临时 worktree 顺序应用无冲突且 diff 与验证工作区一致
- [x] 3.4 更新 `vendor/6xyun/source/patches/README.md` 中受影响的仓库列表、验证说明与重基说明，并验证文档中的验证命令可在新补丁集合上通过

## 4. Recovery UI 适配

- [x] 4.1 按 LineageOS `bootable/recovery/recovery_ui/include/recovery_ui/screen_ui.h` 的 `ScreenRecoveryUI()`、`TextMenu(bool wrappable, size_t max_length, ...)`、`SetMenuHeight` 等 API 重写 `vendor/6xyun/source/bootable/recovery/recovery_ui.cpp`，保留 800x480 下的标题收敛与菜单可达/滚动目标；验证代码中所有类签名、构造参数与虚函数均与 Lineage 头文件一致
- [x] 4.2 保留 `TARGET_RECOVERY_UI_LIB := librecovery_ui_orangepi_3b`、`TARGET_RECOVERY_PIXEL_FORMAT := BGRA_8888` 与模块 `Android.bp` 静态库配置；验证 recovery 目标引用该 UI 库且模块名解析无变化
- [x] 4.3 由用户在 LineageOS 环境中编译 recovery 相关目标，确认 `librecovery_ui_orangepi_3b` 与 recovery/fastbootd 构建通过且产物仍只进入 vendor_boot

## 5. 构建与镜像产物验证

- [x] 5.1 由用户执行 `source build/envsetup.sh && lunch lineage_orangepi_3b cp2a userdebug` 后构建 boot、vendor_boot、dtbo 与 super 相关目标，验证构建成功且 boot 头部版本为 4、命令行与 bootconfig 参数存在、vendor_boot 含模块与设备树、dtbo 含 v1.1/v2.1 两个条目、无 `recovery.img`
- [x] 5.2 验证 super 内 system/vendor/product 镜像总和不超过 `BOARD_DEFAULT_DYNAMIC_PARTITIONS_SIZE`；若超限则按既有 super 容量余量调整组尺寸并重新验证构建通过且镜像未超出 super 分区
- [x] 5.3 检查构建产物中 SELinux 预编译策略、VINTF 清单/兼容矩阵、产品属性（`ro.product.*`、`ro.lineage.*`、默认语言与时区）以及补丁应用后的库/二进制均已安装到位

## 6. 设备回归

- [x] 6.1 由用户刷机后验证系统可正常开机进入桌面，核心系统服务无崩溃，默认语言为简体中文（中国）、默认时区为 `Asia/Shanghai`
- [ ] 6.2 由用户按既有设备规格回归显示与触控、音频、WiFi/蓝牙、相机、硬件编解码（H.264/HEVC、RGBA 输入、AFBC 直出）、GPU/Vulkan、电源与健康、TEE/数据加密、USB gadget 与有线以太网，验证能力与既有 AOSP 17 适配等价
- [ ] 6.3 由用户验证 recovery 界面在 800x480 下全部菜单可达、标题不溢出、按键/触控操作正常，fastbootd 可被主机枚举并刷写逻辑分区，且设备不存在独立 recovery 分区
- [ ] 6.4 由用户验证 LineageOS 导航模式、Taskbar、Doze/双击唤醒等设备 overlay 与 aconfig 行为符合预期，且未与 LineageOS 默认资源产生冲突

## 7. 多媒体基准测试

- [x] 7.1 执行 TC-ENV-01、TC-ENV-02：记录构建变体、设备节点、服务状态、调试工具与调试开关原值；准备并校验 H.264/HEVC 1080p30、4K30、HEVC Main10 1080p30/4K30 素材与软件解码对照基线
- [ ] 7.2 执行 TC-CAM-01～TC-CAM-05：相机枚举与 media 拓扑、V4L2 1080p30/5MP 出流、HAL 会话帧率与 RGA 路径、Aperture CameraX 预览与 5MP JPEG 拍照、连续开关 20 次与异常恢复
- [x] 7.3 执行 TC-ENC-01～TC-ENC-03：编码器枚举与能力清单（profile/level/4K 块率）、H.264/HEVC 1080p 与 4K 组件选择和实测帧率、RGBA/线性/AFBC 输入路径与 CPU 占用
- [ ] 7.4 执行 TC-DEC-01～TC-DEC-04：解码器枚举与能力清单、H.264/HEVC 1080p 与 4K 播放及 `debug.rkvdec.c2.profile` 统计、HEVC Main10 路径与边界、直出/AFBC/线性/CPU 对照
- [ ] 7.5 执行 TC-DEC-05、TC-DEC-06、TC-FB-01：编解码并发与 10 分钟长稳、挂起恢复、AFBC 探针与显示平面归属、硬件编码/解码失败回退及相机 provider 故障恢复，汇总命令证据与辅助效果并判定通过/失败/阻塞

> 2026-12-22 用户决定：多媒体基准测试剩余未执行项（TC-CAM-05、TC-DEC-05、TC-DEC-06、TC-FB-01 及关闭硬件/开关对照子项）本轮跳过，未验证项不勾选。

## Workflow follow-up

- 实现并验证完成后归档该变更，把 `device/lineage-integration` 新能力与 `device/product-definition` 修改同步到主规格。
- 如后续决定将设备树拆分为 `device/xunlong/orangepi_3b` 与 `vendor/xunlong`，另建独立变更评估路径迁移与引用重写。
