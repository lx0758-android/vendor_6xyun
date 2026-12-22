# OrangePi-3B (RK3566) 单板构建配置
#
# 设备形态：非 A/B、恢复资源置于 vendor_boot、不启用镜像校验。
# 本阶段不包含任何硬件服务（HAL），只负责分区、镜像与首阶段挂载。

# ---------------------------------------------------------------------------
# 平台与架构
# ---------------------------------------------------------------------------
TARGET_BOARD_PLATFORM := rk3566

TARGET_ARCH := arm64
TARGET_ARCH_VARIANT := armv8-a
TARGET_CPU_ABI := arm64-v8a
TARGET_CPU_ABI2 :=
TARGET_CPU_VARIANT := cortex-a55
TARGET_CPU_SMP := true

TARGET_2ND_ARCH := arm
TARGET_2ND_ARCH_VARIANT := armv8-2a
TARGET_2ND_CPU_ABI := armeabi-v7a
TARGET_2ND_CPU_ABI2 := armeabi
TARGET_2ND_CPU_VARIANT := cortex-a55

# ---------------------------------------------------------------------------
# 分区参数表（芯片平台 GPT 描述）
# ---------------------------------------------------------------------------
BOARD_BUILD_PARMETERS_TXT := true

# ---------------------------------------------------------------------------
# 引导程序产物
# ---------------------------------------------------------------------------
UBOOT_DIR := u-boot/build

# kmr_hal 启动时会校验 ro.vendor.build.security_patch 的 YYYY-MM-DD 格式。
# AOSP 的 VENDOR_SECURITY_PATCH 没有默认值，需要产品显式给出；优先跟随
# 平台安全补丁变量，BoardConfig 解析时该变量不一定已可用，因此兜底值
# 与 LineageOS cp2a 的 RELEASE_PLATFORM_SECURITY_PATCH（2026-12-01）对齐。
VENDOR_SECURITY_PATCH := $(if $(PLATFORM_SECURITY_PATCH),$(PLATFORM_SECURITY_PATCH),$(if $(RELEASE_PLATFORM_SECURITY_PATCH),$(RELEASE_PLATFORM_SECURITY_PATCH),2026-12-01))

PRODUCT_COPY_FILES += \
    $(UBOOT_DIR)/idbloader.img:idbloader.img \
    $(UBOOT_DIR)/u-boot.itb:u-boot.itb

# ---------------------------------------------------------------------------
# 非 A/B 形态
# ---------------------------------------------------------------------------
AB_OTA_UPDATER := false
# 通用产品基础配置会以 ?= 设置 AB_OTA_PARTITIONS，非 A/B 下必须显式清空，
# 否则与 AB_OTA_UPDATER=false 冲突（core/Makefile:6403）。
AB_OTA_PARTITIONS :=

# ---------------------------------------------------------------------------
# 启动镜像（版本 4 头部）
# ---------------------------------------------------------------------------
KERNEL_DIR := kernel-6.18/out/orangepi3b/dist

BOARD_BOOTIMAGE_PARTITION_SIZE := 67108864 # 64 MiB
# LineageOS 的 builder 会通过 vendor/lineage/build/tasks/kernel.mk 接入内核：
# 定义 TARGET_PREBUILT_KERNEL 与 BOARD_KERNEL_IMAGE_NAME 后走预编译分支，
# 由 INSTALLED_KERNEL_TARGET 规则生成 $(PRODUCT_OUT)/kernel；不再额外通过
# PRODUCT_COPY_FILES 复制内核，避免重复规则。
#
# 设备树位于 vendor/6xyun/... 时，kernel.mk 的 TARGET_AUTO_KDIR 只替换
# 开头的 device/，会回落到实际存在的产品目录并误判为存在内核源码树；显式
# 清空 TARGET_KERNEL_SOURCE 让预编译分支生效，不要求 TARGET_KERNEL_CONFIG。
TARGET_KERNEL_SOURCE :=
BOARD_KERNEL_IMAGE_NAME := Image
TARGET_PREBUILT_KERNEL := $(KERNEL_DIR)/Image
BOARD_USES_GENERIC_KERNEL_IMAGE := true
BOARD_BOOT_HEADER_VERSION := 4
BOARD_MKBOOTIMG_ARGS += --header_version $(BOARD_BOOT_HEADER_VERSION)

# ---------------------------------------------------------------------------
# 内核模块（随厂商启动镜像交付）
# ---------------------------------------------------------------------------
KERNEL_MODULES_DIR := $(KERNEL_DIR)
# 测试类模块引用白名单外的符号，Android 17 会拒绝加载并导致首阶段启动失败，
# 因此从模块清单与加载清单中一并剔除（load 条目带路径前缀，按整行匹配）。
KERNEL_MODULES_KOS := $(strip $(shell printf '%s\n' $(wildcard $(KERNEL_MODULES_DIR)/*.ko) | grep -vE 'test|kunit'))
KERNEL_MODULES_LOAD := $(strip $(shell grep -vE 'test|kunit' $(firstword $(wildcard $(KERNEL_MODULES_DIR)/modules.load) /dev/null)))

# 音频模块加载顺序
#
# 板载模拟声卡由 rk817 编解码器与 simple-card machine driver 组成。编解码器需要
# 先于 machine driver 注册，否则 simple-card 首次 probe 只能返回 -EPROBE_DEFER，
# 声卡注册被推迟到不确定的时刻，并让开机初期的音频请求落空。
#
# 注意：HDMI 声卡由设备树中的 hdmi-sound 节点使用同一个 simple-card machine
# driver 注册，两个声卡的编号因此在同一驱动内按设备树节点顺序分配，不由模块
# 加载顺序决定。产品音频策略中为两个输出显式声明了声卡地址，运行时必须用
# /proc/asound/cards 核对（见 openspec 变更 orangepi-3b-audio-bringup 的验证任务）。
#
# modules.load 的默认顺序表达的是模块依赖，不表达上述业务约束，因此这里把
# 音频模块从默认列表中摘出后按“编解码器 → 工具 → machine driver”的顺序追加。
# 只有实际存在的模块才会进入列表，未构建对应模块时不会产生无效的加载项。
AUDIO_MODULES_ORDER := \
    kernel/sound/soc/codecs/snd-soc-rk817.ko \
    kernel/sound/soc/generic/snd-soc-simple-card-utils.ko \
    kernel/sound/soc/generic/snd-soc-simple-card.ko
_AUDIO_MODULES := $(foreach m,$(AUDIO_MODULES_ORDER),\
    $(if $(wildcard $(KERNEL_MODULES_DIR)/$(notdir $(m))),$(m)))
KERNEL_MODULES_LOAD := \
    $(filter-out $(_AUDIO_MODULES),$(KERNEL_MODULES_LOAD)) $(_AUDIO_MODULES)

# 无线模块加载顺序
#
# UWE5622 由三个模块组成，依赖方向是 SDIO 核 → WiFi / 蓝牙：
#   uwe5622_bsp_sdio.ko  提供 wcn_bus 与 SDIO 通道（导出符号）
#   sprdwl_ng.ko         WiFi，链接上面的符号
#   sprdbt_tty.ko        蓝牙 tty，同样链接上面的符号
# modules.load 的默认顺序按构建目录排列，不表达这个依赖；这里按模块名从
# 现有清单中摘出并重新追加，保留 dist 中的真实路径，顺序即加载顺序。
# 只处理确实存在的条目，未构建对应模块时不会产生无效加载项。
#
# sprdwl_ng 不能放在首阶段加载：它的 probe 会立即让 CP2 下载
# /vendor/firmware/wcnmodem.bin，而 init 的 LoadKernelModules() 先于
# DoFirstStageMount() 执行，此时 super 里的 vendor 逻辑分区还没挂载，
# request_firmware() 只能拿到 -ENOENT。SDIO 核只解析设备树、不读固件，
# 蓝牙 tty 的 probe 也不读固件，二者仍留在首阶段；WiFi 模块除保留在
# vendor_boot ramdisk 外，另复制一份到 /vendor/lib/modules，由
# init.orangepi_3b.wifi.rc 在 post-fs-data 阶段用 init 的 insmod 加载。
WIRELESS_MODULES_ORDER := \
    uwe5622_bsp_sdio.ko \
    sprdbt_tty.ko
_WIRELESS_MODULES := $(foreach m,$(WIRELESS_MODULES_ORDER),\
    $(filter %/$(m),$(KERNEL_MODULES_LOAD)))
KERNEL_MODULES_LOAD := \
    $(filter-out $(_WIRELESS_MODULES),$(KERNEL_MODULES_LOAD)) $(_WIRELESS_MODULES)
KERNEL_MODULES_LOAD := $(filter-out %/sprdwl_ng.ko,$(KERNEL_MODULES_LOAD))

# 延迟加载需要模块出现在 /vendor 分区：post-fs-data 的 vendor_init 子上下文在
# NS_DEFAULT 挂载命名空间中，看不到首阶段 ramdisk 的 /lib/modules（实测
# insmod 报 ENOENT）。Soong 没有“预编译内核模块装到 /vendor/lib/modules”的
# 模块类型（cc_prebuilt_library_shared 要求 ET_DYN，内核 .ko 是 ET_REL），
# 只能走 PRODUCT_COPY_FILES；AOSP 为此提供了专门的开关关闭 ELF 预编译检查。
BUILD_BROKEN_ELF_PREBUILT_PRODUCT_COPY_FILES := true
PRODUCT_COPY_FILES += \
    $(KERNEL_DIR)/sprdwl_ng.ko:$(TARGET_COPY_OUT_VENDOR)/lib/modules/sprdwl_ng.ko

# 模拟射频只作为诊断回退：真实驱动模式下不加载 mac80211_hwsim，
# 避免虚拟 wlan0 与真实 wlan0 的接口名竞争。模块仍保留在 ramdisk 中，
# 需要时可以在设备上手动 insmod。
#
# 注意两个坑：
#   * ORANGEPI_WIFI_SIMULATED 在 ProductConfig.mk 里用 ?= 定义为 false，求值
#     先于本文件的条件判断，不能写 ifeq ($(VAR),)（那会永远跳过剔除）；
#   * 从内核 dist 读入的 modules.load 条目带路径，而打包后的清单是裸文件名，
#     两种形式都要匹配。
ifneq ($(ORANGEPI_WIFI_SIMULATED),true)
KERNEL_MODULES_LOAD := $(filter-out mac80211_hwsim.ko %/mac80211_hwsim.ko,$(KERNEL_MODULES_LOAD))
endif
BOARD_VENDOR_RAMDISK_KERNEL_MODULES := $(KERNEL_MODULES_KOS)
BOARD_VENDOR_RAMDISK_KERNEL_MODULES_LOAD := $(KERNEL_MODULES_LOAD)
# 不得对厂商 ramdisk 中的模块做裁剪：裁剪会破坏模块签名，
# Android 17 对使用白名单外符号的模块强制要求签名校验。
BOARD_DO_NOT_STRIP_VENDOR_RAMDISK_MODULES := true

# ---------------------------------------------------------------------------
# 厂商启动镜像与恢复资源
# ---------------------------------------------------------------------------
BOARD_VENDOR_BOOTIMAGE_PARTITION_SIZE := 67108864 # 64 MiB
BOARD_MOVE_RECOVERY_RESOURCES_TO_VENDOR_BOOT := true
# LineageOS 的 BoardConfigLineage.mk 默认 ?= true，会按独立 recovery 镜像
# 语义打包；本设备恢复资源全部在 vendor_boot，显式关闭。
BOARD_USES_FULL_RECOVERY_IMAGE := false
# recovery 的 minui 只支持 4 字节像素：gr_clear()/gr_blit()/gr_text() 都按
# uint32_t 逐像素写入（bootable/recovery/minui/graphics.cpp），而
# GRSurfaceDrm 在未指定格式时回落到 DRM_FORMAT_RGB565（2 字节/像素），
# gr_clear() 每行写 4 字节/像素、总量翻倍，越过 dumb buffer 映射末尾后写入
# 相邻只读页并触发 SIGSEGV，表现为 recovery / fastbootd 起不来（还没进到
# fastbootd 就崩，dmesg 里只有 init 报 SIGSEGV）。该变量由
# build/make/core/sysprop_config.mk 转成 ro.minui.pixel_format 并写进
# prop.default；BGRA_8888 与 gr_color() 的 ARGB8888 字节序一致。
TARGET_RECOVERY_PIXEL_FORMAT := BGRA_8888
BOARD_INCLUDE_DTB_IN_BOOTIMG := true
# 恢复环境与正常启动共用同一份分区表，构建时安装为 /etc/recovery.fstab。
# 缺失时 recovery 会因 fstab.empty() 断言中止，fastbootd 也就起不来。
TARGET_RECOVERY_FSTAB := vendor/6xyun/product/orangepi_3b/etc/fstab.orangepi_3b
# 800x480 下默认布局放不下全部菜单（标题 4 行 + 13 项 + 帮助 > 480px），
# 用设备侧 UI：标题压到 2 行、菜单按真实剩余高度计算并开启滚动。
# 模块实现见 vendor/6xyun/source/bootable/recovery/。
TARGET_RECOVERY_UI_LIB := librecovery_ui_orangepi_3b

# ---------------------------------------------------------------------------
# 设备树与设备树叠加
# ---------------------------------------------------------------------------
DTB_DIR := $(KERNEL_DIR)
BOARD_PREBUILT_DTBIMAGE_DIR := $(DTB_DIR)

DTBO_DIR := $(KERNEL_DIR)
BOARD_PREBUILT_DTBO := \
    $(DTBO_DIR)/rk3566-orangepi-3b-v1.1.dtb \
    $(DTBO_DIR)/rk3566-orangepi-3b-v2.1.dtb
BOARD_DTBOIMG_PARTITION_SIZE := 4194304 # 4 MiB
BOARD_DTBO_UNSIGNED := dtbo-unsigned.img
BOARD_PREBUILT_DTBOIMAGE = $(PRODUCT_OUT)/$(BOARD_DTBO_UNSIGNED)

# ---------------------------------------------------------------------------
# 内核命令行与引导配置
# ---------------------------------------------------------------------------
# 内核命令行不携带 androidboot.*，这类参数统一通过引导配置传入。
#
# 早期启动控制台（drm_log）：
#   register_console() 只有在 console= 中没有指定任何控制台时才会“默认启用”新控制台；
#   本板已有 console=ttyS2（以及 GKI 预置的 console=ttynull），preferred_console 已确定，
#   drm_log 若不显式出现在 console= 里就只会注册失败/被跳过，屏幕不会有任何日志。
#   把 console=drm_log 放在 ttyS2 之前：既能让它被启用，又能让 ttyS2 保持为最后一个
#   console=，从而 /dev/console 仍绑到串口（drm_log 不是 tty 设备）。
#   显示栈（rockchipdrm/VOP2/DSI/Panel/DSI-PHY/I2C）全部内建在 GKI vmlinux 里，
#   rockchipdrm 在 ~1s 完成 probe 并通过 drm_log 接管屏幕，不依赖 U-Boot 的
#   simple-framebuffer 交接（那条路径会让 DRM 接管 bootloader 配置过的 VOP/DSI，
#   出现 POST_BUF_EMPTY 与 IOMMU 冲突）。
#   log_buf_len=4M：默认 log buffer 抓不到早期启动日志，放大到 4 MiB 便于 dmesg 回看。
#   CMA：内核默认只有 16 MiB（CONFIG_CMA_SIZE_MBYTES 默认值），
#   不再通过 cmdline 放大。当前消费者：
#     - 相机 rkisp：启用 IOMMU 后走散页 + IOMMU 映射，不再占用 CMA；
#     - Hantro JPEG（/dev/video14）与 Codec2 解码的 fallback / MMAP 路径
#       仍用 vb2_dma_contig，需要 CMA。若出现 JPEG/大分辨率解码分配失败，
#       再按需加回 `cma=...`（例如 cma=64M/128M）。
BOARD_KERNEL_CMDLINE += \
    init=/init \
    printk.devkmsg=on \
    console=drm_log \
    console=ttyS2,1500000n8 \
    firmware_class.path=/vendor/firmware \
    loglevel=7 \
    log_buf_len=4M \
    earlycon

BOARD_BOOTCONFIG += \
    androidboot.boot_devices=fe310000.mmc \
    androidboot.hardware=orangepi_3b \
    androidboot.selinux=permissive

# ---------------------------------------------------------------------------
# 杂项、校验与元数据分区
# ---------------------------------------------------------------------------
BOARD_MISCIMAGE_PARTITION_SIZE := 4194304 # 4 MiB

# 不启用镜像校验：不生成校验镜像，分区保留空置占位。
BOARD_AVB_ENABLE := false
BOARD_VBMETAIMAGE_PARTITION_SIZE := 4194304 # 4 MiB

BOARD_USES_METADATA_PARTITION := true
BOARD_METADATAIMAGE_FILE_SYSTEM_TYPE := ext4
BOARD_METADATAIMAGE_PARTITION_SIZE := 4194304 # 4 MiB

# 缓存分区：恢复日志持久化、非 A/B OTA 的包暂存与 uncrypt block map
BOARD_CACHEIMAGE_FILE_SYSTEM_TYPE := ext4
BOARD_CACHEIMAGE_PARTITION_SIZE := 1073741824 # 1 GiB

# ---------------------------------------------------------------------------
# 系统镜像与动态分区
# ---------------------------------------------------------------------------
BOARD_SYSTEMIMAGE_FILE_SYSTEM_TYPE := ext4

TARGET_COPY_OUT_VENDOR := vendor
BOARD_VENDORIMAGE_FILE_SYSTEM_TYPE := ext4

TARGET_COPY_OUT_PRODUCT := product
BOARD_PRODUCTIMAGE_FILE_SYSTEM_TYPE := ext4

BOARD_BUILD_SUPER_IMAGE_BY_DEFAULT := true
# 非 A/B 单 super 只有一个槽位。LineageOS 公共产品加入的应用与资源使
# system(约1444 MiB)+vendor(约272 MiB)+product(约438 MiB) 合计超过原
# 2044 MiB 的组上限；扩展到 4094 MiB 复用既有 4 GiB super 容量，仅需更新
# super.img，不改变 GPT 分区表（若缩 super 尺寸才需连 GPT 一起重刷）。
BOARD_SUPER_PARTITION_SIZE := 4294967296 # 4096 MiB
BOARD_SUPER_PARTITION_GROUPS := default_dynamic_partitions
BOARD_DEFAULT_DYNAMIC_PARTITIONS_PARTITION_LIST := system vendor product
BOARD_DEFAULT_DYNAMIC_PARTITIONS_SIZE := 4293918720 # 4094 MiB，非 A/B 单槽可用

# ---------------------------------------------------------------------------
# 用户数据分区
# ---------------------------------------------------------------------------
# 设备端 userdata 由 parameter.txt 的 `userdata:grow` 从固定位置延伸到存储
# 末尾，实际容量取决于存储介质，构建期无法得知。因此这里的 userdata.img 不是
# 真实文件系统镜像，而是由 BuildUserdataImage.mk 生成的 256 MiB 全零稀疏占位
# 镜像；刷入后由首次启动的 vold 按实际分区容量格式化并加密。文件系统类型仅
# 保留给 misc_info/上层工具描述 /data 的目标类型。
BOARD_USERDATAIMAGE_FILE_SYSTEM_TYPE := f2fs
BOARD_USERDATAIMAGE_PARTITION_SIZE := 268435456 # 256 MiB，占位镜像逻辑大小

# ---------------------------------------------------------------------------
# 显示与音频（无 GPU 驱动：软件图形回退；无声卡驱动：占位音频服务）
# ---------------------------------------------------------------------------
BOARD_USES_DRM_HWCOMPOSER := true
TARGET_USES_HWC2 := true
TARGET_DISABLE_TRIPLE_BUFFERING := false

# minigbm 平台适配
SOONG_CONFIG_NAMESPACES += minigbm
SOONG_CONFIG_minigbm += platform
SOONG_CONFIG_minigbm_platform := rockchip

# 音频策略使用 XML 配置（未继承 mainline 公共配置，需显式开启）
USE_XML_AUDIO_POLICY_CONF := 1

# ---------------------------------------------------------------------------
# WiFi
# ---------------------------------------------------------------------------
# 板载无线组合芯片为 UNISOC UWE5622（SDIO，WiFi 与蓝牙共用）。
#
# ORANGEPI_WIFI_SIMULATED 是产品级开关（默认 false，定义在 ProductConfig.mk）。
#   false：BOARD_WLAN_DEVICE := unisoc，链接 vendor 的 libwifi-hal-uni
#          （vendor/6xyun/source/hardware/wifi），操作真实 wlan0。
#   true ：BOARD_WLAN_DEVICE := emulator，链接 goldfish 的 libwifi-hal-emu，
#          由 mac80211_hwsim 提供虚拟射频，仅用于诊断回退。
# build/make/core/board_config_wifi.mk 把本变量导出为 soong config
# wifi.board_wlan_device，frameworks/opt/net/wifi/libwifi_hal/Android.bp
# 的 unisoc/emulator 分支据此选择 vendor HAL。
ifeq ($(ORANGEPI_WIFI_SIMULATED),true)
BOARD_WLAN_DEVICE := emulator

# emulator 的 lib_driver_cmd_simulated 提供 wpa_driver_nl80211_driver_cmd
# （STOP/START 等）；不设置时 wpa_supplicant 会退回 stub lib。
BOARD_HOSTAPD_PRIVATE_LIB := //device/generic/goldfish/wifi/wpa_supplicant_8_lib:lib_driver_cmd_simulated
BOARD_WPA_SUPPLICANT_PRIVATE_LIB := //device/generic/goldfish/wifi/wpa_supplicant_8_lib:lib_driver_cmd_simulated
else
BOARD_WLAN_DEVICE := unisoc

# 真实驱动走标准 nl80211 命令路径；私有 driver cmd 库保持未设置，
# wpa_supplicant/hostapd 使用 stub 实现（外部构建脚本会置
# wpa_supplicant_use_stub_lib=true），不需要厂商私有命令通道。
endif

# 显式声明驱动为 nl80211。这两个变量只接受 NL80211，
# 声明为其它值会由 external/wpa_supplicant_8/board_config_wpa_supplicant.mk 直接报错。
BOARD_WPA_SUPPLICANT_DRIVER := NL80211
BOARD_HOSTAPD_DRIVER := NL80211

# wpa_supplicant 以 AIDL 服务（android.hardware.wifi.supplicant.ISupplicant/default）
# 由 init 拉起。不设置该项时 wpa_supplicant 模块不携带 init rc，WifiService 找不到
# supplicant 服务，WiFi 无法启用（enable 会一直停在 starting）。
# 对应 rc 需要 /data/vendor/wifi/wpa/sockets，目录由 init.orangepi_3b.rc 创建。
WIFI_HIDL_UNIFIED_SUPPLICANT_SERVICE_RC_ENTRY := true

# ---------------------------------------------------------------------------
# SELinux 与硬件接口清单
# ---------------------------------------------------------------------------
# 厂商实现目录使用实际路径，便于 Soong/日志定位；后续若引入软链接仍需保持实际路径写法。
# 公开路径为 vendor/6xyun/source/tee/sepolicy。
BOARD_SEPOLICY_DIRS += \
    vendor/6xyun/product/orangepi_3b/sepolicy \
    vendor/6xyun/source/tee/sepolicy

DEVICE_MANIFEST_FILE := vendor/6xyun/product/orangepi_3b/manifest.xml
DEVICE_MATRIX_FILE := vendor/6xyun/product/orangepi_3b/compatibility_matrix.xml
