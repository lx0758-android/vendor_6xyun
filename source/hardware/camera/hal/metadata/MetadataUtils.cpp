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

#define LOG_TAG "6xyun-camera-metadata"

#include <inttypes.h>

#include <memory>
#include <numeric>

#include <log/log.h>
#include <system/camera_metadata.h>

#include "metadata/MetadataUtils.h"

namespace sixyun {
namespace camera {
namespace {

struct CameraMetadataDeleter {
    void operator()(camera_metadata_t *p) const { free_camera_metadata(p); }
};

using CameraMetadataPtr = std::unique_ptr<camera_metadata_t, CameraMetadataDeleter>;

CameraMetadata metadataCompactRaw(const camera_metadata_t *raw) {
    const size_t size = get_camera_metadata_compact_size(raw);
    CameraMetadata r;
    r.metadata.resize(size);
    copy_camera_metadata(r.metadata.data(), size, raw);
    return r;
}

}  // namespace

std::optional<CameraMetadata> serializeCameraMetadataMap(const CameraMetadataMap &m) {
    const size_t dataSize = std::accumulate(
            m.begin(), m.end(), size_t{0},
            [](const size_t z, const CameraMetadataMap::value_type &kv) {
                return z + ((kv.second.count > 0) ? ((kv.second.data.size() + 7) & ~7U) : 0);
            });

    CameraMetadataPtr cm(allocate_camera_metadata(m.size() * 5 / 4, dataSize * 3 / 2));
    if (cm == nullptr) {
        ALOGE("%s: allocate_camera_metadata(%zu, %zu) failed", __func__, m.size(), dataSize);
        return std::nullopt;
    }

    unsigned badEntries = 0;
    for (const auto &[tag, value] : m) {
        if (value.count == 0) {
            continue;
        }
        const int tagType = get_camera_metadata_tag_type(tag);
        if (tagType < 0 || tagType >= NUM_TYPES) {
            ALOGE("%s: tag %u has invalid type %d", __func__, tag, tagType);
            ++badEntries;
            continue;
        }
        const size_t elementSize = camera_metadata_type_size[tagType];
        const size_t expectedDataSize = value.count * elementSize;

        if (value.data.size() != expectedDataSize) {
            ALOGE("%s: tag %s.%s(%u) size mismatch, expected=%zu actual=%zu", __func__,
                  get_camera_metadata_section_name(tag), get_camera_metadata_tag_name(tag), tag,
                  expectedDataSize, value.data.size());
            ++badEntries;
            continue;
        }
        if (add_camera_metadata_entry(cm.get(), tag, value.data.data(), value.count) != 0) {
            ALOGE("%s: failed to add tag %s.%s(%u), count=%u", __func__,
                  get_camera_metadata_section_name(tag), get_camera_metadata_tag_name(tag), tag,
                  value.count);
            return std::nullopt;
        }
    }

    if (badEntries > 0) {
        ALOGE("%s: %u malformed entries, refusing to build metadata", __func__, badEntries);
        return std::nullopt;
    }

    if (sort_camera_metadata(cm.get()) != 0) {
        ALOGE("%s: sort_camera_metadata failed", __func__);
        return std::nullopt;
    }

    return metadataCompactRaw(cm.get());
}

CameraMetadataMap parseCameraMetadataMap(const CameraMetadata &m) {
    CameraMetadataMap r;
    if (m.metadata.empty()) {
        return r;
    }

    const camera_metadata_t *raw = reinterpret_cast<const camera_metadata_t *>(m.metadata.data());
    size_t expectedSize = m.metadata.size();
    const int valid = validate_camera_metadata_structure(raw, &expectedSize);
    if (valid != 0 && valid != CAMERA_METADATA_VALIDATION_SHIFTED) {
        ALOGE("%s: malformed metadata, validate=%d", __func__, valid);
        return r;
    }

    const size_t n = get_camera_metadata_entry_count(raw);
    for (size_t i = 0; i < n; ++i) {
        camera_metadata_ro_entry_t e;
        if (get_camera_metadata_ro_entry(raw, i, &e) != 0) {
            ALOGW("%s: get_camera_metadata_ro_entry(%zu) failed", __func__, i);
            continue;
        }
        auto &v = r[e.tag];
        v.count = e.count;
        const size_t size = camera_metadata_type_size[e.type] * e.count;
        v.data.assign(e.data.u8, e.data.u8 + size);
    }
    return r;
}

void metadataSetShutterTimestamp(CameraMetadata *m, const int64_t shutterTimestampNs) {
    if (m == nullptr || m->metadata.empty()) {
        return;
    }

    camera_metadata_t *raw = reinterpret_cast<camera_metadata_t *>(m->metadata.data());
    camera_metadata_ro_entry_t entry;
    if (find_camera_metadata_ro_entry(raw, ANDROID_SENSOR_TIMESTAMP, &entry) != 0) {
        ALOGW("%s: ANDROID_SENSOR_TIMESTAMP absent", __func__);
        return;
    }
    if (update_camera_metadata_entry(raw, entry.index, &shutterTimestampNs, 1, nullptr) != 0) {
        ALOGW("%s: update ANDROID_SENSOR_TIMESTAMP failed", __func__);
    }
}

bool metadataFindEntry(const CameraMetadata &m, const uint32_t tag,
                       camera_metadata_ro_entry_t *entry) {
    if (m.metadata.empty()) {
        return false;
    }
    const camera_metadata_t *raw = reinterpret_cast<const camera_metadata_t *>(m.metadata.data());
    return find_camera_metadata_ro_entry(raw, tag, entry) == 0;
}

}  // namespace camera
}  // namespace sixyun
