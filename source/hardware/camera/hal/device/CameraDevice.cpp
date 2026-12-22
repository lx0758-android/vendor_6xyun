/*
 * Copyright (C) 2026 The 6xyun Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#define LOG_TAG "6xyun-camera-device"

#include <algorithm>
#include <array>
#include <iterator>
#include <vector>

#include <log/log.h>
#include <system/camera_metadata.h>
#include <system/graphics.h>

#include "common/JpegBlob.h"
#include "device/CameraDevice.h"
#include "device/CameraDeviceSession.h"
#include "metadata/MetadataUtils.h"

namespace sixyun {
namespace camera {

using ::aidl::android::hardware::camera::common::Status;
using ::aidl::android::hardware::camera::device::Stream;
using ::aidl::android::hardware::camera::device::StreamRotation;
using ::aidl::android::hardware::camera::device::StreamType;

namespace {

constexpr uint32_t kExtraResultKeys[] = {
        ANDROID_COLOR_CORRECTION_GAINS,
        ANDROID_COLOR_CORRECTION_TRANSFORM,
        ANDROID_CONTROL_AE_STATE,
        ANDROID_CONTROL_AF_STATE,
        ANDROID_CONTROL_AWB_STATE,
        ANDROID_FLASH_STATE,
        ANDROID_LENS_FOCUS_DISTANCE,
        ANDROID_LENS_STATE,
        ANDROID_REQUEST_PIPELINE_DEPTH,
        ANDROID_SENSOR_TIMESTAMP,
        ANDROID_SENSOR_ROLLING_SHUTTER_SKEW,
        ANDROID_SENSOR_NEUTRAL_COLOR_POINT,
        ANDROID_SENSOR_NOISE_PROFILE,
        ANDROID_STATISTICS_SCENE_FLICKER,
        ANDROID_STATISTICS_LENS_SHADING_MAP,
};

struct SupportedSize {
    int32_t width;
    int32_t height;
};

constexpr SupportedSize kPreviewSizes[] = {
        {2592, 1944},
        {1920, 1080},
        // CameraX 会按显示尺寸限制 Preview 输出面积（800x480 时上限约
        // 800x480），只声明 5MP/1080p 会被 maxResolution 全部过滤掉，
        // 导致 Aperture 报 "No available output size is found for PreviewConfig"。
        // 补充 4:3 与 16:9 的小尺寸预览，由 HAL 侧采集大流后经 RGA 缩放输出。
        {640, 480},
        {640, 360},
};

bool isSmallPreviewSize(int32_t width, int32_t height) {
    return (width == 640 && height == 480) || (width == 640 && height == 360);
}

bool isSupportedOutputSize(int32_t width, int32_t height) {
    return (width == 2592 && height == 1944) || (width == 1920 && height == 1080) ||
           isSmallPreviewSize(width, height);
}

// JPEG 只声明能力，P1 暂不处理 BLOB 流（P3 接 /dev/video14）。
constexpr SupportedSize kJpegSizes[] = {
        {2592, 1944},
};

constexpr int32_t kSupportedFormats[] = {
        HAL_PIXEL_FORMAT_YCbCr_420_888,
        HAL_PIXEL_FORMAT_IMPLEMENTATION_DEFINED,
};

std::vector<uint32_t> getSortedKeys(const CameraMetadataMap &m) {
    std::vector<uint32_t> keys;
    keys.reserve(m.size());
    for (const auto &kv : m) {
        keys.push_back(kv.first);
    }
    std::sort(keys.begin(), keys.end());
    return keys;
}

camera_metadata_enum_android_control_capture_intent_t mapTemplateToIntent(RequestTemplate tpl) {
    switch (tpl) {
        case RequestTemplate::STILL_CAPTURE:
            return ANDROID_CONTROL_CAPTURE_INTENT_STILL_CAPTURE;
        case RequestTemplate::VIDEO_RECORD:
            return ANDROID_CONTROL_CAPTURE_INTENT_VIDEO_RECORD;
        case RequestTemplate::VIDEO_SNAPSHOT:
            return ANDROID_CONTROL_CAPTURE_INTENT_VIDEO_SNAPSHOT;
        case RequestTemplate::ZERO_SHUTTER_LAG:
            return ANDROID_CONTROL_CAPTURE_INTENT_ZERO_SHUTTER_LAG;
        case RequestTemplate::MANUAL:
            return ANDROID_CONTROL_CAPTURE_INTENT_MANUAL;
        case RequestTemplate::PREVIEW:
        default:
            return ANDROID_CONTROL_CAPTURE_INTENT_PREVIEW;
    }
}

ndk::ScopedAStatus serviceStatus(const Status s) {
    return ndk::ScopedAStatus::fromServiceSpecificError(static_cast<int32_t>(s));
}

}  // namespace

CameraDevice::CameraDevice() = default;

ndk::ScopedAStatus CameraDevice::getCameraCharacteristics(CameraMetadata *metadata) {
    if (metadata == nullptr) {
        return serviceStatus(Status::ILLEGAL_ARGUMENT);
    }

    CameraMetadataMap m;

    {  // ANDROID_COLOR_CORRECTION_...
        m[ANDROID_COLOR_CORRECTION_AVAILABLE_ABERRATION_MODES]
                .add<uint8_t>(ANDROID_COLOR_CORRECTION_ABERRATION_MODE_OFF);
    }
    {  // ANDROID_CONTROL_...
        m[ANDROID_CONTROL_AE_AVAILABLE_ANTIBANDING_MODES]
                .add<uint8_t>(ANDROID_CONTROL_AE_ANTIBANDING_MODE_OFF)
                .add<uint8_t>(ANDROID_CONTROL_AE_ANTIBANDING_MODE_AUTO);
        m[ANDROID_CONTROL_AE_AVAILABLE_MODES].add<uint8_t>(ANDROID_CONTROL_AE_MODE_ON);
        // 可用帧率：5MP 模式 15fps，1080p 模式 30fps，以及可变范围 15-30fps。
        m[ANDROID_CONTROL_AE_AVAILABLE_TARGET_FPS_RANGES]
                .add<int32_t>(15)
                .add<int32_t>(15)
                .add<int32_t>(15)
                .add<int32_t>(30)
                .add<int32_t>(30)
                .add<int32_t>(30);
        m[ANDROID_CONTROL_AE_COMPENSATION_RANGE].add<int32_t>(0).add<int32_t>(0);
        m[ANDROID_CONTROL_AE_COMPENSATION_STEP] = camera_metadata_rational_t{0, 1};
        m[ANDROID_CONTROL_AF_AVAILABLE_MODES].add<uint8_t>(ANDROID_CONTROL_AF_MODE_OFF);
        m[ANDROID_CONTROL_AVAILABLE_EFFECTS].add<uint8_t>(ANDROID_CONTROL_EFFECT_MODE_OFF);
        m[ANDROID_CONTROL_AVAILABLE_SCENE_MODES]
                .add<uint8_t>(ANDROID_CONTROL_SCENE_MODE_DISABLED);
        m[ANDROID_CONTROL_AVAILABLE_VIDEO_STABILIZATION_MODES]
                .add<uint8_t>(ANDROID_CONTROL_VIDEO_STABILIZATION_MODE_OFF);
        m[ANDROID_CONTROL_AWB_AVAILABLE_MODES].add<uint8_t>(ANDROID_CONTROL_AWB_MODE_AUTO);
        m[ANDROID_CONTROL_MAX_REGIONS].add<int32_t>(0).add<int32_t>(0).add<int32_t>(0);
        m[ANDROID_CONTROL_AE_LOCK_AVAILABLE] =
                uint8_t(ANDROID_CONTROL_AE_LOCK_AVAILABLE_FALSE);
        m[ANDROID_CONTROL_AWB_LOCK_AVAILABLE] =
                uint8_t(ANDROID_CONTROL_AWB_LOCK_AVAILABLE_FALSE);
        m[ANDROID_CONTROL_AVAILABLE_MODES].add<uint8_t>(ANDROID_CONTROL_MODE_AUTO);
        m[ANDROID_CONTROL_ZOOM_RATIO_RANGE].add<float>(1.0f).add<float>(1.0f);
    }
    {  // ANDROID_EDGE_...
        m[ANDROID_EDGE_AVAILABLE_EDGE_MODES].add<uint8_t>(ANDROID_EDGE_MODE_OFF);
    }
    {  // ANDROID_FLASH_...
        m[ANDROID_FLASH_INFO_AVAILABLE] = uint8_t(ANDROID_FLASH_INFO_AVAILABLE_FALSE);
    }
    {  // ANDROID_HOT_PIXEL_...
        m[ANDROID_HOT_PIXEL_AVAILABLE_HOT_PIXEL_MODES]
                .add<uint8_t>(ANDROID_HOT_PIXEL_MODE_OFF);
    }
    {  // ANDROID_JPEG_...
        m[ANDROID_JPEG_AVAILABLE_THUMBNAIL_SIZES].add<int32_t>(0).add<int32_t>(0);
        m[ANDROID_JPEG_MAX_SIZE] = int32_t(kJpegMaxSize);
    }
    {  // ANDROID_LENS_...
        m[ANDROID_LENS_FACING] = uint8_t(ANDROID_LENS_FACING_BACK);
        m[ANDROID_LENS_INFO_AVAILABLE_APERTURES].add<float>(kAperture);
        m[ANDROID_LENS_INFO_AVAILABLE_FOCAL_LENGTHS].add<float>(kFocalLengthMm);
        m[ANDROID_LENS_INFO_AVAILABLE_OPTICAL_STABILIZATION]
                .add<uint8_t>(ANDROID_LENS_OPTICAL_STABILIZATION_MODE_OFF);
        m[ANDROID_LENS_INFO_HYPERFOCAL_DISTANCE] = 0.1f;
        m[ANDROID_LENS_INFO_MINIMUM_FOCUS_DISTANCE] = 0.0f;  // 定焦
        m[ANDROID_LENS_INFO_FOCUS_DISTANCE_CALIBRATION] =
                uint8_t(ANDROID_LENS_INFO_FOCUS_DISTANCE_CALIBRATION_APPROXIMATE);
    }
    {  // ANDROID_NOISE_REDUCTION_...
        m[ANDROID_NOISE_REDUCTION_AVAILABLE_NOISE_REDUCTION_MODES]
                .add<uint8_t>(ANDROID_NOISE_REDUCTION_MODE_OFF);
    }
    {  // ANDROID_REQUEST_...
        m[ANDROID_REQUEST_MAX_NUM_OUTPUT_STREAMS]
                .add<int32_t>(0)   // raw
                .add<int32_t>(2)   // processed
                .add<int32_t>(1);  // stall
        m[ANDROID_REQUEST_MAX_NUM_INPUT_STREAMS] = int32_t(0);
        m[ANDROID_REQUEST_PIPELINE_MAX_DEPTH] = uint8_t(4);
        m[ANDROID_REQUEST_PARTIAL_RESULT_COUNT] = int32_t(1);
        m[ANDROID_REQUEST_AVAILABLE_CAPABILITIES]
                .add<uint8_t>(ANDROID_REQUEST_AVAILABLE_CAPABILITIES_BACKWARD_COMPATIBLE);
    }
    {  // ANDROID_SCALER_...
        m[ANDROID_SCALER_AVAILABLE_MAX_DIGITAL_ZOOM] = 1.0f;

        auto &streamConfigurations = m[ANDROID_SCALER_AVAILABLE_STREAM_CONFIGURATIONS];
        auto &minFrameDurations = m[ANDROID_SCALER_AVAILABLE_MIN_FRAME_DURATIONS];
        auto &stallDurations = m[ANDROID_SCALER_AVAILABLE_STALL_DURATIONS];

        const auto addStreamConfig = [&](const int32_t fmt, const int32_t width,
                                         const int32_t height, const int64_t minFrameNs,
                                         const int64_t stallNs) {
            streamConfigurations.add<int32_t>(fmt)
                    .add<int32_t>(width)
                    .add<int32_t>(height)
                    .add<int32_t>(ANDROID_SCALER_AVAILABLE_STREAM_CONFIGURATIONS_OUTPUT);
            minFrameDurations.add<int64_t>(fmt)
                    .add<int64_t>(width)
                    .add<int64_t>(height)
                    .add<int64_t>(minFrameNs);
            stallDurations.add<int64_t>(fmt)
                    .add<int64_t>(width)
                    .add<int64_t>(height)
                    .add<int64_t>(stallNs);
        };

        constexpr int64_t k1080pMinFrameNs = 33333333;  // 30fps（sensor 1080p 模式）
        // camera1 shim 用 33.4ms 作为 slow-JPEG 阈值，超过就关闭 video snapshot
        // （frameworks/av/services/camera/libcameraservice/api1/client2/Parameters.h）。
        // BLOB 按 30fps 帧间隔声明，保证录像模式下的拍照入口可用；实际编码耗时
        // 由 Hantro 决定，不影响预览/录像。
        constexpr int64_t kJpegStallNs = 33333333;      // 30fps
        for (const auto &size : kPreviewSizes) {
            const int64_t minFrameNs =
                    (size.width == 2592 && size.height == 1944) ? kFrameDurationNs
                                                                : k1080pMinFrameNs;
            for (const int32_t fmt : kSupportedFormats) {
                addStreamConfig(fmt, size.width, size.height, minFrameNs, 0);
            }
        }
        for (const auto &size : kJpegSizes) {
            addStreamConfig(HAL_PIXEL_FORMAT_BLOB, size.width, size.height, 0, kJpegStallNs);
        }

        m[ANDROID_SCALER_CROPPING_TYPE] = uint8_t(ANDROID_SCALER_CROPPING_TYPE_CENTER_ONLY);
    }
    {  // ANDROID_SENSOR_...
        m[ANDROID_SENSOR_ORIENTATION] = int32_t(0);
        m[ANDROID_SENSOR_BLACK_LEVEL_PATTERN]
                .add<int32_t>(64)
                .add<int32_t>(64)
                .add<int32_t>(64)
                .add<int32_t>(64);
        m[ANDROID_SENSOR_REFERENCE_ILLUMINANT1] =
                uint8_t(ANDROID_SENSOR_REFERENCE_ILLUMINANT1_D50);
        {
            const camera_metadata_rational_t zero{0, 128};
            const camera_metadata_rational_t one{128, 128};
            m[ANDROID_SENSOR_CALIBRATION_TRANSFORM1]
                    .add(one)
                    .add(zero)
                    .add(zero)
                    .add(zero)
                    .add(one)
                    .add(zero)
                    .add(zero)
                    .add(zero)
                    .add(one);

            const auto R1024 = [](int n) { return camera_metadata_rational_t{n, 1024}; };

            m[ANDROID_SENSOR_COLOR_TRANSFORM1]
                    .add(R1024(3209))
                    .add(R1024(-1655))
                    .add(R1024(-502))
                    .add(R1024(-1002))
                    .add(R1024(1962))
                    .add(R1024(34))
                    .add(R1024(73))
                    .add(R1024(-234))
                    .add(R1024(1438));

            m[ANDROID_SENSOR_FORWARD_MATRIX1]
                    .add(R1024(446))
                    .add(R1024(394))
                    .add(R1024(146))
                    .add(R1024(227))
                    .add(R1024(734))
                    .add(R1024(62))
                    .add(R1024(14))
                    .add(R1024(99))
                    .add(R1024(731));
        }
        m[ANDROID_SENSOR_AVAILABLE_TEST_PATTERN_MODES]
                .add<int32_t>(ANDROID_SENSOR_TEST_PATTERN_MODE_OFF);
        m[ANDROID_SENSOR_INFO_ACTIVE_ARRAY_SIZE]
                .add<int32_t>(0)
                .add<int32_t>(0)
                .add<int32_t>(kSensorWidth)
                .add<int32_t>(kSensorHeight);
        m[ANDROID_SENSOR_INFO_PRE_CORRECTION_ACTIVE_ARRAY_SIZE]
                .add<int32_t>(0)
                .add<int32_t>(0)
                .add<int32_t>(kSensorWidth)
                .add<int32_t>(kSensorHeight);
        m[ANDROID_SENSOR_INFO_PIXEL_ARRAY_SIZE]
                .add<int32_t>(kSensorWidth)
                .add<int32_t>(kSensorHeight);
        m[ANDROID_SENSOR_INFO_PHYSICAL_SIZE]
                .add<float>(float(kSensorWidth) / kSensorPixelsPerMm)
                .add<float>(float(kSensorHeight) / kSensorPixelsPerMm);
        m[ANDROID_SENSOR_INFO_SENSITIVITY_RANGE].add<int32_t>(100).add<int32_t>(3200);
        m[ANDROID_SENSOR_MAX_ANALOG_SENSITIVITY] = int32_t(1600);
        m[ANDROID_SENSOR_INFO_COLOR_FILTER_ARRANGEMENT] =
                uint8_t(ANDROID_SENSOR_INFO_COLOR_FILTER_ARRANGEMENT_BGGR);
        m[ANDROID_SENSOR_INFO_EXPOSURE_TIME_RANGE]
                .add<int64_t>(100000)
                .add<int64_t>(30000000);
        m[ANDROID_SENSOR_INFO_MAX_FRAME_DURATION] = int64_t(kFrameDurationNs);
        m[ANDROID_SENSOR_INFO_WHITE_LEVEL] = int32_t(1023);
        m[ANDROID_SENSOR_INFO_TIMESTAMP_SOURCE] =
                uint8_t(ANDROID_SENSOR_INFO_TIMESTAMP_SOURCE_UNKNOWN);
    }
    {  // ANDROID_SHADING_...
        m[ANDROID_SHADING_AVAILABLE_MODES].add<uint8_t>(ANDROID_SHADING_MODE_OFF);
    }
    {  // ANDROID_STATISTICS_...
        m[ANDROID_STATISTICS_INFO_AVAILABLE_FACE_DETECT_MODES]
                .add<uint8_t>(ANDROID_STATISTICS_FACE_DETECT_MODE_OFF);
        m[ANDROID_STATISTICS_INFO_MAX_FACE_COUNT] = int32_t(0);
        m[ANDROID_STATISTICS_INFO_AVAILABLE_HOT_PIXEL_MAP_MODES]
                .add<uint8_t>(ANDROID_STATISTICS_HOT_PIXEL_MAP_MODE_OFF);
        m[ANDROID_STATISTICS_INFO_AVAILABLE_LENS_SHADING_MAP_MODES]
                .add<uint8_t>(ANDROID_STATISTICS_LENS_SHADING_MAP_MODE_OFF);
    }
    {  // ANDROID_INFO_...
        m[ANDROID_INFO_SUPPORTED_HARDWARE_LEVEL] =
                uint8_t(ANDROID_INFO_SUPPORTED_HARDWARE_LEVEL_LIMITED);
    }
    {  // ANDROID_SYNC_...
        m[ANDROID_SYNC_MAX_LATENCY] = ANDROID_SYNC_MAX_LATENCY_UNKNOWN;
    }
    {  // ANDROID_DISTORTION_CORRECTION_...
        m[ANDROID_DISTORTION_CORRECTION_AVAILABLE_MODES]
                .add<uint8_t>(ANDROID_DISTORTION_CORRECTION_MODE_OFF);
    }

    // 特性键：上面已设置的全部 tag。
    {
        const auto keys = getSortedKeys(m);
        auto &val = m[ANDROID_REQUEST_AVAILABLE_CHARACTERISTICS_KEYS];
        for (const uint32_t key : keys) {
            val.add<int32_t>(key);
        }
    }

    // 请求键 / 结果键：由默认模板加结果扩展键推导。
    {
        CameraMetadataMap r =
                parseCameraMetadataMap(constructDefaultRequestSettingsImpl(RequestTemplate::PREVIEW));
        {
            const auto keys = getSortedKeys(r);
            auto &val = m[ANDROID_REQUEST_AVAILABLE_REQUEST_KEYS];
            for (const uint32_t key : keys) {
                val.add<int32_t>(key);
            }
        }
        for (const uint32_t key : kExtraResultKeys) {
            r[key];
        }
        {
            const auto keys = getSortedKeys(r);
            auto &val = m[ANDROID_REQUEST_AVAILABLE_RESULT_KEYS];
            for (const uint32_t key : keys) {
                val.add<int32_t>(key);
            }
        }
    }

    auto maybe = serializeCameraMetadataMap(m);
    if (!maybe) {
        return serviceStatus(Status::INTERNAL_ERROR);
    }
    *metadata = std::move(maybe.value());
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus CameraDevice::getPhysicalCameraCharacteristics(
        const std::string & /*physicalCameraId*/, CameraMetadata * /*metadata*/) {
    return serviceStatus(Status::ILLEGAL_ARGUMENT);
}

ndk::ScopedAStatus CameraDevice::getResourceCost(CameraResourceCost *cost) {
    if (cost == nullptr) {
        return serviceStatus(Status::ILLEGAL_ARGUMENT);
    }
    cost->resourceCost = 100;
    return ndk::ScopedAStatus::ok();
}

bool CameraDevice::isStreamCombinationSupportedImpl(const StreamConfiguration &cfg) {
    // P1：最多三路输出（预览 + 录像 + JPEG），尺寸限定 1920x1080 / 2592x1944。
    // 典型组合：ZSL 2592x1944(YUV) + 1080p(IMPL)；录像 1080p(IMPL) + 1080p(YUV) + JPEG。
    if (cfg.streams.empty() || cfg.streams.size() > 3) {
        return false;
    }

    int largeStreams = 0;
    for (const auto &s : cfg.streams) {
        if (s.streamType != StreamType::OUTPUT || s.rotation != StreamRotation::ROTATION_0 ||
            s.width <= 0 || s.height <= 0) {
            return false;
        }

        const int fmt = static_cast<int>(s.format);
        if (fmt == HAL_PIXEL_FORMAT_BLOB) {
            // API1 会在 startPreview/录像时同时配置 JPEG 流；5MP 或 1080p 都接受，
            // JPEG 编码由 P3 的 Hantro 路径补上。
            if (!((s.width == 2592 && s.height == 1944) ||
                  (s.width == 1920 && s.height == 1080))) {
                return false;
            }
            if (s.width == 2592 && s.height == 1944) {
                ++largeStreams;
            }
            continue;
        }

        const bool formatOk = std::any_of(std::begin(kSupportedFormats),
                                          std::end(kSupportedFormats),
                                          [fmt](int f) { return f == fmt; });
        if (!formatOk) {
            return false;
        }

        if (!isSupportedOutputSize(s.width, s.height)) {
            return false;
        }
        if (s.width == 2592 && s.height == 1944) {
            ++largeStreams;
        }
    }

    return largeStreams <= 1;
}

ndk::ScopedAStatus CameraDevice::isStreamCombinationSupported(const StreamConfiguration &cfg,
                                                              bool *support) {
    if (support == nullptr) {
        return serviceStatus(Status::ILLEGAL_ARGUMENT);
    }
    *support = isStreamCombinationSupportedImpl(cfg);
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus CameraDevice::open(const std::shared_ptr<ICameraDeviceCallback> &in_callback,
                                      std::shared_ptr<ICameraDeviceSession> *session) {
    if (in_callback == nullptr || session == nullptr) {
        return serviceStatus(Status::ILLEGAL_ARGUMENT);
    }
    *session = ndk::SharedRefBase::make<CameraDeviceSession>(mSelf.lock(), in_callback);
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus CameraDevice::openInjectionSession(
        const std::shared_ptr<ICameraDeviceCallback> & /*callback*/,
        std::shared_ptr<ICameraInjectionSession> * /*session*/) {
    return serviceStatus(Status::OPERATION_NOT_SUPPORTED);
}

ndk::ScopedAStatus CameraDevice::setTorchMode(bool /*on*/) {
    return serviceStatus(Status::OPERATION_NOT_SUPPORTED);
}

ndk::ScopedAStatus CameraDevice::turnOnTorchWithStrengthLevel(int32_t /*strength*/) {
    return serviceStatus(Status::OPERATION_NOT_SUPPORTED);
}

ndk::ScopedAStatus CameraDevice::getTorchStrengthLevel(int32_t * /*strength*/) {
    return serviceStatus(Status::OPERATION_NOT_SUPPORTED);
}

CameraMetadata CameraDevice::constructDefaultRequestSettingsImpl(const RequestTemplate tpl) const {
    return constructDefaultRequestSettingsImpl(tpl, CaptureSize{});
}

CameraMetadata CameraDevice::constructDefaultRequestSettingsImpl(const RequestTemplate tpl,
                                                                 const CaptureSize capture) const {
    CameraMetadataMap m;

    // 帧率：录像或 1080p 采集走 30fps；5MP 采集（含 ZSL）为 15fps 硬件上限。
    const bool is1080p = (capture.width == 1920 && capture.height == 1080);
    const bool thirtyFps = (tpl == RequestTemplate::VIDEO_RECORD) || is1080p;
    const int32_t fps = thirtyFps ? 30 : 15;
    const int64_t frameDurationNs = thirtyFps ? 33333333 : kFrameDurationNs;

    m[ANDROID_COLOR_CORRECTION_MODE] = uint8_t(ANDROID_COLOR_CORRECTION_MODE_FAST);
    m[ANDROID_COLOR_CORRECTION_ABERRATION_MODE] =
            uint8_t(ANDROID_COLOR_CORRECTION_ABERRATION_MODE_OFF);

    m[ANDROID_CONTROL_AE_ANTIBANDING_MODE] = uint8_t(ANDROID_CONTROL_AE_ANTIBANDING_MODE_AUTO);
    m[ANDROID_CONTROL_AE_EXPOSURE_COMPENSATION] = int32_t(0);
    m[ANDROID_CONTROL_AE_LOCK] = uint8_t(ANDROID_CONTROL_AE_LOCK_OFF);
    m[ANDROID_CONTROL_AE_MODE] = uint8_t(ANDROID_CONTROL_AE_MODE_ON);
    m[ANDROID_CONTROL_AE_TARGET_FPS_RANGE].add<int32_t>(fps).add<int32_t>(fps);
    m[ANDROID_CONTROL_AE_PRECAPTURE_TRIGGER] =
            uint8_t(ANDROID_CONTROL_AE_PRECAPTURE_TRIGGER_IDLE);
    m[ANDROID_CONTROL_AF_MODE] = uint8_t(ANDROID_CONTROL_AF_MODE_OFF);
    m[ANDROID_CONTROL_AF_TRIGGER] = uint8_t(ANDROID_CONTROL_AF_TRIGGER_IDLE);
    m[ANDROID_CONTROL_AWB_LOCK] = uint8_t(ANDROID_CONTROL_AWB_LOCK_OFF);
    m[ANDROID_CONTROL_AWB_MODE] = uint8_t(ANDROID_CONTROL_AWB_MODE_AUTO);
    m[ANDROID_CONTROL_CAPTURE_INTENT] = uint8_t(mapTemplateToIntent(tpl));
    m[ANDROID_CONTROL_EFFECT_MODE] = uint8_t(ANDROID_CONTROL_EFFECT_MODE_OFF);
    m[ANDROID_CONTROL_MODE] = uint8_t(ANDROID_CONTROL_MODE_AUTO);
    m[ANDROID_CONTROL_SCENE_MODE] = uint8_t(ANDROID_CONTROL_SCENE_MODE_DISABLED);
    m[ANDROID_CONTROL_VIDEO_STABILIZATION_MODE] =
            uint8_t(ANDROID_CONTROL_VIDEO_STABILIZATION_MODE_OFF);
    m[ANDROID_CONTROL_ZOOM_RATIO] = float(1.0);

    m[ANDROID_EDGE_MODE] = uint8_t(ANDROID_EDGE_MODE_OFF);
    m[ANDROID_FLASH_MODE] = uint8_t(ANDROID_FLASH_MODE_OFF);
    m[ANDROID_HOT_PIXEL_MODE] = uint8_t(ANDROID_HOT_PIXEL_MODE_OFF);

    m[ANDROID_JPEG_ORIENTATION] = int32_t(0);
    m[ANDROID_JPEG_QUALITY] = uint8_t(90);
    m[ANDROID_JPEG_THUMBNAIL_QUALITY] = uint8_t(90);
    m[ANDROID_JPEG_THUMBNAIL_SIZE].add<int32_t>(0).add<int32_t>(0);

    m[ANDROID_LENS_APERTURE] = kAperture;
    m[ANDROID_LENS_FOCAL_LENGTH] = kFocalLengthMm;
    m[ANDROID_LENS_FOCUS_DISTANCE] = float(0.0);
    m[ANDROID_LENS_OPTICAL_STABILIZATION_MODE] =
            uint8_t(ANDROID_LENS_OPTICAL_STABILIZATION_MODE_OFF);

    m[ANDROID_NOISE_REDUCTION_MODE] = uint8_t(ANDROID_NOISE_REDUCTION_MODE_OFF);

    m[ANDROID_SENSOR_TEST_PATTERN_MODE] = int32_t(ANDROID_SENSOR_TEST_PATTERN_MODE_OFF);

    m[ANDROID_REQUEST_ID] = int32_t(0);
    m[ANDROID_REQUEST_METADATA_MODE] = uint8_t(ANDROID_REQUEST_METADATA_MODE_FULL);

    m[ANDROID_SCALER_CROP_REGION]
            .add<int32_t>(0)
            .add<int32_t>(0)
            .add<int32_t>(kSensorWidth - 1)
            .add<int32_t>(kSensorHeight - 1);

    m[ANDROID_SENSOR_EXPOSURE_TIME] = int64_t(10000000);
    m[ANDROID_SENSOR_FRAME_DURATION] = int64_t(frameDurationNs);
    m[ANDROID_SENSOR_SENSITIVITY] = int32_t(100);

    m[ANDROID_SHADING_MODE] = uint8_t(ANDROID_SHADING_MODE_OFF);
    m[ANDROID_STATISTICS_FACE_DETECT_MODE] =
            uint8_t(ANDROID_STATISTICS_FACE_DETECT_MODE_OFF);
    m[ANDROID_STATISTICS_SHARPNESS_MAP_MODE] =
            uint8_t(ANDROID_STATISTICS_SHARPNESS_MAP_MODE_OFF);
    m[ANDROID_STATISTICS_HOT_PIXEL_MAP_MODE] =
            uint8_t(ANDROID_STATISTICS_HOT_PIXEL_MAP_MODE_OFF);
    m[ANDROID_STATISTICS_LENS_SHADING_MAP_MODE] =
            uint8_t(ANDROID_STATISTICS_LENS_SHADING_MAP_MODE_OFF);

    m[ANDROID_BLACK_LEVEL_LOCK] = uint8_t(ANDROID_BLACK_LEVEL_LOCK_OFF);
    m[ANDROID_DISTORTION_CORRECTION_MODE] =
            uint8_t(ANDROID_DISTORTION_CORRECTION_MODE_OFF);

    auto maybe = serializeCameraMetadataMap(m);
    if (!maybe) {
        ALOGE("%s: failed to serialize default template", __func__);
        return {};
    }
    return std::move(maybe.value());
}

}  // namespace camera
}  // namespace sixyun
