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

#define LOG_TAG "6xyun-camera-rkisp"

#include <cerrno>
#include <cstring>

#include <fcntl.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#include <linux/videodev2.h>
#include <log/log.h>

#include "hw/RkispCapture.h"

namespace sixyun {
namespace camera {

namespace {

constexpr int64_t kOneSecondNs = 1000000000LL;

int64_t nowNs() {
    struct timespec ts {};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return int64_t(ts.tv_sec) * kOneSecondNs + ts.tv_nsec;
}

int xioctl(int fd, unsigned long request, void *arg) {
    int r;
    do {
        r = ioctl(fd, request, arg);
    } while (r == -1 && errno == EINTR);
    return r;
}

}  // namespace

RkispCapture::~RkispCapture() { close(); }

bool RkispCapture::open(const std::string &path) {
    close();

    mFd = ::open(path.c_str(), O_RDWR | O_CLOEXEC);
    if (mFd < 0) {
        ALOGE("%s: open(%s) failed: %s", __func__, path.c_str(), strerror(errno));
        return false;
    }

    if (!queryCapabilities()) {
        close();
        return false;
    }

    mStopRequested = false;
    ALOGI("%s: %s opened, %s", __func__, path.c_str(),
          mMplane ? "multi-planar" : "single-planar");
    return true;
}

bool RkispCapture::queryCapabilities() {
    struct v4l2_capability cap {};
    if (xioctl(mFd, VIDIOC_QUERYCAP, &cap) < 0) {
        ALOGE("%s: VIDIOC_QUERYCAP failed: %s", __func__, strerror(errno));
        return false;
    }

    const uint32_t caps = cap.capabilities;
    if (caps & V4L2_CAP_VIDEO_CAPTURE_MPLANE) {
        mMplane = true;
    } else if (caps & V4L2_CAP_VIDEO_CAPTURE) {
        mMplane = false;
    } else {
        ALOGE("%s: '%s' is not a capture device", __func__, reinterpret_cast<char *>(cap.card));
        return false;
    }
    return true;
}

bool RkispCapture::setFormat(const int width, const int height) {
    if (mFd < 0) {
        return false;
    }

    struct v4l2_format fmt {};
    fmt.type = mMplane ? V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE : V4L2_BUF_TYPE_VIDEO_CAPTURE;

    if (mMplane) {
        fmt.fmt.pix_mp.width = width;
        fmt.fmt.pix_mp.height = height;
        fmt.fmt.pix_mp.pixelformat = V4L2_PIX_FMT_NV12;
        fmt.fmt.pix_mp.field = V4L2_FIELD_NONE;
        fmt.fmt.pix_mp.num_planes = 1;
    } else {
        fmt.fmt.pix.width = width;
        fmt.fmt.pix.height = height;
        fmt.fmt.pix.pixelformat = V4L2_PIX_FMT_NV12;
        fmt.fmt.pix.field = V4L2_FIELD_NONE;
    }

    if (xioctl(mFd, VIDIOC_S_FMT, &fmt) < 0) {
        ALOGE("%s: VIDIOC_S_FMT %dx%d NV12 failed: %s", __func__, width, height,
              strerror(errno));
        return false;
    }

    if (xioctl(mFd, VIDIOC_G_FMT, &fmt) < 0) {
        ALOGE("%s: VIDIOC_G_FMT failed: %s", __func__, strerror(errno));
        return false;
    }

    int actualW;
    int actualH;
    uint32_t pixelFormat;
    if (mMplane) {
        actualW = fmt.fmt.pix_mp.width;
        actualH = fmt.fmt.pix_mp.height;
        pixelFormat = fmt.fmt.pix_mp.pixelformat;
        mNumPlanes = fmt.fmt.pix_mp.num_planes;
        mStride = fmt.fmt.pix_mp.plane_fmt[0].bytesperline;
        mUvStride = mStride;
    } else {
        actualW = fmt.fmt.pix.width;
        actualH = fmt.fmt.pix.height;
        pixelFormat = fmt.fmt.pix.pixelformat;
        mNumPlanes = 1;
        mStride = fmt.fmt.pix.bytesperline;
        mUvStride = mStride;
    }

    if (actualW != width || actualH != height || pixelFormat != V4L2_PIX_FMT_NV12) {
        ALOGE("%s: driver adjusted format to %dx%d fmt=0x%x", __func__, actualW, actualH,
              pixelFormat);
        return false;
    }
    if (mStride <= 0) {
        mStride = width;
    }
    if (mUvStride <= 0) {
        mUvStride = mStride;
    }

    mWidth = actualW;
    mHeight = actualH;
    ALOGI("%s: %dx%d NV12 stride=%d planes=%d", __func__, mWidth, mHeight, mStride, mNumPlanes);
    return true;
}

bool RkispCapture::requestBuffers(const int count) {
    if (mFd < 0) {
        return false;
    }

    struct v4l2_requestbuffers req {};
    req.count = count;
    req.type = mMplane ? V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE : V4L2_BUF_TYPE_VIDEO_CAPTURE;
    req.memory = V4L2_MEMORY_MMAP;

    if (xioctl(mFd, VIDIOC_REQBUFS, &req) < 0) {
        ALOGE("%s: VIDIOC_REQBUFS failed: %s", __func__, strerror(errno));
        return false;
    }
    if (req.count < 2) {
        ALOGE("%s: too few buffers: %u", __func__, req.count);
        return false;
    }

    mBuffers.assign(req.count, {});
    for (uint32_t i = 0; i < req.count; ++i) {
        struct v4l2_buffer buf {};
        struct v4l2_plane planes[VIDEO_MAX_PLANES] {};
        buf.type = req.type;
        buf.memory = V4L2_MEMORY_MMAP;
        buf.index = i;
        if (mMplane) {
            buf.length = mNumPlanes;
            buf.m.planes = planes;
        }

        if (xioctl(mFd, VIDIOC_QUERYBUF, &buf) < 0) {
            ALOGE("%s: VIDIOC_QUERYBUF(%u) failed: %s", __func__, i, strerror(errno));
            return false;
        }

        for (int p = 0; p < mNumPlanes; ++p) {
            const size_t length = mMplane ? planes[p].length : buf.length;
            const off_t offset = mMplane ? planes[p].m.mem_offset : buf.m.offset;
            void *addr = mmap(nullptr, length, PROT_READ | PROT_WRITE, MAP_SHARED, mFd, offset);
            if (addr == MAP_FAILED) {
                ALOGE("%s: mmap(%u, plane %d) failed: %s", __func__, i, p, strerror(errno));
                return false;
            }
            mBuffers[i].planes.push_back(addr);
            mBuffers[i].lengths.push_back(length);
        }
    }

    ALOGI("%s: %zu buffers mapped", __func__, mBuffers.size());
    return true;
}

bool RkispCapture::start() {
    if (mFd < 0 || mBuffers.empty()) {
        return false;
    }

    for (size_t i = 0; i < mBuffers.size(); ++i) {
        if (!queueFrame(static_cast<int>(i))) {
            return false;
        }
    }

    v4l2_buf_type type =
            mMplane ? V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE : V4L2_BUF_TYPE_VIDEO_CAPTURE;
    if (xioctl(mFd, VIDIOC_STREAMON, &type) < 0) {
        ALOGE("%s: VIDIOC_STREAMON failed: %s", __func__, strerror(errno));
        return false;
    }

    mStreaming = true;
    mStopRequested = false;
    return true;
}

void RkispCapture::stop() {
    if (mFd < 0 || !mStreaming) {
        return;
    }
    mStopRequested = true;

    v4l2_buf_type type =
            mMplane ? V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE : V4L2_BUF_TYPE_VIDEO_CAPTURE;
    if (xioctl(mFd, VIDIOC_STREAMOFF, &type) < 0) {
        ALOGW("%s: VIDIOC_STREAMOFF failed: %s", __func__, strerror(errno));
    }
    mStreaming = false;
}

void RkispCapture::close() {
    if (mFd < 0) {
        return;
    }

    stop();
    unmapBuffers();

    struct v4l2_requestbuffers req {};
    req.count = 0;
    req.type = mMplane ? V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE : V4L2_BUF_TYPE_VIDEO_CAPTURE;
    req.memory = V4L2_MEMORY_MMAP;
    if (xioctl(mFd, VIDIOC_REQBUFS, &req) < 0) {
        ALOGW("%s: release buffers failed: %s", __func__, strerror(errno));
    }

    ::close(mFd);
    mFd = -1;
    mWidth = 0;
    mHeight = 0;
    mStride = 0;
    mUvStride = 0;
    mNumPlanes = 0;
}

void RkispCapture::unmapBuffers() {
    for (auto &b : mBuffers) {
        for (size_t p = 0; p < b.planes.size(); ++p) {
            if (b.planes[p] != nullptr) {
                munmap(b.planes[p], b.lengths[p]);
            }
        }
    }
    mBuffers.clear();
}

bool RkispCapture::dequeueFrame(RkispFrame *frame, const int timeoutMs) {
    // 单次请求最多等 2 秒；避免 sensor/DPHY 异常时无限占用 framework buffer。
    const int64_t deadline = nowNs() + 2LL * kOneSecondNs;
    while (!mStopRequested) {
        if (dequeueRaw(timeoutMs, frame)) {
            return true;
        }
        if (errno != EAGAIN && errno != EINTR) {
            ALOGE("%s: dequeue failed: %s", __func__, strerror(errno));
            return false;
        }
        if (nowNs() >= deadline) {
            ALOGW("%s: no frame in 2s", __func__);
            return false;
        }
    }
    return false;
}

bool RkispCapture::dequeueRaw(const int timeoutMs, RkispFrame *frame) {
    struct pollfd pfd {};
    pfd.fd = mFd;
    pfd.events = POLLIN | POLLERR;

    const int polled = poll(&pfd, 1, timeoutMs);
    if (polled < 0) {
        return false;
    }
    if (polled == 0) {
        errno = EAGAIN;
        return false;
    }

    struct v4l2_buffer buf {};
    struct v4l2_plane planes[VIDEO_MAX_PLANES] {};
    buf.type = mMplane ? V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE : V4L2_BUF_TYPE_VIDEO_CAPTURE;
    buf.memory = V4L2_MEMORY_MMAP;
    if (mMplane) {
        buf.length = mNumPlanes;
        buf.m.planes = planes;
    }

    if (xioctl(mFd, VIDIOC_DQBUF, &buf) < 0) {
        return false;
    }
    if (buf.index >= mBuffers.size()) {
        ALOGE("%s: invalid buffer index %u", __func__, buf.index);
        return false;
    }

    const MappedBuffer &b = mBuffers[buf.index];
    frame->index = static_cast<int>(buf.index);
    frame->data = static_cast<const uint8_t *>(b.planes[0]);
    frame->length = b.lengths[0];
    frame->width = mWidth;
    frame->height = mHeight;
    frame->stride = mStride;

    if (mNumPlanes > 1 && b.planes.size() > 1) {
        frame->uv = static_cast<const uint8_t *>(b.planes[1]);
        frame->uvLength = b.lengths[1];
        frame->uvStride = mUvStride;
    } else {
        frame->uv = frame->data + static_cast<size_t>(mStride) * mHeight;
        frame->uvLength = frame->length > static_cast<size_t>(mStride) * mHeight
                                  ? frame->length - static_cast<size_t>(mStride) * mHeight
                                  : 0;
        frame->uvStride = mStride;
    }

    if (buf.timestamp.tv_sec != 0 || buf.timestamp.tv_usec != 0) {
        frame->timestampNs =
                int64_t(buf.timestamp.tv_sec) * kOneSecondNs + int64_t(buf.timestamp.tv_usec) * 1000;
    } else {
        frame->timestampNs = nowNs();
    }
    return true;
}

bool RkispCapture::queueFrame(const int index) {
    if (mFd < 0 || index < 0 || index >= static_cast<int>(mBuffers.size())) {
        return false;
    }

    struct v4l2_buffer buf {};
    struct v4l2_plane planes[VIDEO_MAX_PLANES] {};
    buf.type = mMplane ? V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE : V4L2_BUF_TYPE_VIDEO_CAPTURE;
    buf.memory = V4L2_MEMORY_MMAP;
    buf.index = index;
    if (mMplane) {
        buf.length = mNumPlanes;
        buf.m.planes = planes;
        for (int p = 0; p < mNumPlanes; ++p) {
            planes[p].length = mBuffers[index].lengths[p];
        }
    }

    if (xioctl(mFd, VIDIOC_QBUF, &buf) < 0) {
        ALOGE("%s: VIDIOC_QBUF(%d) failed: %s", __func__, index, strerror(errno));
        return false;
    }
    return true;
}

}  // namespace camera
}  // namespace sixyun
