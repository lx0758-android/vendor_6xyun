/*
 * Copyright (C) 2023 The Android Open Source Project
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

#include <cstdint>
#include <optional>
#include <type_traits>
#include <unordered_map>
#include <vector>

#include <aidl/android/hardware/camera/device/CameraMetadata.h>
#include <system/camera_metadata.h>

namespace sixyun {
namespace camera {

using ::aidl::android::hardware::camera::device::CameraMetadata;

// 一个 tag 的原始字节与元素个数。写入时按 camera_metadata 的 tag 类型校验。
struct CameraMetadataValue {
    std::vector<uint8_t> data;
    unsigned count = 0;

    template <class T>
    CameraMetadataValue &operator=(const T &v) {
        static_assert(std::is_trivial<T>::value, "trivial types only");
        const uint8_t *p = reinterpret_cast<const uint8_t *>(&v);
        data.assign(p, p + sizeof(v));
        count = 1;
        return *this;
    }

    template <class T, size_t N>
    CameraMetadataValue &operator=(const T (&a)[N]) {
        static_assert(std::is_trivial<T>::value, "trivial types only");
        const uint8_t *p = reinterpret_cast<const uint8_t *>(&a[0]);
        data.assign(p, p + sizeof(a));
        count = N;
        return *this;
    }

    template <class T>
    CameraMetadataValue &add(const T &v) {
        static_assert(std::is_trivial<T>::value, "trivial types only");
        const uint8_t *p = reinterpret_cast<const uint8_t *>(&v);
        data.insert(data.end(), p, p + sizeof(v));
        ++count;
        return *this;
    }
};

using CameraMetadataMap = std::unordered_map<uint32_t, CameraMetadataValue>;

// 序列化为 CameraMetadata（compact 后的 camera_metadata_t 字节流）。
std::optional<CameraMetadata> serializeCameraMetadataMap(const CameraMetadataMap &m);

// 解析 CameraMetadata 为 tag -> 值 的映射。
CameraMetadataMap parseCameraMetadataMap(const CameraMetadata &m);

// 更新 result 中的 ANDROID_SENSOR_TIMESTAMP（tag 不存在时不做任何事）。
void metadataSetShutterTimestamp(CameraMetadata *metadata, int64_t shutterTimestampNs);

// 找不到返回 false。
bool metadataFindEntry(const CameraMetadata &m, uint32_t tag, camera_metadata_ro_entry_t *entry);

}  // namespace camera
}  // namespace sixyun
