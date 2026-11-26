# ---------------------------------------------------------------------------
# TEE 栈（OP-TEE + KeyMint）
#
# 产品配置只需要一行：
#   $(call inherit-product, vendor/6xyun/source/tee/tee.mk)
#
# 本文件只负责把 TEE 栈的产物装进 vendor 分区：
#   optee_lib_* / optee_bin_*  libteec / tee-supplicant（AOSP 构建期编译）
#   baylibre_hal_*       KeyMint / Gatekeeper HAL（AOSP 构建期编译）
#   baylibre_ta_*        KeyMint / Gatekeeper TA 源码（出树构建，产物进 prebuilts/）
#
# 不属于产品安装的内容：
#   - BL32、TZDRAM/SHMEM：由 U-Boot FIT 携带，见 u-boot 侧配置；
#   - 内核 optee 驱动：GKI fragment 中的 CONFIG_OPTEE；
#   - SELinux：tee/sepolicy/，由 BoardConfig.mk 的 BOARD_SEPOLICY_DIRS 引入。
# ---------------------------------------------------------------------------

# tee-supplicant 及其依赖 libteec。
# KeyMint / Gatekeeper HAL 从 tee/baylibre_hal_* 源码构建（依赖 system/keymint、
# system/gatekeeper 与 tee/baylibre_common_optee/optee_channel），rc/VINTF 由 Soong 随模块安装。
PRODUCT_PACKAGES += \
    tee-supplicant \
    android.hardware.security.keymint-service.optee.rust \
    android.hardware.gatekeeper-service.optee.rust \
    keymint-optee-provision-ids

# KeyMint / Gatekeeper TA 是签名后的 OP-TEE 镜像，不是 ELF，不能走 cc_prebuilt。
PRODUCT_COPY_FILES += \
    vendor/6xyun/source/tee/prebuilts/dba51a17-0563-11e7-93b1-6fa7b0071a51.ta:$(TARGET_COPY_OUT_VENDOR)/lib/optee_armtz/dba51a17-0563-11e7-93b1-6fa7b0071a51.ta \
    vendor/6xyun/source/tee/prebuilts/4d573443-6a56-4272-ac6f-2425af9ef9bb.ta:$(TARGET_COPY_OUT_VENDOR)/lib/optee_armtz/4d573443-6a56-4272-ac6f-2425af9ef9bb.ta
