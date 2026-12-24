#
# OrangePi-3B (RK3566) 设备与 LineageOS 24.0 产品配置
#
# 继承关系：AOSP 64 位基础与非蜂窝整机基础 -> 设备配置与 TEE -> LineageOS
# 面向 WiFi-only 平板的公共产品配置 -> 产品标识与出厂区域默认值。
#

$(call inherit-product, $(SRC_TARGET_DIR)/product/core_64_bit.mk)
$(call inherit-product, $(SRC_TARGET_DIR)/product/full_base.mk)
$(call inherit-product, $(SRC_TARGET_DIR)/product/generic_ramdisk.mk)

# TEE 栈（tee-supplicant、KeyMint TA/HAL）统一由 vendor/6xyun/source/tee/tee.mk 安装。
$(call inherit-product, vendor/6xyun/source/tee/tee.mk)

# Dalvik 堆参数：不声明时运行时兜底只有 -Xms 4m / -Xmx 16m，系统服务必崩。
# growth 取 2/4 GiB 通用档 192m；minfree/maxfree/利用率沿用 ART 默认量级，避免大块分配频繁 GC。
PRODUCT_VENDOR_PROPERTIES += \
    dalvik.vm.heapstartsize?=8m \
    dalvik.vm.heapgrowthlimit?=192m \
    dalvik.vm.heapsize?=512m \
    dalvik.vm.heaptargetutilization?=0.6 \
    dalvik.vm.heapminfree?=2m \
    dalvik.vm.heapmaxfree?=32m

# ---------------------------------------------------------------------------
# 持久化日志（logcatd）
#
# 默认打开 logd 的存档日志：logcatd 以 logd 用户运行，把 all 缓冲区持续写入
# /data/misc/logd/logcat 并按大小轮转，重启后仍可回溯。用于偶发问题（卡死、
# 服务被杀）事后分析，不再依赖复现时抓 logcat。
#
#   persist.logd.logpersistd            logcatd 表示启用存档
#   persist.logd.logpersistd.buffer     要归档的缓冲区，all = main/system/crash 等
#   persist.logd.logpersistd.size       保留的轮转文件数
#   persist.logd.logpersistd.rotate_kbytes 单个文件大小（KB）
#
# 当前保留 8 x 4 MiB ≈ 32 MiB。日志量大的调试阶段可运行
#   setprop persist.logd.logpersistd.size 32
# 临时关闭：setprop persist.logd.logpersistd ""（关闭后 logcatd 停止）
# 查看存档：adb shell su 0 logpersist.cat
# 或直接读文件：adb shell su 0 cat /data/misc/logd/logcat
# ---------------------------------------------------------------------------
PRODUCT_VENDOR_PROPERTIES += \
    persist.logd.logpersistd=logcatd \
    persist.logd.logpersistd.buffer=all \
    persist.logd.logpersistd.size=8 \
    persist.logd.logpersistd.rotate_kbytes=4096

# ---------------------------------------------------------------------------
# 无线能力产品开关
# ---------------------------------------------------------------------------
# 板载 UWE5622 提供真实 WiFi/蓝牙。模拟射频（mac80211_hwsim + goldfish
# WiFi HAL）只保留为诊断回退，默认关闭。
#   ORANGEPI_WIFI_SIMULATED=true 时切回模拟栈（BoardConfig.mk 与内核模块
#   加载清单都跟随该开关）。
# 本文件先于 BoardConfig.mk 解析，因此开关在这里定义、在 BoardConfig 读取。
ORANGEPI_WIFI_SIMULATED ?= false

# ---------------------------------------------------------------------------
# 镜像产物开关
# ---------------------------------------------------------------------------
PRODUCT_BUILD_BOOT_IMAGE := true
PRODUCT_BUILD_DTBO_IMAGE := true
PRODUCT_BUILD_SYSTEM_IMAGE := true
PRODUCT_BUILD_VENDOR_IMAGE := true
PRODUCT_BUILD_PRODUCT_IMAGE := true
# 不生成真实 userdata 镜像：userdata.img 由
# vendor/6xyun/product/common/build/BuildUserdataImage.mk 生成全零稀疏占位镜像，
# 刷入后触发首次启动按存储实际容量格式化 /data。
PRODUCT_BUILD_USERDATA_IMAGE := false

# 不启用镜像校验：不生成校验镜像（分区空置）
PRODUCT_BUILD_VBMETA_IMAGE := false

# ---------------------------------------------------------------------------
# 动态分区
# ---------------------------------------------------------------------------
PRODUCT_BUILD_SUPER_PARTITION := true
PRODUCT_USE_DYNAMIC_PARTITIONS := true
PRODUCT_USE_DYNAMIC_PARTITION_SIZE := true

# ---------------------------------------------------------------------------
# 恢复能力：资源打包进厂商启动镜像，另提供 fastbootd 用于动态分区更新
#
# 只放 fastbootd 不够：init 用 /system/bin/recovery 是否存在判定恢复模式
# （system/core/init/util.cpp:673），而 fastbootd 由恢复环境的 init.rc 在
# sys.usb.config=fastboot 时启动（bootable/recovery/etc/init.rc:138）。
# 本产品没有继承 base_vendor.mk，因此这里显式补齐恢复环境所需的包与属性。
# 恢复资源经 BOARD_MOVE_RECOVERY_RESOURCES_TO_VENDOR_BOOT 打进 vendor_boot。
# ---------------------------------------------------------------------------
PRODUCT_PACKAGES += \
    recovery \
    fastbootd \
    adbd.recovery \
    linker.recovery \
    cgroups.recovery.json \
    ld.config.recovery.txt \
    servicemanager.recovery \
    init_second_stage.recovery \
    shell_and_utilities_recovery

# 恢复环境的 USB 标识（取值同 base_vendor.mk 的 AOSP 默认值）。
# 缺失时 bootable/recovery/etc/init.rc 会向 configfs 写入空的 idVendor/idProduct，
# 主机无法枚举到 fastbootd。
PRODUCT_VENDOR_PROPERTIES += \
    ro.recovery.usb.vid=18D1 \
    ro.recovery.usb.adb.pid=D001 \
    ro.recovery.usb.fastboot.pid=4EE0

# ---------------------------------------------------------------------------
# 资源 overlay
# ---------------------------------------------------------------------------
# 设计规格：本机常供电，空闲时不进入系统挂起；同时启用 Doze 收敛后台活动。
PRODUCT_PACKAGE_OVERLAYS += vendor/6xyun/product/orangepi_3b/overlay

# ---------------------------------------------------------------------------
# 发布配置（aconfig release config）
# ---------------------------------------------------------------------------
# 产品树位于 vendor/6xyun/product/<board>/release，超出 AOSP release_config.mk
# 中 vendor/*/*/release 的通配深度，必须显式登记；否则该 map 不会参与构建，
# cp2a 的值集（如 Taskbar 相关 flag）会静默失效。
PRODUCT_RELEASE_CONFIG_MAPS += \
    $(wildcard vendor/6xyun/product/orangepi_3b/release/release_config_map.textproto)

# ---------------------------------------------------------------------------
# SELinux 与硬件接口清单
# ---------------------------------------------------------------------------
PRODUCT_PACKAGES += \
    selinux_policy_nonsystem \
    precompiled_sepolicy \
    precompiled_sepolicy.plat_sepolicy_and_mapping.sha256 \
    precompiled_sepolicy.system_ext_sepolicy_and_mapping.sha256 \
    precompiled_sepolicy.product_sepolicy_and_mapping.sha256

PRODUCT_PACKAGES += \
    vendor_compatibility_matrix.xml

# ---------------------------------------------------------------------------
# 挂载表：恢复、首阶段 ramdisk 与厂商分区三处
# ---------------------------------------------------------------------------
PRODUCT_COPY_FILES += \
    vendor/6xyun/product/orangepi_3b/etc/fstab.orangepi_3b:$(TARGET_COPY_OUT_RECOVERY)/root/first_stage_ramdisk/fstab.orangepi_3b \
    vendor/6xyun/product/orangepi_3b/etc/fstab.orangepi_3b:$(TARGET_COPY_OUT_VENDOR_RAMDISK)/first_stage_ramdisk/fstab.orangepi_3b \
    vendor/6xyun/product/orangepi_3b/etc/fstab.orangepi_3b:$(TARGET_COPY_OUT_VENDOR)/etc/fstab.orangepi_3b

# ---------------------------------------------------------------------------
# 初始化脚本
# ---------------------------------------------------------------------------
PRODUCT_COPY_FILES += \
    vendor/6xyun/product/orangepi_3b/init/init.orangepi_3b.rc:$(TARGET_COPY_OUT_VENDOR)/etc/init/init.orangepi_3b.rc

# ---------------------------------------------------------------------------
# 图形栈：DRM/KMS 合成器 + minigbm + Mesa Panfrost；ANGLE/SwiftShader 保留为回退
# ---------------------------------------------------------------------------
PRODUCT_PACKAGES += \
    com.android.hardware.graphics.composer.drm_hwcomposer \
    gralloc.minigbm \
    android.hardware.graphics.allocator-service.minigbm \
    mapper.minigbm

# Mesa Panfrost 预编译库（vendor/6xyun/source/prebuilts/gpu/mesa）
PRODUCT_PACKAGES += \
    libEGL_mesa \
    libGLESv1_CM_mesa \
    libGLESv2_mesa \
    libgallium_dri

# 两个 Vulkan 后端都进镜像：默认后端由 PRODUCT_VULKAN_TYPE 决定，
# 但 vulkan.pastel.so 也保留，便于在设备上 remount 改 ro.hardware.vulkan 后直接切换，
# 不必为了回退重新构建。
PRODUCT_PACKAGES += \
    vulkan.panfrost \
    vulkan.pastel

# Vulkan 冒烟测试（/vendor/bin/panvk_smoke）：Vulkan 1.0 离屏 clear + copy + 回读校验。
# 用于 task 2.12 验收，也可以对 pastel 跑同样的用例做对照。
PRODUCT_PACKAGES += \
    panvk_smoke

# 软件渲染需要可执行内存映射（回退路径仍使用 SwiftShader）
PRODUCT_REQUIRES_INSECURE_EXECMEM_FOR_SWIFTSHADER := true

# Mesa 26.1 把 Bifrost（arch 6/7）上的 PanVK 标为“未充分测试”：
# panvk_physical_device_init() 在 arch 6/7 时检查 PAN_I_WANT_A_BROKEN_VULKAN_DRIVER，
# 未设置就直接返回 VK_ERROR_INCOMPATIBLE_DRIVER，物理设备被当成不兼容设备跳过，
# 表现为 cmd gpu vkjson 的 devices 为空（instance 创建正常，也没有 dlopen 报错）。
# G52 是 arch 7，所以使用 panfrost 时必须带上该开关。
# Android 上 Mesa 的 os_get_option() 在环境变量缺失时回落到属性：变量名转小写、
# '_' 换成 '.'、再加 "debug." 前缀，即
#   PAN_I_WANT_A_BROKEN_VULKAN_DRIVER -> debug.mesa.pan.i.want.a.broken.vulkan.driver
# 用属性交付而不是改 external/mesa3d。该开关与当前选的后端无关、始终注入，
# 这样 remount 切到 panfrost 时不需要再补属性；选 pastel 时它只是一个不生效的选项。
PRODUCT_VENDOR_PROPERTIES += debug.mesa.pan.i.want.a.broken.vulkan.driver=1

# 图形后端类型（构建期选择）。ro.hardware.egl / ro.hardware.vulkan 都是只读属性，
# 回退必须重新构建并刷写 vendor，不能在运行期 setprop 切换。
#   EGL 类型:    mesa（默认，Mesa Panfrost GLES）
#                angle（回退，ANGLE + SwiftShader Vulkan）
#   Vulkan 类型: panfrost（默认，Mesa PanVK 硬件实现，已通过 panvk_smoke）
#                pastel（回退，SwiftShader 软件实现）
# 用法示例：
#   m vendorimage PRODUCT_EGL_TYPE=angle
#   m vendorimage PRODUCT_VULKAN_TYPE=pastel
PRODUCT_EGL_TYPE ?= mesa
PRODUCT_VULKAN_TYPE ?= panfrost
# ro.hardware.gralloc 是 gralloc0 的查找入口。Mesa 的 u_gralloc 通过
# hw_get_module("gralloc") 读取 DRM fourcc/stride/offset/modifier；找不到模块时
# 退化为 fallback（只支持 RGBA），日志为
# "No gralloc hwmodule detected (video buffers won't be supported)"，NV12/YV12
# 缓冲无法交给 GPU。minigbm 的 gralloc0 模块文件是 gralloc.minigbm.so，
# 必须由该属性指向它，Mesa 才会使用其中的 "CrOS Gralloc" 实现。
PRODUCT_VENDOR_PROPERTIES += \
    ro.hardware.gralloc=minigbm \
    ro.hardware.egl=$(PRODUCT_EGL_TYPE) \
    ro.hardware.vulkan=$(PRODUCT_VULKAN_TYPE)

PRODUCT_PROPERTY_OVERRIDES += \
    ro.opengles.version=196609 \
    ro.sf.lcd_density=120

# 7 寸 800x480 面板的 per-display 密度。display_port_<n> 的 n 必须与
# `dumpsys SurfaceFlinger --display-id` 中 DSI 的 port 一致；不一致时
# 重命名该文件。ro.sf.lcd_density 只作为内部屏回退。
# 密度取 120：800x480px 对应 1067x640dp，可触发平板风格布局（如设置），
# 同时为小屏上的相机、Launcher 留出更多布局空间。
PRODUCT_COPY_FILES += \
    vendor/6xyun/product/orangepi_3b/etc/displayconfig/display_port_0.xml:$(TARGET_COPY_OUT_VENDOR)/etc/displayconfig/display_port_0.xml

# Panfrost 提供 GLES 3.1；同时声明 Android Extension Pack 特性
PRODUCT_COPY_FILES += \
    frameworks/native/data/etc/android.hardware.opengles.aep.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.opengles.aep.xml

# 安全锁屏（PIN/Pattern/Password）。
# LockSettingsService 用 PackageManager.FEATURE_SECURE_LOCK_SCREEN 初始化
# mHasSecureLockScreen；缺失时它会拒绝设置安全凭据，Settings 里也没有可用的锁屏方式。
PRODUCT_COPY_FILES += \
    frameworks/native/data/etc/android.software.secure_lock_screen.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.software.secure_lock_screen.xml

# Vulkan 标准特性声明。第三方检测工具（AIDA64、Device Info HW 等）判断设备
# 是否支持 Vulkan 时，先通过 PackageManager 查这三个 feature；缺失时会直接
# 显示“不支持 Vulkan”，并不会去 dlopen 驱动。文件名必须用无版本号的固定名。
# 版本取 1.0.3：PanVK 在 Bifrost（G52/arch7）上只报 Vulkan 1.0（apiVersion
# 1.0.346），声明 1.1 会让 HWUI 尝试 skiavk 并直接 abort。level 同取最低的 0，
# 因为 PanVK 在该 GPU 上非 conformant。compute 需物理设备存在 COMPUTE 队列，
# 可用 `cmd gpu vkjson` 的 queueFamilies 确认；不支持时删掉 compute 那一行。
PRODUCT_COPY_FILES += \
    frameworks/native/data/etc/android.hardware.vulkan.version-1_0_3.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.vulkan.version.xml \
    frameworks/native/data/etc/android.hardware.vulkan.level-0.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.vulkan.level.xml \
    frameworks/native/data/etc/android.hardware.vulkan.compute-0.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.vulkan.compute.xml

# ---------------------------------------------------------------------------
# 音频栈：AIDL 服务 + 新版策略配置（无声卡驱动，仅占位）
# ---------------------------------------------------------------------------
PRODUCT_PACKAGES += \
    com.android.hardware.audio \
    audio-route-setup

# AIDL ALSA HAL 的 primary 声卡默认写死 card0/device0（补丁见
# source/patches/aosp/hardware/interfaces/0001-audio-primary-alsa-card-configurable.patch）。
# 本板 HDMI 音频先注册为 card0，板载模拟 codec 是 card1，且内建麦克风的端口
# 地址会被 HAL 改写成 "bottom" 后回落到默认值，因此必须显式注入实际卡号，
# 否则采集会打开 HDMI 声卡（只有 playback）并报 -ENOSYS。
# 无 sensor 时 provider 需要隐藏 camera 0：按 subdev 名判断模组是否存在，
# 名字通过产品配置注入（逗号分隔），避免 HAL 写死具体 sensor。
PRODUCT_VENDOR_PROPERTIES += ro.vendor.camera.sensor_subdev_names=ov5647

PRODUCT_VENDOR_PROPERTIES += \
    ro.vendor.audio.primary.card=1 \
    ro.vendor.audio.primary.device=0

# 编解码器只注册 AIDL 服务，默认发现方式会导致编码器列表为空
PRODUCT_VENDOR_PROPERTIES += media.c2.hal.selection=aidl

# 硬件 H.264 编码：rkvenc(VEPU540) 的 AIDL Codec2 组件商店 + 编解码器清单。
# 只注册 c2.v4l2.avc.encoder，软件编解码器仍由 APEX 提供。
PRODUCT_PACKAGES += \
    android.hardware.media.c2-service-6xyun \
    media_codecs_c2_6xyun

# /dev/video* 默认 0600 root root，编码服务以 mediacodec 用户运行，
# 需要 camera 组读写权限才能打开 rkvenc 的 M2M 节点。
PRODUCT_COPY_FILES += \
    vendor/6xyun/product/orangepi_3b/etc/ueventd.rc:$(TARGET_COPY_OUT_VENDOR)/etc/ueventd.rc

# Rockchip 3A server：ISP 的 AE/AWB/AGC 参数下发与统计回读。
# 源码：vendor/6xyun/source/hardware/camera/rkaiq/hal_interface2.0/rkaiq_3A_server/
PRODUCT_PACKAGES += \
    rkaiq_3A_server
# 注：camera provider 改为自研 HAL（design D12/D13）。
#
# 自研 AIDL camera HAL（P1：单流 NV12 预览）
# 源码：vendor/6xyun/source/hardware/camera/hal/
PRODUCT_PACKAGES += \
    android.hardware.camera.provider-service.6xyun

# 3A IQ 与启动脚本。
# IQ 来源：radxa rockchip-iqfiles-rk356x 的 ov5647_rpi-camera-v1p3_default.json，
# 按 DTS 的 module/lens 命名（LMM248 / YXC-M804A2）安装；rkaiq 按文件名匹配加载。
PRODUCT_COPY_FILES += \
    vendor/6xyun/product/orangepi_3b/etc/camera/rkisp2/ov5647_LMM248_YXC-M804A2.json:$(TARGET_COPY_OUT_VENDOR)/etc/camera/rkisp2/ov5647_LMM248_YXC-M804A2.json \
    vendor/6xyun/product/orangepi_3b/init/init.orangepi_3b.camera.rc:$(TARGET_COPY_OUT_VENDOR)/etc/init/init.orangepi_3b.camera.rc

# V4L2 媒体节点排障工具，只在 eng / userdebug 安装（PRODUCT_PACKAGES_DEBUG
# 由 main.mk 按 debug tag 注入，user 版本不打包）。
#
# 三者都是静态可执行文件，不依赖额外共享库，既随镜像装到 /system/bin，
# 也可以直接取 out/.../obj/EXECUTABLES/*_intermediates/ 下的产物 adb push 到
# /data/local/tmp 使用。解码/编码 bring-up 需要枚举格式、跑 compliance、看
# media controller 拓扑，光靠 dmesg 判断不了驱动到底注册了什么能力。
PRODUCT_PACKAGES_DEBUG += \
    v4l2-ctl_static \
    media-ctl_static \
    v4l2-compliance_static

# cros-codecs 的命令行解码器（见 source/patches/aosp/system/cros-codecs/0003）。
#
# 必须是 vendor 变体并装在 /vendor/bin：Soong 的 Rust 默认按 dylib 链接，
# ccdec 的 DT_NEEDED 里有 libargh.dylib.so、libcros_codecs.dylib.so 等一串
# 只有 vendor 变体的库，而 /data/local/tmp 走 default linker namespace，
# 检索路径里没有 /vendor/lib64，push 过去直接报 CANNOT LINK EXECUTABLE
# （LD_LIBRARY_PATH 也会被 default namespace 过滤掉，指不过去）。
# 由镜像安装到 /vendor/bin 时走 vendor namespace，依赖自然可见。
PRODUCT_PACKAGES_DEBUG += \
    ccdec_vendor

# NV15/AFBC 零拷贝直出探针（Phase 0/1/2 验证用）。
# 都是 vendor 可执行文件：从 /vendor/bin 运行才能加载 vendor 变体的 libgbm；
# 放进 PRODUCT_PACKAGES_DEBUG 后，m vendorimage 会连带重建 vendor libgbm。
# afbc_yuv_decode_scanout_test 依赖 vendor 的 libgbm/libdrm 与 librkvdec_shim，
# 同样必须装进镜像，避免每次 remount + push。
PRODUCT_PACKAGES_DEBUG += \
    nv15_scanout_test \
    nv15_decode_scanout_test \
    afbc_scanout_test \
    afbc_yuv_decode_scanout_test \
    afbc_encode_test \
    afbc_transcode_test \
    afbc_yuv_decode_scanout_test \
    afbc_rgb_encode_test

# 软件编解码器跑在 APEX 里，不提供 HAL 输入面；不切到 AIDL 图形缓冲源时，
# 创建编码输入面会因取不到输入面而空指针崩溃（投屏/录屏必现）。
PRODUCT_VENDOR_PROPERTIES += debug.stagefright.c2inputsurface=-1

# RK3566 只有一个能扫描 AFBC 的 Cluster 平面。视频（YUV AFBC 不能被 GPU
# 采样）和 UI（RGB AFBC）同时申请时会抢同一个平面，TestComposition 反复
# 失败后整帧回退 client，视频失去 AFBC 直出。默认让视频独占 Cluster、UI
# 走线性（Esmart/client target），视频 4K60 才能稳定直出。需要纯 UI 的
# AFBC 收益时，可临时 setprop 为 0（单 UI 场景）。
PRODUCT_VENDOR_PROPERTIES += debug.rkvdec.c2.afbc_ui_linear=1

# 视频解码 AFBC 直出（零拷贝）。显式产品化，避免依赖代码默认值变化。
PRODUCT_VENDOR_PROPERTIES += \
    debug.rkvdec.c2.afbc=1 \
    debug.rkvdec.c2.direct=1

PRODUCT_COPY_FILES += \
    vendor/6xyun/product/orangepi_3b/etc/audio_policy_configuration.xml:$(TARGET_COPY_OUT_VENDOR)/etc/audio_policy_configuration.xml \
    vendor/6xyun/product/orangepi_3b/etc/audio/audio_route.conf:$(TARGET_COPY_OUT_VENDOR)/etc/audio/audio_route.conf \
    hardware/interfaces/audio/aidl/default/audio_effects_config.xml:$(TARGET_COPY_OUT_VENDOR)/etc/audio_effects_config.xml \
    frameworks/av/services/audiopolicy/config/bluetooth_audio_policy_configuration_7_0.xml:$(TARGET_COPY_OUT_VENDOR)/etc/bluetooth_audio_policy_configuration_7_0.xml \
    frameworks/av/services/audiopolicy/config/r_submix_audio_policy_configuration.xml:$(TARGET_COPY_OUT_VENDOR)/etc/r_submix_audio_policy_configuration.xml \
    frameworks/av/services/audiopolicy/config/usb_audio_policy_configuration.xml:$(TARGET_COPY_OUT_VENDOR)/etc/usb_audio_policy_configuration.xml \
    frameworks/av/services/audiopolicy/config/default_volume_tables.xml:$(TARGET_COPY_OUT_VENDOR)/etc/default_volume_tables.xml \
    frameworks/av/services/audiopolicy/config/audio_policy_volumes.xml:$(TARGET_COPY_OUT_VENDOR)/etc/audio_policy_volumes.xml

# ---------------------------------------------------------------------------
# 最小系统服务集：密钥、电源、健康
# 不提供启动槽位控制服务：单槽位且无 OTA，默认实现在无槽位后缀时启动即崩，
# 其 VINTF 声明会让 vold 的检查点探测无限等待，故整体不引入。
#
# KeyMint 走 OP-TEE：
#   - 原来的 com.android.hardware.keymint.rust_nonsecure 必须下线，
#     否则两个实现会争抢 IKeyMintDevice/default。
# ---------------------------------------------------------------------------
PRODUCT_PACKAGES += \
    android.hardware.power-service.6xyun \
    android.hardware.health-service.6xyun \
    android.hardware.lights-service.6xyun

# ---------------------------------------------------------------------------
# USB gadget
# ---------------------------------------------------------------------------
PRODUCT_COPY_FILES += \
    vendor/6xyun/product/orangepi_3b/init/init.orangepi_3b.usb.rc:$(TARGET_COPY_OUT_VENDOR)/etc/init/init.orangepi_3b.usb.rc

# ---------------------------------------------------------------------------
# 有线网络特性声明
# ---------------------------------------------------------------------------
PRODUCT_COPY_FILES += \
    frameworks/native/data/etc/android.hardware.ethernet.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.ethernet.xml

# ---------------------------------------------------------------------------
# 相机特性声明
#
# PackageManager 通过 /vendor/etc/permissions 判定设备是否具备相机。
# 本板只有一颗后置 OV5647，固定焦距、无闪光灯、无前摄，因此只声明
# android.hardware.camera 与 android.hardware.camera.any，不声明
# autofocus / flash / front，避免应用误判能力。
# ---------------------------------------------------------------------------
PRODUCT_COPY_FILES += \
    frameworks/native/data/etc/android.hardware.camera.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.camera.xml

# Camera1（API1）初始化依赖 MediaProfiles 的编码器能力推导录像尺寸；
# 缺少该文件时 MediaProfiles 退化为 352x288，API1 相机初始化会直接失败。
PRODUCT_COPY_FILES += \
    vendor/6xyun/product/orangepi_3b/etc/media_profiles_V1_0.xml:$(TARGET_COPY_OUT_VENDOR)/etc/media_profiles_V1_0.xml

# ---------------------------------------------------------------------------
# 无线：UWE5622 真实空口（WiFi + 蓝牙共用一颗芯片）
#
# 相关规格：openspec 的 device/wifi-stack 与 device/bluetooth-stack。
# 能力边界：2.4 GHz STA/AP；不提供 P2P/NAN/RTT，不声明对应特性。
#
# 特性声明是必需的，不只是"说明能力"：SystemServer 只在 FEATURE_WIFI 存在时
# 启动 WifiService（services/java/com/android/server/SystemServer.java:2254），
# 缺失时 Context.WIFI_SERVICE 为 null，Settings 的
# WifiVerboseLoggingPreferenceController.updateState() 会直接空引用崩溃。
# ---------------------------------------------------------------------------

# 固件：内核驱动从 /vendor/firmware 加载（内核命令行 firmware_class.path
# 与设备树 unisoc,btwf-file-name 都指向这里）。这些是厂商闭源二进制，
# 来源、版本与替换方法见 vendor/6xyun/source/prebuilts/firmware/README.md。
PRODUCT_COPY_FILES += \
    vendor/6xyun/source/prebuilts/firmware/wcnmodem.bin:$(TARGET_COPY_OUT_VENDOR)/firmware/wcnmodem.bin \
    vendor/6xyun/source/prebuilts/firmware/bt_configure_pskey.ini:$(TARGET_COPY_OUT_VENDOR)/firmware/bt_configure_pskey.ini \
    vendor/6xyun/source/prebuilts/firmware/bt_configure_rf.ini:$(TARGET_COPY_OUT_VENDOR)/firmware/bt_configure_rf.ini \
    vendor/6xyun/source/prebuilts/firmware/wifi_2355b001_1ant.ini:$(TARGET_COPY_OUT_VENDOR)/firmware/wifi_2355b001_1ant.ini

# WiFi：vendor HAL 由 BOARD_WLAN_DEVICE 选择。真实驱动模式链接
# vendor/6xyun/source/hardware/wifi 的 libwifi-hal-uni；模拟回退模式链接
# goldfish 的 libwifi-hal-emu，并额外打包虚拟射频创建工具。
PRODUCT_SOONG_NAMESPACES += vendor/6xyun/source/hardware/wifi

PRODUCT_PACKAGES += \
    com.android.hardware.wifi \
    wpa_supplicant \
    hostapd

ifeq ($(ORANGEPI_WIFI_SIMULATED),true)
PRODUCT_SOONG_NAMESPACES += device/generic/goldfish   # libwifi-hal-emu / lib_driver_cmd_simulated
PRODUCT_PACKAGES += mac80211_create_radios
else
# sprdwl_ng 的 probe 会立即下载 /vendor/firmware/wcnmodem.bin，不能放在
# init 首阶段（那时 /vendor 还没挂载）。模块由 post-fs-data 阶段的 insmod
# 从 vendor_boot ramdisk 加载；见 init/init.orangepi_3b.wifi.rc 与
# BoardConfig.mk 的模块清单说明。
PRODUCT_COPY_FILES += \
    vendor/6xyun/product/orangepi_3b/init/init.orangepi_3b.wifi.rc:$(TARGET_COPY_OUT_VENDOR)/etc/init/init.orangepi_3b.wifi.rc
endif

# wifi.interface 必须与运行期实际注册的接口名一致。UWE5622 驱动创建的
# 第一个 STA 接口是 wlan0；模拟回退时 hwsim 的第一个射频同样是 wlan0。
# 不声明 wifi.direct.interface —— 本阶段不提供 P2P，也不声明对应特性。
PRODUCT_VENDOR_PROPERTIES += \
    wifi.interface=wlan0

PRODUCT_COPY_FILES += \
    frameworks/native/data/etc/android.hardware.wifi.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.wifi.xml

# wpa_supplicant 全局配置。三项取值沿用 AOSP 通用推荐：关闭扫描 offload、
# wowlan 触发、ap_scan=1；UWE5622 是 nl80211 全功能驱动，不走 offload。
PRODUCT_COPY_FILES += \
    vendor/6xyun/product/orangepi_3b/etc/wifi/wpa_supplicant.conf:$(TARGET_COPY_OUT_VENDOR)/etc/wifi/wpa_supplicant.conf

# 联网校验地址覆盖。NetworkStack 默认探测 connectivitycheck.gstatic.com 与
# www.google.com，国内不可达，会让已连上的 WiFi 被误判为“无网络”。这些
# config_* 资源是 overlayable（policy product|system|vendor），用 product
# 分区的静态 RRO 覆盖；不要改 default_captive_portal_*（不属于 overlayable）。
PRODUCT_PACKAGES += \
    NetworkStackOverlay6xyun

# ---------------------------------------------------------------------------
# 蓝牙
#
# 控制器由 UWE5622 提供；HCI HAL 直接拥有 /dev/ttyBT0（H4），芯片的
# PSKEY/RF/使能由内核在 rfkill 上电路径完成（见 design.md D2/D3）。
#
# 蓝牙音频的 AIDL provider（android.hardware.bluetooth.audio-impl）已经由
# com.android.hardware.audio 以 shared_libs 方式链接并随 APEX 交付，这里
# 不再重复安装；只补 legacy hw 模块作为 HIDL 音频实现的回退。
# ---------------------------------------------------------------------------
PRODUCT_PACKAGES += \
    android.hardware.bluetooth-service.6xyun \
    audio.bluetooth.default

# HAL 打开的设备节点，可在不改 HAL 的情况下换路径。
PRODUCT_VENDOR_PROPERTIES += \
    vendor.ser.bt-uart=/dev/ttyBT0

# class_of_device：{SERVICE_CLASS, MAJOR_CLASS, MINOR_CLASS} 的十进制表示，
# "90,2,12" 即 0x5A/0x02/0x0C（手机/平板形态的常用默认值）。
# 两个 offload 开关显式关闭：本板没有厂商音频 offload 实现，A2DP/HFP/LE
# 全部走 AOSP 的软件编码通路。
# bluetooth.gd.start_timeout：框架等待 HAL initialize 的默认超时是 3s
# （packages/modules/Bluetooth/system/gd/hal/hci_hal_impl_android.cc），
# 首次使能要下载固件并做芯片初始化，放宽到 8s。
#
# 蓝牙 profile 开关：AOSP 不提供默认值，未设置时
# BluetoothProperties::isProfileXxxEnabled() 返回 nullopt，调用方一律
# orElse(false)，即 profile 默认全部关闭（见 system/libsysprop/srcs 生成的
# BluetoothProperties.sysprop.cpp）。设备配置如 device/linaro/hikey 的
# product.prop 也是显式打开。本机作为音频源端，需要：
#   a2dp.source      向耳机/音箱推流（A2DP Source，AVDTP PSM 0x0019）
#   avrcp.controller 读取耳机端的播放状态、发送控制命令
#   avrcp.target     允许耳机反向控制本机播放
#   hfp.ag           作为通话音频网关（HFP AG，RFCOMM）
# 缺失这些属性时，耳机侧发起的 AVDTP 连接会被协议栈以
# "Connection refused - PSM not supported" 拒绝，随后 L2CAP 因所有通道关闭
# 超时断开，表现为"能配对、连不上"。
PRODUCT_PROPERTY_OVERRIDES += \
    bluetooth.device.class_of_device=90,2,12 \
    bluetooth.gd.start_timeout=8000 \
    bluetooth.profile.a2dp.source.enabled=true \
    bluetooth.profile.avrcp.controller.enabled=true \
    bluetooth.profile.avrcp.target.enabled=true \
    bluetooth.profile.hfp.ag.enabled=true \
    persist.bluetooth.a2dp_offload.disabled=true \
    persist.bluetooth.leaudio_offload.disabled=true

PRODUCT_COPY_FILES += \
    frameworks/native/data/etc/android.hardware.bluetooth.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.bluetooth.xml \
    frameworks/native/data/etc/android.hardware.bluetooth_le.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.bluetooth_le.xml

# Launcher3 的 OseWidgetManager 在 OSE 信息更新时直接使用 AppWidgetManager；
# 未声明 android.software.app_widgets 时，SystemServiceRegistry 对
# APPWIDGET_SERVICE 返回 null，Launcher 会反复 NullPointerException 崩溃。
PRODUCT_COPY_FILES += \
    frameworks/native/data/etc/android.software.app_widgets.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.software.app_widgets.xml

# ---------------------------------------------------------------------------
# Soong 命名空间
#
# Soong 命名空间使用实际路径；所有厂商模块集中在 vendor/6xyun/source 之下。
# Make 层（PRODUCT_COPY_FILES、BOARD_SEPOLICY_DIRS 等）同样使用 vendor/6xyun/source。
#
# 这里列出的路径会把命名空间内的模块导出给 Make：Codec2 服务通过 required
# 引用 external/v4l2_codec2 的库，未导出时 Kati 会报 non-existent module。
# 注意 Soong 侧的跨命名空间依赖仍需各自的 soong_namespace imports 声明。
# ---------------------------------------------------------------------------
PRODUCT_SOONG_NAMESPACES += \
    vendor/6xyun/source \
    vendor/6xyun/source/hardware/media/codec2 \
    external/drm_hwcomposer \
    external/minigbm \
    external/swiftshader \
    external/v4l2_codec2

# ---------------------------------------------------------------------------
# LineageOS 公共产品配置与产品标识
# ---------------------------------------------------------------------------
# ---------------------------------------------------------------------------
# 调试版本（eng/userdebug）ADB 与串口控制台
#
# WITH_ADB_INSECURE 由 LineageOS 公共配置识别：
#   - ro.adb.secure=0：关闭 adbd 主机 RSA 授权，避免未授权无法调试；
#   - WITH_SU=true：按 LineageOS common.mk 的 Root 逻辑为非 user 版本安装 su；
#   - 同时不再设置 PRODUCT_NOT_DEBUGGABLE_IN_USERDEBUG，使 ro.debuggable=1，
#     AOSP init.rc 才会在 ro.debuggable=1 时启动 /dev/console 上的 console
#     shell；本板内核命令行最后绑定 console=ttyS2，因此串口可交互输入。
# user 版本不开启，保持安全默认（ro.adb.secure=1、ro.debuggable=0）。
#
# 出厂调试串口：eng/userdebug 默认启用 USB ADB（persist 属性，用户仍可在开发者选项中关闭）。
# user 版本保持系统默认（不默认开启调试）；AdbService 启动时会读取 persist.sys.usb.config
# 决定是否把 ADB 加入 USB functions。
# ---------------------------------------------------------------------------
ifneq ($(TARGET_BUILD_VARIANT),user)
# LineageOS 开发者选项自带 adb 启用 root 权限功能
# WITH_SU := true
WITH_ADB_INSECURE := true
PRODUCT_PROPERTY_OVERRIDES += persist.sys.usb.config=adb
endif

$(call inherit-product, vendor/lineage/config/common_full_tablet_wifionly.mk)

PRODUCT_NAME := lineage_orangepi_3b
PRODUCT_DEVICE := orangepi_3b
PRODUCT_BRAND := orangepi_3b
PRODUCT_MODEL := orangepi_3b
PRODUCT_MANUFACTURER := Xunlong
PRODUCT_CHARACTERISTICS := tablet

# ---------------------------------------------------------------------------
# 默认语言 / 地区 / 时区：中文（中国）
#
# 放在所有产品继承之后，确保 LineageOS 与基础产品片段不会覆盖出厂默认值。
#   PRODUCT_LOCALES 的第一项会被 gen_build_prop.py 写成 ro.product.locale
#   （zh_CN -> zh-CN）。Java 运行时 AndroidRuntime::readLocale() 在没有
#   persist.sys.locale 时按 ro.product.locale 初始化默认 Locale，因此首启
#   即为“中文（简体，中国）”。只把 zh_CN 前移到首位，保留完整语言集合。
#   SystemTimeZone 初始化时校验 persist.sys.timezone，非法才回落 GMT；
#   persist.* 在 /data/property 中已有的用户设置会覆盖这里的出厂默认值。
# ---------------------------------------------------------------------------
PRODUCT_LOCALES := zh_CN $(filter-out zh_CN,$(PRODUCT_LOCALES))

# LineageOS common.mk 通过 CUSTOM_LOCALES 追加额外语言，product_config.mk 会把
# 它们并入 PRODUCT_LOCALES，但合并前会打印一条 "Adding CUSTOM_LOCALES ..."。
# 这里提前并入，保持最终语言集合一致且不产生构建日志噪音。
PRODUCT_LOCALES += $(CUSTOM_LOCALES)

PRODUCT_PROPERTY_OVERRIDES += \
    persist.sys.timezone=Asia/Shanghai

# ---------------------------------------------------------------------------
# 预编译应用集成：Via 浏览器
#
# 模块定义：vendor/6xyun/source/apps/Via/Android.bp（android_app_import）
# 安装位置：/product/app/Via/Via.apk（product_specific: true）
# 签名：保留 APK 原始第三方签名（presigned: true）
#
# 覆盖自带浏览器：模块内声明 overrides: ["Jelly", "Browser2"]。若被覆盖的
# 模块同时出现在 PRODUCT_PACKAGES，构建系统会将其从安装列表移除，因此
# LineageOS 的 Jelly（org.lineageos.jelly）不会进入 /product 镜像，Via 成为
# 系统内唯一处理 http/https 的浏览器。
# 桌面默认浏览器图标见
# vendor/6xyun/product/orangepi_3b/overlay/packages/apps/Launcher3/res/xml/default_workspace_6x5.xml
# （保持 APP_BROWSER 隐式意图，运行时唯一匹配到 Via）。
# ---------------------------------------------------------------------------
PRODUCT_PACKAGES += \
    Via
