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
#include <map>
#include <vector>

#include <android-base/unique_fd.h>
#include <cutils/native_handle.h>

#include <aidl/android/hardware/camera/device/StreamBuffer.h>
#include <aidl/android/hardware/common/NativeHandle.h>
#include <system/camera_metadata.h>

namespace sixyun {
namespace camera {

using ::aidl::android::hardware::camera::device::StreamBuffer;
using ::aidl::android::hardware::common::NativeHandle;

// 摄像机 buffer 的缓存。framework 只在首次使用某个 bufferId 时携带 native handle，
// 之后仅用 bufferId 引用；这里负责把 handle 导入 mapper 并保持到 session 结束。
struct CachedStreamBuffer {
    explicit CachedStreamBuffer(const StreamBuffer &sb);
    CachedStreamBuffer(CachedStreamBuffer &&rhs) noexcept;
    ~CachedStreamBuffer();

    int32_t getStreamId() const { return mStreamId; }
    int64_t getBufferId() const { return mBufferId; }
    const native_handle_t *getBuffer() const { return mBuffer; }
    // framework gralloc buffer 的 dmabuf fd（native handle 的第一个 fd）。
    int getDmabufFd() const;

    void importAcquireFence(const NativeHandle &fence);
    bool waitAcquireFence(unsigned timeoutMs);

    // 标记该 buffer 已完成，返回给 framework 的 StreamBuffer（不带 release fence，
    // 因为写入是同步完成的）。
    StreamBuffer finish(bool success);

    CachedStreamBuffer(const CachedStreamBuffer &) = delete;
    CachedStreamBuffer &operator=(const CachedStreamBuffer &) = delete;
    CachedStreamBuffer &operator=(CachedStreamBuffer &&) = delete;

private:
    const native_handle_t *mBuffer = nullptr;
    int64_t mBufferId = 0;
    android::base::unique_fd mAcquireFence;
    int32_t mStreamId = -1;
    bool mProcessed = true;
};

struct StreamBufferCache {
    StreamBufferCache() = default;

    CachedStreamBuffer *update(const StreamBuffer &sb);
    void remove(int64_t bufferId);
    void clear();

private:
    // std::map 保证 insert 之后已有元素的地址稳定。
    std::map<int64_t, CachedStreamBuffer> mCache;

    StreamBufferCache(const StreamBufferCache &) = delete;
    StreamBufferCache &operator=(const StreamBufferCache &) = delete;
};

}  // namespace camera
}  // namespace sixyun
