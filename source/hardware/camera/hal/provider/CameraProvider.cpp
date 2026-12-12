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

#define LOG_TAG "6xyun-camera-provider"

#include <dirent.h>

#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#include <android-base/properties.h>
#include <log/log.h>

#include <aidl/android/hardware/camera/common/CameraDeviceStatus.h>
#include <aidl/android/hardware/camera/common/Status.h>

#include "device/CameraDevice.h"
#include "provider/CameraProvider.h"

namespace sixyun {
namespace camera {

using ::aidl::android::hardware::camera::common::CameraDeviceStatus;
using ::aidl::android::hardware::camera::common::Status;
using ::aidl::android::hardware::camera::common::VendorTagSection;
using ::aidl::android::hardware::camera::device::ICameraDevice;
using ::aidl::android::hardware::camera::provider::CameraIdAndStreamCombination;
using ::aidl::android::hardware::camera::provider::ConcurrentCameraIdCombination;
using ::aidl::android::hardware::camera::provider::ICameraProviderCallback;

namespace {

ndk::ScopedAStatus serviceStatus(const Status s) {
    return ndk::ScopedAStatus::fromServiceSpecificError(static_cast<int32_t>(s));
}

std::vector<std::string> split(const std::string &value, const char delimiter) {
    std::vector<std::string> parts;
    size_t begin = 0;
    while (begin <= value.size()) {
        const size_t end = value.find(delimiter, begin);
        const std::string part = value.substr(begin, end == std::string::npos ? end : end - begin);
        if (!part.empty()) {
            parts.push_back(part);
        }
        if (end == std::string::npos) {
            break;
        }
        begin = end + 1;
    }
    return parts;
}

// sensor 是否存在由产品属性注入的 subdev 名字判断（例如 ov5647）。
// 属性为空时保持旧行为（认为存在），避免其他产品被误判。
bool sensorPresent() {
    static const std::string kNames =
            ::android::base::GetProperty("ro.vendor.camera.sensor_subdev_names", "");
    const std::vector<std::string> wanted = split(kNames, ',');
    if (wanted.empty()) {
        return true;
    }
    DIR *dir = opendir("/sys/class/video4linux");
    if (dir == nullptr) {
        return true;
    }
    bool found = false;
    while (const dirent *entry = readdir(dir)) {
        if (strncmp(entry->d_name, "v4l-subdev", 10) != 0) {
            continue;
        }
        std::ifstream nameFile(std::string("/sys/class/video4linux/") + entry->d_name + "/name");
        std::string name;
        std::getline(nameFile, name);
        for (const auto &token : wanted) {
            if (!name.empty() && name.find(token) != std::string::npos) {
                ALOGI("%s: sensor '%s' present (%s)", __func__, token.c_str(), name.c_str());
                found = true;
                break;
            }
        }
        if (found) {
            break;
        }
    }
    closedir(dir);
    if (!found) {
        ALOGI("%s: no sensor matched '%s', camera will not be advertised", __func__, kNames.c_str());
    }
    return found;
}

}  // namespace

ndk::ScopedAStatus CameraProvider::setCallback(
        const std::shared_ptr<ICameraProviderCallback> &callback) {
    if (callback == nullptr) {
        return serviceStatus(Status::ILLEGAL_ARGUMENT);
    }
    {
        std::lock_guard<std::mutex> lock(mMutex);
        mCallback = callback;
    }
    // 内部相机在 cameraserver 启动时默认为 PRESENT，这里显式再通知一次。
    // 没有 sensor 时不能上报，否则 cameraserver 会保留一个打不开的 camera 0。
    if (sensorPresent()) {
        auto ret = callback->cameraDeviceStatusChange(kCameraId, CameraDeviceStatus::PRESENT);
        if (!ret.isOk()) {
            ALOGE("%s: cameraDeviceStatusChange failed: %s", __func__, ret.getMessage());
        }
    }
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus CameraProvider::getVendorTags(std::vector<VendorTagSection> *tags) {
    if (tags == nullptr) {
        return serviceStatus(Status::ILLEGAL_ARGUMENT);
    }
    tags->clear();
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus CameraProvider::getCameraIdList(std::vector<std::string> *cameraIds) {
    if (cameraIds == nullptr) {
        return serviceStatus(Status::ILLEGAL_ARGUMENT);
    }
    cameraIds->clear();
    if (sensorPresent()) {
        cameraIds->emplace_back(kCameraId);
    }
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus CameraProvider::getCameraDeviceInterface(
        const std::string &deviceName, std::shared_ptr<ICameraDevice> *device) {
    if (device == nullptr) {
        return serviceStatus(Status::ILLEGAL_ARGUMENT);
    }
    if (deviceName != kCameraId || !sensorPresent()) {
        ALOGE("%s: unknown device '%s'", __func__, deviceName.c_str());
        return serviceStatus(Status::ILLEGAL_ARGUMENT);
    }

    auto cameraDevice = ndk::SharedRefBase::make<CameraDevice>();
    cameraDevice->mSelf = cameraDevice;
    *device = std::move(cameraDevice);
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus CameraProvider::notifyDeviceStateChange(int64_t /*deviceState*/) {
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus CameraProvider::getConcurrentCameraIds(
        std::vector<ConcurrentCameraIdCombination> *combinations) {
    if (combinations == nullptr) {
        return serviceStatus(Status::ILLEGAL_ARGUMENT);
    }
    combinations->clear();
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus CameraProvider::isConcurrentStreamCombinationSupported(
        const std::vector<CameraIdAndStreamCombination> & /*configs*/, bool *support) {
    if (support == nullptr) {
        return serviceStatus(Status::ILLEGAL_ARGUMENT);
    }
    *support = false;
    return ndk::ScopedAStatus::ok();
}

}  // namespace camera
}  // namespace sixyun
