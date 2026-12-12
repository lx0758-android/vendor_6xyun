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

#define LOG_TAG "6xyun-camera-rga"

#include <cerrno>
#include <cstring>

#include <fcntl.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

#include <linux/videodev2.h>
#include <log/log.h>

#include "hw/RgaConverter.h"
#include "hw/RkispCapture.h"

namespace sixyun {
namespace camera {

namespace {

constexpr const char *kDevicePath = "/dev/video0";
constexpr int kBufferCount = 2;

int xioctl(int fd, unsigned long request, void *arg) {
    int r;
    do {
        r = ioctl(fd, request, arg);
    } while (r == -1 && errno == EINTR);
    return r;
}

void copyNv12(const uint8_t *srcY, int srcStride, const uint8_t *srcUv, int srcUvStride,
              uint8_t *dst, int dstStride, int width, int height) {
    for (int row = 0; row < height; ++row) {
        memcpy(dst + static_cast<size_t>(row) * dstStride,
               srcY + static_cast<size_t>(row) * srcStride, width);
    }
    uint8_t *dstUv = dst + static_cast<size_t>(dstStride) * height;
    for (int row = 0; row < height / 2; ++row) {
        memcpy(dstUv + static_cast<size_t>(row) * dstStride,
               srcUv + static_cast<size_t>(row) * srcUvStride, width);
    }
}

constexpr unsigned int kOutputType = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE;
constexpr unsigned int kCaptureType = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;

}  // namespace

bool RgaConverter::configure(const int srcWidth, const int srcHeight, const int dstWidth,
                             const int dstHeight) {
    close();

    if (!openDevice()) {
        return false;
    }
    if (!setFormats(srcWidth, srcHeight, dstWidth, dstHeight)) {
        close();
        return false;
    }
    if (!requestAndMap(kOutputType, kBufferCount, &mOutputBuffers) ||
        !requestAndMap(kCaptureType, kBufferCount, &mCaptureBuffers)) {
        close();
        return false;
    }

    for (int i = 0; i < static_cast<int>(mCaptureBuffers.size()); ++i) {
        if (!queue(kCaptureType, i, mCaptureBuffers[i].length)) {
            close();
            return false;
        }
    }

    unsigned int type = kOutputType;
    if (xioctl(mFd, VIDIOC_STREAMON, &type) < 0) {
        ALOGE("%s: STREAMON output failed: %s", __func__, strerror(errno));
        close();
        return false;
    }
    type = kCaptureType;
    if (xioctl(mFd, VIDIOC_STREAMON, &type) < 0) {
        ALOGE("%s: STREAMON capture failed: %s", __func__, strerror(errno));
        close();
        return false;
    }

    mStreaming = true;
    mCaptureIndex = -1;
    mOutputBusy.assign(mOutputBuffers.size(), false);
    ALOGI("%s: %dx%d -> %dx%d (stride %d -> %d)", __func__, mSrcWidth, mSrcHeight, mDstWidth,
          mDstHeight, mSrcStride, mDstStride);
    return true;
}

bool RgaConverter::openDevice() {
    mFd = ::open(kDevicePath, O_RDWR | O_NONBLOCK | O_CLOEXEC);
    if (mFd < 0) {
        ALOGE("%s: open(%s) failed: %s", __func__, kDevicePath, strerror(errno));
        return false;
    }

    struct v4l2_capability cap {};
    if (xioctl(mFd, VIDIOC_QUERYCAP, &cap) < 0) {
        ALOGE("%s: QUERYCAP failed: %s", __func__, strerror(errno));
        return false;
    }
    if (!(cap.capabilities & V4L2_CAP_VIDEO_M2M_MPLANE) &&
        !(cap.capabilities & V4L2_CAP_VIDEO_M2M)) {
        ALOGE("%s: not a V4L2 M2M device", __func__);
        return false;
    }
    return true;
}

bool RgaConverter::setFormats(const int srcWidth, const int srcHeight, const int dstWidth,
                              const int dstHeight) {
    struct v4l2_format fmt {};
    fmt.type = kOutputType;
    fmt.fmt.pix_mp.width = srcWidth;
    fmt.fmt.pix_mp.height = srcHeight;
    fmt.fmt.pix_mp.pixelformat = V4L2_PIX_FMT_NV12;
    fmt.fmt.pix_mp.field = V4L2_FIELD_NONE;
    fmt.fmt.pix_mp.num_planes = 1;
    if (xioctl(mFd, VIDIOC_S_FMT, &fmt) < 0) {
        ALOGE("%s: S_FMT output %dx%d failed: %s", __func__, srcWidth, srcHeight,
              strerror(errno));
        return false;
    }
    if (xioctl(mFd, VIDIOC_G_FMT, &fmt) < 0) {
        ALOGE("%s: G_FMT output failed: %s", __func__, strerror(errno));
        return false;
    }
    mSrcWidth = fmt.fmt.pix_mp.width;
    mSrcHeight = fmt.fmt.pix_mp.height;
    mSrcStride = fmt.fmt.pix_mp.plane_fmt[0].bytesperline;

    fmt = {};
    fmt.type = kCaptureType;
    fmt.fmt.pix_mp.width = dstWidth;
    fmt.fmt.pix_mp.height = dstHeight;
    fmt.fmt.pix_mp.pixelformat = V4L2_PIX_FMT_NV12;
    fmt.fmt.pix_mp.field = V4L2_FIELD_NONE;
    fmt.fmt.pix_mp.num_planes = 1;
    if (xioctl(mFd, VIDIOC_S_FMT, &fmt) < 0) {
        ALOGE("%s: S_FMT capture %dx%d failed: %s", __func__, dstWidth, dstHeight,
              strerror(errno));
        return false;
    }
    if (xioctl(mFd, VIDIOC_G_FMT, &fmt) < 0) {
        ALOGE("%s: G_FMT capture failed: %s", __func__, strerror(errno));
        return false;
    }
    mDstWidth = fmt.fmt.pix_mp.width;
    mDstHeight = fmt.fmt.pix_mp.height;
    mDstStride = fmt.fmt.pix_mp.plane_fmt[0].bytesperline;

    if (mSrcWidth != srcWidth || mSrcHeight != srcHeight || mDstWidth != dstWidth ||
        mDstHeight != dstHeight) {
        ALOGE("%s: driver adjusted format %dx%d -> %dx%d", __func__, mSrcWidth, mSrcHeight,
              mDstWidth, mDstHeight);
        return false;
    }
    if (mSrcStride <= 0) {
        mSrcStride = mSrcWidth;
    }
    if (mDstStride <= 0) {
        mDstStride = mDstWidth;
    }
    return true;
}

bool RgaConverter::requestAndMap(const unsigned int type, const int count,
                                 std::vector<MappedBuffer> *buffers) {
    struct v4l2_requestbuffers req {};
    req.count = count;
    req.type = type;
    req.memory = V4L2_MEMORY_MMAP;
    if (xioctl(mFd, VIDIOC_REQBUFS, &req) < 0) {
        ALOGE("%s: REQBUFS type=%u failed: %s", __func__, type, strerror(errno));
        return false;
    }
    if (req.count < 2) {
        ALOGE("%s: too few buffers for type=%u: %u", __func__, type, req.count);
        return false;
    }

    buffers->assign(req.count, {});
    for (uint32_t i = 0; i < req.count; ++i) {
        struct v4l2_buffer buf {};
        struct v4l2_plane planes[VIDEO_MAX_PLANES] {};
        buf.type = type;
        buf.memory = V4L2_MEMORY_MMAP;
        buf.index = i;
        buf.length = 1;
        buf.m.planes = planes;
        if (xioctl(mFd, VIDIOC_QUERYBUF, &buf) < 0) {
            ALOGE("%s: QUERYBUF type=%u index=%u failed: %s", __func__, type, i,
                  strerror(errno));
            return false;
        }
        const size_t length = planes[0].length;
        void *addr = mmap(nullptr, length, PROT_READ | PROT_WRITE, MAP_SHARED, mFd,
                          planes[0].m.mem_offset);
        if (addr == MAP_FAILED) {
            ALOGE("%s: mmap type=%u index=%u failed: %s", __func__, type, i, strerror(errno));
            return false;
        }
        (*buffers)[i].addr = addr;
        (*buffers)[i].length = length;
    }
    return true;
}

bool RgaConverter::queue(const unsigned int type, const int index, const size_t length) {
    struct v4l2_buffer buf {};
    struct v4l2_plane planes[VIDEO_MAX_PLANES] {};
    buf.type = type;
    buf.memory = V4L2_MEMORY_MMAP;
    buf.index = index;
    buf.length = 1;
    buf.m.planes = planes;
    planes[0].length = length;
    planes[0].bytesused = (type == kOutputType) ? length : 0;
    if (xioctl(mFd, VIDIOC_QBUF, &buf) < 0) {
        ALOGE("%s: QBUF type=%u index=%d failed: %s", __func__, type, index, strerror(errno));
        return false;
    }
    return true;
}

bool RgaConverter::dequeue(const unsigned int type, int *index, const int timeoutMs) {
    for (int attempt = 0; attempt < 5; ++attempt) {
        struct pollfd pfd {};
        pfd.fd = mFd;
        pfd.events = POLLIN | POLLERR;
        const int polled = poll(&pfd, 1, timeoutMs);
        if (polled <= 0) {
            return false;
        }

        struct v4l2_buffer buf {};
        struct v4l2_plane planes[VIDEO_MAX_PLANES] {};
        buf.type = type;
        buf.memory = V4L2_MEMORY_MMAP;
        buf.length = 1;
        buf.m.planes = planes;
        if (xioctl(mFd, VIDIOC_DQBUF, &buf) == 0) {
            *index = static_cast<int>(buf.index);
            return true;
        }
        if (errno != EAGAIN) {
            return false;
        }
        // poll 事件可能属于另一个队列，继续等。
    }
    return false;
}

bool RgaConverter::scale(const RkispFrame &src, Frame *out) {
    if (!mStreaming || mCaptureIndex >= 0 || src.data == nullptr || src.uv == nullptr) {
        return false;
    }
    if (mOutputBuffers.empty() || mCaptureBuffers.empty()) {
        return false;
    }

    drainOutputs();
    int outputIndex = -1;
    for (int i = 0; i < static_cast<int>(mOutputBusy.size()); ++i) {
        if (!mOutputBusy[i]) {
            outputIndex = i;
            break;
        }
    }
    if (outputIndex < 0) {
        ALOGE("%s: no free output buffer", __func__);
        return false;
    }

    MappedBuffer &output = mOutputBuffers[outputIndex];
    const size_t required = static_cast<size_t>(mSrcStride) * mSrcHeight * 3 / 2;
    if (required > output.length) {
        ALOGE("%s: output buffer too small (%zu > %zu)", __func__, required, output.length);
        return false;
    }

    copyNv12(src.data, src.stride, src.uv, src.uvStride, static_cast<uint8_t *>(output.addr),
             mSrcStride, mSrcWidth, mSrcHeight);

    if (!queue(kOutputType, outputIndex, output.length)) {
        return false;
    }
    mOutputBusy[outputIndex] = true;

    int index = -1;
    if (!dequeue(kCaptureType, &index, 300)) {
        drainOutputs();
        ALOGE("%s: capture timeout", __func__);
        return false;
    }
    mCaptureIndex = index;

    const MappedBuffer &capture = mCaptureBuffers[mCaptureIndex];
    out->data = static_cast<const uint8_t *>(capture.addr);
    out->length = capture.length;
    out->width = mDstWidth;
    out->height = mDstHeight;
    out->stride = mDstStride;
    out->uv = out->data + static_cast<size_t>(mDstStride) * mDstHeight;
    out->uvStride = mDstStride;
    return true;
}

void RgaConverter::release() {
    if (mCaptureIndex >= 0) {
        const size_t size = static_cast<size_t>(mDstStride) * mDstHeight * 3 / 2;
        const size_t length = mCaptureBuffers[mCaptureIndex].length;
        queue(kCaptureType, mCaptureIndex, length > size ? length : size);
        mCaptureIndex = -1;
    }
    drainOutputs();
}

bool RgaConverter::dequeueNow(const unsigned int type, int *index) {
    struct v4l2_buffer buf {};
    struct v4l2_plane planes[VIDEO_MAX_PLANES] {};
    buf.type = type;
    buf.memory = V4L2_MEMORY_MMAP;
    buf.length = 1;
    buf.m.planes = planes;
    if (xioctl(mFd, VIDIOC_DQBUF, &buf) < 0) {
        return false;
    }
    *index = static_cast<int>(buf.index);
    return true;
}

void RgaConverter::drainOutputs() {
    int index = -1;
    for (int i = 0; i < 4 && dequeueNow(kOutputType, &index); ++i) {
        if (index >= 0 && index < static_cast<int>(mOutputBusy.size())) {
            mOutputBusy[index] = false;
        }
    }
}

void RgaConverter::close() {
    if (mFd < 0) {
        return;
    }

    if (mStreaming) {
        unsigned int type = kOutputType;
        xioctl(mFd, VIDIOC_STREAMOFF, &type);
        type = kCaptureType;
        xioctl(mFd, VIDIOC_STREAMOFF, &type);
        mStreaming = false;
    }

    for (auto &b : mOutputBuffers) {
        if (b.addr != nullptr) {
            munmap(b.addr, b.length);
        }
    }
    for (auto &b : mCaptureBuffers) {
        if (b.addr != nullptr) {
            munmap(b.addr, b.length);
        }
    }
    mOutputBuffers.clear();
    mCaptureBuffers.clear();

    struct v4l2_requestbuffers req {};
    req.type = kOutputType;
    req.memory = V4L2_MEMORY_MMAP;
    xioctl(mFd, VIDIOC_REQBUFS, &req);
    req.type = kCaptureType;
    xioctl(mFd, VIDIOC_REQBUFS, &req);

    ::close(mFd);
    mFd = -1;
    mCaptureIndex = -1;
    mOutputBusy.clear();
}

}  // namespace camera
}  // namespace sixyun
