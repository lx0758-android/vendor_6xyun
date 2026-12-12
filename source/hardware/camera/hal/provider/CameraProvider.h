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
#include <mutex>
#include <string>
#include <vector>

#include <aidl/android/hardware/camera/common/VendorTagSection.h>
#include <aidl/android/hardware/camera/device/ICameraDevice.h>
#include <aidl/android/hardware/camera/provider/BnCameraProvider.h>
#include <aidl/android/hardware/camera/provider/CameraIdAndStreamCombination.h>
#include <aidl/android/hardware/camera/provider/ConcurrentCameraIdCombination.h>
#include <aidl/android/hardware/camera/provider/ICameraProviderCallback.h>

namespace sixyun {
namespace camera {

class CameraProvider : public ::aidl::android::hardware::camera::provider::BnCameraProvider {
  public:
    CameraProvider() = default;
    ~CameraProvider() override = default;

    ndk::ScopedAStatus setCallback(
            const std::shared_ptr<
                    ::aidl::android::hardware::camera::provider::ICameraProviderCallback>
                    &callback) override;
    ndk::ScopedAStatus getVendorTags(
            std::vector<::aidl::android::hardware::camera::common::VendorTagSection> *tags)
            override;
    ndk::ScopedAStatus getCameraIdList(std::vector<std::string> *cameraIds) override;
    ndk::ScopedAStatus getCameraDeviceInterface(
            const std::string &deviceName,
            std::shared_ptr<::aidl::android::hardware::camera::device::ICameraDevice> *device)
            override;
    ndk::ScopedAStatus notifyDeviceStateChange(int64_t deviceState) override;
    ndk::ScopedAStatus getConcurrentCameraIds(
            std::vector<
                    ::aidl::android::hardware::camera::provider::ConcurrentCameraIdCombination>
                    *combinations) override;
    ndk::ScopedAStatus isConcurrentStreamCombinationSupported(
            const std::vector<
                    ::aidl::android::hardware::camera::provider::CameraIdAndStreamCombination>
                    &configs,
            bool *support) override;

    static constexpr const char *kCameraId = "device@1.1/internal/0";

  private:
    std::mutex mMutex;
    std::shared_ptr<::aidl::android::hardware::camera::provider::ICameraProviderCallback>
            mCallback;
};

}  // namespace camera
}  // namespace sixyun
