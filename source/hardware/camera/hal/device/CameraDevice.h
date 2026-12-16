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

#pragma once

#include <memory>

#include <aidl/android/hardware/camera/common/CameraResourceCost.h>
#include <aidl/android/hardware/camera/device/BnCameraDevice.h>
#include <aidl/android/hardware/camera/device/CameraMetadata.h>
#include <aidl/android/hardware/camera/device/ICameraDeviceCallback.h>
#include <aidl/android/hardware/camera/device/ICameraDeviceSession.h>
#include <aidl/android/hardware/camera/device/RequestTemplate.h>
#include <aidl/android/hardware/camera/device/StreamConfiguration.h>

#include "metadata/MetadataUtils.h"

namespace sixyun {
namespace camera {

class CameraProvider;

using ::aidl::android::hardware::camera::common::CameraResourceCost;
using ::aidl::android::hardware::camera::device::BnCameraDevice;
using ::aidl::android::hardware::camera::device::CameraMetadata;
using ::aidl::android::hardware::camera::device::ICameraDeviceCallback;
using ::aidl::android::hardware::camera::device::ICameraDeviceSession;
using ::aidl::android::hardware::camera::device::ICameraInjectionSession;
using ::aidl::android::hardware::camera::device::RequestTemplate;
using ::aidl::android::hardware::camera::device::StreamConfiguration;

class CameraDevice : public BnCameraDevice {
  public:
    CameraDevice();
    ~CameraDevice() override = default;

    ndk::ScopedAStatus getCameraCharacteristics(CameraMetadata *metadata) override;
    ndk::ScopedAStatus getPhysicalCameraCharacteristics(const std::string &physicalCameraId,
                                                        CameraMetadata *metadata) override;
    ndk::ScopedAStatus getResourceCost(CameraResourceCost *cost) override;
    ndk::ScopedAStatus isStreamCombinationSupported(const StreamConfiguration &streams,
                                                    bool *support) override;
    ndk::ScopedAStatus open(const std::shared_ptr<ICameraDeviceCallback> &in_callback,
                            std::shared_ptr<ICameraDeviceSession> *session) override;
    ndk::ScopedAStatus openInjectionSession(
            const std::shared_ptr<ICameraDeviceCallback> &callback,
            std::shared_ptr<ICameraInjectionSession> *session) override;
    ndk::ScopedAStatus setTorchMode(bool on) override;
    ndk::ScopedAStatus turnOnTorchWithStrengthLevel(int32_t strength) override;
    ndk::ScopedAStatus getTorchStrengthLevel(int32_t *strength) override;

    // 会话实际采集尺寸；用于按采集能力给出默认请求参数（帧率等）。
    struct CaptureSize {
        int32_t width = 0;
        int32_t height = 0;
    };

    CameraMetadata constructDefaultRequestSettingsImpl(RequestTemplate tpl) const;
    CameraMetadata constructDefaultRequestSettingsImpl(RequestTemplate tpl,
                                                       CaptureSize capture) const;
    static bool isStreamCombinationSupportedImpl(const StreamConfiguration &cfg);

    // 静态能力，供 session 与 metadata 使用。
    static constexpr int32_t kSensorWidth = 2592;
    static constexpr int32_t kSensorHeight = 1944;
    static constexpr int32_t kSensorPixelsPerMm = 720;  // 约 3.6mm x 2.7mm
    static constexpr float kFocalLengthMm = 3.6f;
    static constexpr float kAperture = 2.9f;
    static constexpr int64_t kFrameDurationNs = 66666666;  // 15fps（5MP 采集）
    static constexpr int32_t kMaxBuffers = 4;

  private:
    friend class CameraProvider;

    std::weak_ptr<CameraDevice> mSelf;
};

}  // namespace camera
}  // namespace sixyun
