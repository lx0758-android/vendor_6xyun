LOCAL_PATH:= $(call my-dir)

include $(CLEAR_VARS)

LOCAL_MODULE_TAGS := optional
LOCAL_SRC_FILES = rkisp_3A_server.cpp
LOCAL_CPPFLAGS += -std=c++11 -Wno-error

LOCAL_CFLAGS += -Wno-error -Wno-return-type

#LOCAL_CPPFLAGS += -DLINUX
#LOCAL_CPPFLAGS += $(PRJ_CPPFLAGS)

#local
LOCAL_C_INCLUDES := \
	$(LOCAL_PATH)/../interface \

#vendor/6xyun/source/hardware/camera/rkaiq
LOCAL_C_INCLUDES += \
	vendor/6xyun/source/hardware/camera/rkaiq \
	vendor/6xyun/source/hardware/camera/rkaiq/xcore \
	vendor/6xyun/source/hardware/camera/rkaiq/xcore/base \
	vendor/6xyun/source/hardware/camera/rkaiq/aiq_core \
	vendor/6xyun/source/hardware/camera/rkaiq/algos \
	vendor/6xyun/source/hardware/camera/rkaiq/hwi \
	vendor/6xyun/source/hardware/camera/rkaiq/iq_parser \
	vendor/6xyun/source/hardware/camera/rkaiq/uAPI \
	vendor/6xyun/source/hardware/camera/rkaiq/uAPI2 \
	vendor/6xyun/source/hardware/camera/rkaiq/common \
	vendor/6xyun/source/hardware/camera/rkaiq/include \
	vendor/6xyun/source/hardware/camera/rkaiq/include/iq_parser \
	vendor/6xyun/source/hardware/camera/rkaiq/include/uAPI \
	vendor/6xyun/source/hardware/camera/rkaiq/include/uAPI2 \
	vendor/6xyun/source/hardware/camera/rkaiq/include/xcore \
	vendor/6xyun/source/hardware/camera/rkaiq/include/common \
	vendor/6xyun/source/hardware/camera/rkaiq/include/common/mediactl \
	vendor/6xyun/source/hardware/camera/rkaiq/include/xcore/base \
	vendor/6xyun/source/hardware/camera/rkaiq/include/algos \
	vendor/6xyun/source/hardware/camera/rkaiq/modules \

LOCAL_C_INCLUDES += \
	system/media/camera/include \
	frameworks/av/include \
	external/libdrm/include/drm \
	external/libdrm \
	system/core/libutils/include \
	system/core/include \
	frameworks/native/libs/binder/include

ifeq (1,$(strip $(shell expr $(PLATFORM_SDK_VERSION) \>= 26)))
LOCAL_HEADER_LIBRARIES += \
       libhardware_headers \
       libbinder_headers \
       gl_headers \
       libutils_headers
else
LOCAL_C_INCLUDES += \
    hardware/libhardware/include \
    hardware/libhardware/modules/gralloc \
    system/core/include \
    system/core/include/utils \
    frameworks/av/include \
    hardware/libhardware/include
endif

LOCAL_STATIC_LIBRARIES += android.hardware.camera.common@1.0-helper
LOCAL_CFLAGS += -DANDROID_VERSION_ABOVE_8_X

LOCAL_SHARED_LIBRARIES += libutils libcutils liblog

LOCAL_SHARED_LIBRARIES += \
	librkaiq \
	librkisp

LOCAL_CPPFLAGS += \
    -DUSING_METADATA_NAMESPACE=using\ ::android::hardware::camera::common::V1_0::helper::CameraMetadata

ifeq (1,$(strip $(shell expr $(PLATFORM_SDK_VERSION) \>= 26)))
endif

ifneq (,$(filter rk356x rk3566,$(strip $(TARGET_BOARD_PLATFORM))))
LOCAL_CFLAGS += -DISP_HW_V21
endif

ifeq (rk3562, $(strip $(TARGET_BOARD_PLATFORM)))
	LOCAL_CFLAGS += -DISP_HW_V32_LITE
endif

ifeq (rv1126, $(strip $(TARGET_BOARD_PLATFORM)))
LOCAL_CFLAGS += -DISP_HW_V20
endif

ifeq (rk3588, $(strip $(TARGET_BOARD_PLATFORM)))
LOCAL_CFLAGS += -DISP_HW_V30
endif

ifeq (rk3576, $(strip $(TARGET_BOARD_PLATFORM)))
LOCAL_CFLAGS += -DISP_HW_V39
endif

ifeq (true, $(strip $(TARGET_BOARD_VIR_CAMERA_ENABLE)))
LOCAL_CFLAGS += -DSUPPORT_VIRTUAL_CAMERA
endif

LOCAL_PROPRIETARY_MODULE := true
LOCAL_MODULE:= rkaiq_3A_server
LOCAL_MULTILIB := 64

include $(BUILD_EXECUTABLE)

include $(CLEAR_VARS)

LOCAL_MODULE_TAGS := optional
LOCAL_SRC_FILES = rkisp_3A_server_multi_ctl.cpp

LOCAL_CPPFLAGS += -std=c++11 -Wno-error

LOCAL_CFLAGS += -Wno-error -Wno-return-type

#LOCAL_CPPFLAGS += -DLINUX
#LOCAL_CPPFLAGS += $(PRJ_CPPFLAGS)

#local
LOCAL_C_INCLUDES := \
	$(LOCAL_PATH)/../interface \

#vendor/6xyun/source/hardware/camera/rkaiq
LOCAL_C_INCLUDES += \
	vendor/6xyun/source/hardware/camera/rkaiq \
	vendor/6xyun/source/hardware/camera/rkaiq/xcore \
	vendor/6xyun/source/hardware/camera/rkaiq/xcore/base \
	vendor/6xyun/source/hardware/camera/rkaiq/aiq_core \
	vendor/6xyun/source/hardware/camera/rkaiq/algos \
	vendor/6xyun/source/hardware/camera/rkaiq/hwi \
	vendor/6xyun/source/hardware/camera/rkaiq/iq_parser \
	vendor/6xyun/source/hardware/camera/rkaiq/uAPI \
	vendor/6xyun/source/hardware/camera/rkaiq/uAPI2 \
	vendor/6xyun/source/hardware/camera/rkaiq/common \
	vendor/6xyun/source/hardware/camera/rkaiq/include \
	vendor/6xyun/source/hardware/camera/rkaiq/include/iq_parser \
	vendor/6xyun/source/hardware/camera/rkaiq/include/uAPI \
	vendor/6xyun/source/hardware/camera/rkaiq/include/uAPI2 \
	vendor/6xyun/source/hardware/camera/rkaiq/include/xcore \
	vendor/6xyun/source/hardware/camera/rkaiq/include/common \
	vendor/6xyun/source/hardware/camera/rkaiq/include/common/mediactl \
	vendor/6xyun/source/hardware/camera/rkaiq/include/xcore/base \
	vendor/6xyun/source/hardware/camera/rkaiq/include/algos \
	vendor/6xyun/source/hardware/camera/rkaiq/modules \

LOCAL_C_INCLUDES += \
	system/media/camera/include \
	frameworks/av/include \
	external/libdrm/include/drm \
	external/libdrm \
	system/core/libutils/include \
	system/core/include \
	frameworks/native/libs/binder/include

ifeq (1,$(strip $(shell expr $(PLATFORM_SDK_VERSION) \>= 26)))
LOCAL_HEADER_LIBRARIES += \
       libhardware_headers \
       libbinder_headers \
       gl_headers \
       libutils_headers
else
LOCAL_C_INCLUDES += \
    hardware/libhardware/include \
    hardware/libhardware/modules/gralloc \
    system/core/include \
    system/core/include/utils \
    frameworks/av/include \
    hardware/libhardware/include
endif

LOCAL_STATIC_LIBRARIES += android.hardware.camera.common@1.0-helper
LOCAL_CFLAGS += -DANDROID_VERSION_ABOVE_8_X

LOCAL_SHARED_LIBRARIES += libutils libcutils liblog

LOCAL_SHARED_LIBRARIES += \
	librkaiq \
	librkisp

LOCAL_CPPFLAGS += \
    -DUSING_METADATA_NAMESPACE=using\ ::android::hardware::camera::common::V1_0::helper::CameraMetadata

ifeq (1,$(strip $(shell expr $(PLATFORM_SDK_VERSION) \>= 26)))
endif

ifneq (,$(filter rk356x rk3566,$(strip $(TARGET_BOARD_PLATFORM))))
LOCAL_CFLAGS += -DISP_HW_V21
endif

ifeq (rk3562, $(strip $(TARGET_BOARD_PLATFORM)))
	LOCAL_CFLAGS += -DISP_HW_V32_LITE
endif

ifeq (rv1126, $(strip $(TARGET_BOARD_PLATFORM)))
LOCAL_CFLAGS += -DISP_HW_V20
endif

ifeq (rk3588, $(strip $(TARGET_BOARD_PLATFORM)))
LOCAL_CFLAGS += -DISP_HW_V30
endif

ifeq (rk3576, $(strip $(TARGET_BOARD_PLATFORM)))
LOCAL_CFLAGS += -DISP_HW_V39
endif

LOCAL_PROPRIETARY_MODULE := true
LOCAL_MODULE:= rkaiq_multi_cam_3A_server
LOCAL_MULTILIB := 64
include $(BUILD_EXECUTABLE)

include $(CLEAR_VARS)

LOCAL_MODULE_TAGS := optional
LOCAL_SRC_FILES = rkisp_3A_demo.cpp

LOCAL_CPPFLAGS += -std=c++11 -Wno-error -frtti
LOCAL_CPPFLAGS += -std=c++1y
LOCAL_CPPFLAGS += -DANDROID_OS

#Namespace Declaration
LOCAL_CPPFLAGS += -DNAMESPACE_DECLARATION=namespace\ android\ {\namespace\ camera2
LOCAL_CPPFLAGS += -DNAMESPACE_DECLARATION_END=}
LOCAL_CPPFLAGS += -DUSING_DECLARED_NAMESPACE=using\ namespace\ android::camera2

#local
LOCAL_C_INCLUDES := \
	$(LOCAL_PATH)/../interface \
LOCAL_C_INCLUDES += \
	$(LOCAL_PATH)/../interface/include/ \
	$(LOCAL_PATH)/../interface/include_aiq/ \
	$(LOCAL_PATH)/../interface/xcore/ \
	$(LOCAL_PATH)/../interface/common/

#vendor/6xyun/source/hardware/camera/rkaiq
LOCAL_C_INCLUDES += \
	vendor/6xyun/source/hardware/camera/rkaiq \
	vendor/6xyun/source/hardware/camera/rkaiq/xcore \
	vendor/6xyun/source/hardware/camera/rkaiq/xcore/base \
	vendor/6xyun/source/hardware/camera/rkaiq/aiq_core \
	vendor/6xyun/source/hardware/camera/rkaiq/algos \
	vendor/6xyun/source/hardware/camera/rkaiq/hwi \
	vendor/6xyun/source/hardware/camera/rkaiq/iq_parser \
	vendor/6xyun/source/hardware/camera/rkaiq/uAPI \
	vendor/6xyun/source/hardware/camera/rkaiq/uAPI2 \
	vendor/6xyun/source/hardware/camera/rkaiq/common \
	vendor/6xyun/source/hardware/camera/rkaiq/include \
	vendor/6xyun/source/hardware/camera/rkaiq/include/iq_parser \
	vendor/6xyun/source/hardware/camera/rkaiq/include/uAPI \
	vendor/6xyun/source/hardware/camera/rkaiq/include/uAPI2 \
	vendor/6xyun/source/hardware/camera/rkaiq/include/xcore \
	vendor/6xyun/source/hardware/camera/rkaiq/include/common \
	vendor/6xyun/source/hardware/camera/rkaiq/include/common/mediactl \
	vendor/6xyun/source/hardware/camera/rkaiq/include/xcore/base \
	vendor/6xyun/source/hardware/camera/rkaiq/include/algos \
	vendor/6xyun/source/hardware/camera/rkaiq/modules \

LOCAL_C_INCLUDES += \
	system/media/camera/include \
	frameworks/av/include \
	external/libdrm/include/drm \
	external/libdrm \
	system/core/libutils/include \
	system/core/include \
	frameworks/native/libs/binder/include

ifeq (1,$(strip $(shell expr $(PLATFORM_SDK_VERSION) \>= 26)))
LOCAL_HEADER_LIBRARIES += \
       libhardware_headers \
       libbinder_headers \
       gl_headers \
       libutils_headers
else
LOCAL_C_INCLUDES += \
    hardware/libhardware/include \
    hardware/libhardware/modules/gralloc \
    system/core/include \
    system/core/include/utils \
    frameworks/av/include \
    hardware/libhardware/include
endif

LOCAL_STATIC_LIBRARIES += android.hardware.camera.common@1.0-helper
LOCAL_CFLAGS += -DANDROID_VERSION_ABOVE_8_X
LOCAL_CFLAGS += -Wno-error -Wno-return-type
LOCAL_CFLAGS += -DANDROID_OS

LOCAL_SHARED_LIBRARIES += libutils libcutils liblog

LOCAL_SHARED_LIBRARIES += \
	librkaiq \
	librkisp

LOCAL_CPPFLAGS += \
    -DUSING_METADATA_NAMESPACE=using\ ::android::hardware::camera::common::V1_0::helper::CameraMetadata

ifeq (1,$(strip $(shell expr $(PLATFORM_SDK_VERSION) \>= 26)))
endif

ifneq (,$(filter rk356x rk3566,$(strip $(TARGET_BOARD_PLATFORM))))
LOCAL_CFLAGS += -DISP_HW_V21
endif

ifeq (rk3562, $(strip $(TARGET_BOARD_PLATFORM)))
	LOCAL_CFLAGS += -DISP_HW_V32_LITE
endif

ifeq (rv1126, $(strip $(TARGET_BOARD_PLATFORM)))
LOCAL_CFLAGS += -DISP_HW_V20
endif

ifeq (rk3588, $(strip $(TARGET_BOARD_PLATFORM)))
LOCAL_CFLAGS += -DISP_HW_V30
endif

ifeq (rk3576, $(strip $(TARGET_BOARD_PLATFORM)))
LOCAL_CFLAGS += -DISP_HW_V39
endif


LOCAL_PROPRIETARY_MODULE := true
LOCAL_MODULE:= rkaiq_3A_demo
LOCAL_MULTILIB := 64
#include $(BUILD_EXECUTABLE)
