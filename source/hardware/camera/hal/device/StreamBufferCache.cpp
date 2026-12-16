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

#define LOG_TAG "6xyun-camera-buffer"

#include <algorithm>
#include <cstring>
#include <fcntl.h>
#include <inttypes.h>
#include <utility>

#include <log/log.h>
#include <sync/sync.h>
#include <ui/GraphicBufferMapper.h>
#include <utils/Errors.h>

#include "device/StreamBufferCache.h"

namespace sixyun {
namespace camera {

using android::base::unique_fd;
using ::aidl::android::hardware::camera::device::BufferStatus;

namespace {

const native_handle_t *importAidlNativeHandle(const NativeHandle &anh) {
    typedef decltype(native_handle_t::version) T;
    std::vector<T> data(sizeof(native_handle_t) / sizeof(T) + anh.fds.size() +
                        anh.ints.size());

    native_handle_t *h = native_handle_init(reinterpret_cast<char *>(&data[0]), anh.fds.size(),
                                            anh.ints.size());
    std::transform(anh.fds.begin(), anh.fds.end(), &h->data[0],
                   [](const ndk::ScopedFileDescriptor &sfd) { return sfd.get(); });
    std::copy(anh.ints.begin(), anh.ints.end(), &h->data[anh.fds.size()]);

    const native_handle_t *imported = nullptr;
    if (android::GraphicBufferMapper::get().importBufferNoValidate(h, &imported) !=
        android::NO_ERROR) {
        ALOGE("%s: importBufferNoValidate failed", __func__);
        return nullptr;
    }
    return imported;
}

unique_fd importAidlNativeHandleFence(const NativeHandle &nh) {
    const size_t nfds = nh.fds.size();
    const size_t nints = nh.ints.size();

    if (nints != 0) {
        return unique_fd();
    }
    if (nfds == 0) {
        return unique_fd();
    }
    if (nfds != 1) {
        ALOGE("%s: unexpected fence shape nfds=%zu", __func__, nfds);
        return unique_fd();
    }
    const int fd = fcntl(nh.fds.front().get(), F_DUPFD_CLOEXEC, 0);
    if (fd < 0) {
        ALOGE("%s: fcntl failed: %s", __func__, strerror(errno));
        return unique_fd();
    }
    return unique_fd(fd);
}

}  // namespace

CachedStreamBuffer::CachedStreamBuffer(const StreamBuffer &sb)
    : mBuffer(importAidlNativeHandle(sb.buffer)),
      mBufferId(sb.bufferId),
      mAcquireFence(importAidlNativeHandleFence(sb.acquireFence)),
      mStreamId(sb.streamId) {
    if (mBuffer == nullptr || mBufferId == 0 || mStreamId < 0) {
        ALOGE("%s: invalid buffer id=%" PRId64 " stream=%d", __func__, mBufferId, mStreamId);
    }
    mProcessed = false;
}

CachedStreamBuffer::CachedStreamBuffer(CachedStreamBuffer &&rhs) noexcept
    : mBuffer(std::exchange(rhs.mBuffer, nullptr)),
      mBufferId(std::exchange(rhs.mBufferId, 0)),
      mAcquireFence(std::exchange(rhs.mAcquireFence, {})),
      mStreamId(std::exchange(rhs.mStreamId, -1)),
      mProcessed(std::exchange(rhs.mProcessed, true)) {}

CachedStreamBuffer::~CachedStreamBuffer() {
    if (mBuffer != nullptr) {
        if (android::GraphicBufferMapper::get().freeBuffer(mBuffer) != android::NO_ERROR) {
            ALOGE("%s: freeBuffer failed", __func__);
        }
    }
}

int CachedStreamBuffer::getDmabufFd() const {
    if (mBuffer == nullptr || mBuffer->numFds <= 0) {
        return -1;
    }
    return mBuffer->data[0];
}

void CachedStreamBuffer::importAcquireFence(const NativeHandle &fence) {
    mAcquireFence = importAidlNativeHandleFence(fence);
    mProcessed = false;
}

bool CachedStreamBuffer::waitAcquireFence(const unsigned timeoutMs) {
    if (!mAcquireFence.ok()) {
        return true;
    }
    if (sync_wait(mAcquireFence.get(), timeoutMs) != 0) {
        ALOGE("%s: sync_wait failed: %s", __func__, strerror(errno));
        return false;
    }
    mAcquireFence.reset();
    return true;
}

StreamBuffer CachedStreamBuffer::finish(const bool success) {
    StreamBuffer sb;
    sb.streamId = mStreamId;
    sb.bufferId = mBufferId;
    sb.status = success ? BufferStatus::OK : BufferStatus::ERROR;
    sb.acquireFence = {};
    sb.releaseFence = {};
    if (mAcquireFence.ok()) {
        // 没有等到 acquire fence 就把 buffer 归还时，把它转交成 release fence。
        NativeHandle release;
        release.fds.emplace_back(mAcquireFence.release());
        sb.releaseFence = std::move(release);
    }
    mProcessed = true;
    return sb;
}

CachedStreamBuffer *StreamBufferCache::update(const StreamBuffer &sb) {
    const auto [it, inserted] = mCache.try_emplace(sb.bufferId, sb);
    CachedStreamBuffer *csb = &it->second;
    if (!inserted) {
        csb->importAcquireFence(sb.acquireFence);
    }
    return csb;
}

void StreamBufferCache::remove(const int64_t bufferId) { mCache.erase(bufferId); }

void StreamBufferCache::clear() { mCache.clear(); }

}  // namespace camera
}  // namespace sixyun
