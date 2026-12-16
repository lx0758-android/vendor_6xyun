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
#include <unistd.h>

#include <linux/videodev2.h>
#include <log/log.h>

#include "hw/RgaConverter.h"
#include "hw/RkispCapture.h"

namespace sixyun {
namespace camera {

namespace {

constexpr const char *kDevicePath = "/dev/video0";
constexpr int kBufferCount = 3;

int xioctl(int fd, unsigned long request, void *arg) {
    int r;
    do {
        r = ioctl(fd, request, arg);
    } while (r == -1 && errno == EINTR);
    return r;
}

constexpr unsigned int kOutputType = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE;
constexpr unsigned int kCaptureType = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;

}  // namespace

bool RgaConverter::configure(const int srcWidth, const int srcHeight, const int srcBufferHeight,
                             const int cropX, const int cropY, const int cropWidth,
                             const int cropHeight, const int dstWidth, const int dstVisibleHeight,
                             const int dstBufferHeight) {
    close();

    mSrcHeight = srcHeight;
    mSrcBufferHeight = srcBufferHeight;
    mDstVisibleHeight = dstVisibleHeight;
    mDstBufferHeight = dstBufferHeight;
    if (!openDevice()) {
        return false;
    }
    if (!setFormats(srcWidth, srcBufferHeight, dstWidth, dstBufferHeight)) {
        close();
        return false;
    }
    if (!setCrop(cropX, cropY, cropWidth, cropHeight)) {
        close();
        return false;
    }
    if (!setCompose(dstWidth, dstVisibleHeight)) {
        close();
        return false;
    }
    if (!requestDmabuf(kOutputType, kBufferCount) ||
        !requestDmabuf(kCaptureType, kBufferCount)) {
        close();
        return false;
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
    mOutputBusy.assign(mOutputCount, false);
    mCaptureBusy.assign(mCaptureCount, false);
    ALOGI("%s: %dx%d(buffer %dx%d) crop(%d,%d %dx%d) -> %dx%d (buffer %dx%d, stride %d -> %d, dmabuf)",
          __func__, mSrcWidth, mSrcHeight, mSrcWidth, mSrcBufferHeight, cropX, cropY,
          cropWidth, cropHeight, mDstWidth, mDstVisibleHeight, mDstWidth, mDstBufferHeight,
          mSrcStride, mDstStride);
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
                              const int dstBufferHeight) {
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
    mSrcBufferHeight = fmt.fmt.pix_mp.height;
    mSrcStride = fmt.fmt.pix_mp.plane_fmt[0].bytesperline;

    fmt = {};
    fmt.type = kCaptureType;
    fmt.fmt.pix_mp.width = dstWidth;
    fmt.fmt.pix_mp.height = dstBufferHeight;
    fmt.fmt.pix_mp.pixelformat = V4L2_PIX_FMT_NV12;
    fmt.fmt.pix_mp.field = V4L2_FIELD_NONE;
    fmt.fmt.pix_mp.num_planes = 1;
    if (xioctl(mFd, VIDIOC_S_FMT, &fmt) < 0) {
        ALOGE("%s: S_FMT capture %dx%d failed: %s", __func__, dstWidth, dstBufferHeight,
              strerror(errno));
        return false;
    }
    if (xioctl(mFd, VIDIOC_G_FMT, &fmt) < 0) {
        ALOGE("%s: G_FMT capture failed: %s", __func__, strerror(errno));
        return false;
    }
    mDstWidth = fmt.fmt.pix_mp.width;
    mDstBufferHeight = fmt.fmt.pix_mp.height;
    mDstStride = fmt.fmt.pix_mp.plane_fmt[0].bytesperline;

    if (mSrcWidth != srcWidth || mSrcBufferHeight != srcHeight || mDstWidth != dstWidth ||
        mDstBufferHeight != dstBufferHeight) {
        ALOGE("%s: driver adjusted format %dx%d -> %dx%d", __func__, mSrcWidth,
              mSrcBufferHeight, mDstWidth, mDstBufferHeight);
        ALOGE("%s: requested %dx%d -> %dx%d", __func__, srcWidth, srcHeight, dstWidth,
              dstBufferHeight);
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

bool RgaConverter::setCrop(const int cropX, const int cropY, const int cropWidth,
                           const int cropHeight) {
    struct v4l2_selection sel {};
    sel.type = kOutputType;
    sel.target = V4L2_SEL_TGT_CROP;
    sel.r.left = cropX;
    sel.r.top = cropY;
    sel.r.width = cropWidth;
    sel.r.height = cropHeight;
    if (xioctl(mFd, VIDIOC_S_SELECTION, &sel) < 0) {
        ALOGE("%s: S_SELECTION crop(%d,%d %dx%d) failed: %s", __func__, cropX, cropY,
              cropWidth, cropHeight, strerror(errno));
        return false;
    }
    return true;
}

bool RgaConverter::setCompose(const int dstWidth, const int dstVisibleHeight) {
    struct v4l2_selection sel {};
    sel.type = kCaptureType;
    sel.target = V4L2_SEL_TGT_COMPOSE;
    sel.r.left = 0;
    sel.r.top = 0;
    sel.r.width = dstWidth;
    sel.r.height = dstVisibleHeight;
    if (xioctl(mFd, VIDIOC_S_SELECTION, &sel) < 0) {
        ALOGE("%s: S_SELECTION compose(%dx%d) failed: %s", __func__, dstWidth,
              dstVisibleHeight, strerror(errno));
        return false;
    }
    return true;
}

bool RgaConverter::requestDmabuf(const unsigned int type, const int count) {
    struct v4l2_requestbuffers req {};
    req.count = count;
    req.type = type;
    req.memory = V4L2_MEMORY_DMABUF;
    if (xioctl(mFd, VIDIOC_REQBUFS, &req) < 0) {
        ALOGE("%s: REQBUFS type=%u(DMABUF) failed: %s", __func__, type, strerror(errno));
        return false;
    }
    if (req.count < 2) {
        ALOGE("%s: too few buffers for type=%u: %u", __func__, type, req.count);
        return false;
    }
    if (type == kOutputType) {
        mOutputCount = static_cast<int>(req.count);
    } else {
        mCaptureCount = static_cast<int>(req.count);
    }
    return true;
}

bool RgaConverter::queueDmabuf(const unsigned int type, const int index, const int fd,
                               const size_t length, const size_t dataOffset) {
    struct v4l2_buffer buf {};
    struct v4l2_plane planes[VIDEO_MAX_PLANES] {};
    buf.type = type;
    buf.memory = V4L2_MEMORY_DMABUF;
    buf.index = index;
    buf.length = 1;
    buf.m.planes = planes;
    planes[0].length = length;
    planes[0].m.fd = fd;
    planes[0].data_offset = dataOffset;
    if (xioctl(mFd, VIDIOC_QBUF, &buf) < 0) {
        ALOGE("%s: QBUF type=%u index=%d fd=%d failed: %s", __func__, type, index, fd,
              strerror(errno));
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
        buf.memory = V4L2_MEMORY_DMABUF;
        buf.length = 1;
        buf.m.planes = planes;
        if (xioctl(mFd, VIDIOC_DQBUF, &buf) == 0) {
            *index = static_cast<int>(buf.index);
            return true;
        }
        if (errno != EAGAIN) {
            return false;
        }
    }
    return false;
}

bool RgaConverter::dequeueNow(const unsigned int type, int *index) {
    struct v4l2_buffer buf {};
    struct v4l2_plane planes[VIDEO_MAX_PLANES] {};
    buf.type = type;
    buf.memory = V4L2_MEMORY_DMABUF;
    buf.length = 1;
    buf.m.planes = planes;
    if (xioctl(mFd, VIDIOC_DQBUF, &buf) < 0) {
        return false;
    }
    *index = static_cast<int>(buf.index);
    return true;
}

bool RgaConverter::scaleTo(const RkispFrame &src, const int dstFd, const size_t dstDataOffset) {
    if (!mStreaming || src.dmabufFd < 0 || dstFd < 0) {
        return false;
    }
    if (src.stride != mSrcStride || src.width != mSrcWidth || src.height != mSrcHeight) {
        ALOGW("%s: source geometry mismatch frame=%dx%d stride=%d vs rga=%dx%d(b%dx%d) stride=%d",
              __func__, src.width, src.height, src.stride, mSrcWidth, mSrcHeight,
              mSrcBufferHeight, mSrcStride);
        return false;
    }

    drainOutputs();
    int outputIndex = -1;
    for (int i = 0; i < mOutputCount; ++i) {
        if (!mOutputBusy[i]) {
            outputIndex = i;
            break;
        }
    }
    int captureIndex = -1;
    for (int i = 0; i < mCaptureCount; ++i) {
        if (!mCaptureBusy[i]) {
            captureIndex = i;
            break;
        }
    }
    if (outputIndex < 0 || captureIndex < 0) {
        ALOGE("%s: no free slot (out=%d cap=%d)", __func__, mOutputCount, mCaptureCount);
        return false;
    }

    const size_t required = static_cast<size_t>(mSrcStride) * mSrcBufferHeight * 3 / 2;
    const size_t length = src.length >= required ? src.length : required;
    size_t dstLength = static_cast<size_t>(mDstStride) * mDstBufferHeight * 3 / 2;
    if (dstDataOffset) {
        const size_t need = dstDataOffset +
                            static_cast<size_t>(mDstStride) * mDstVisibleHeight / 2;
        if (need > dstLength) {
            dstLength = need;
        }
    }
    if (!queueDmabuf(kOutputType, outputIndex, src.dmabufFd, length, src.uvOffset)) {
        return false;
    }
    mOutputBusy[outputIndex] = true;

    if (!queueDmabuf(kCaptureType, captureIndex, dstFd, dstLength, dstDataOffset)) {
        mOutputBusy[outputIndex] = false;
        drainOutputs();
        return false;
    }
    mCaptureBusy[captureIndex] = true;

    int index = -1;
    if (!dequeue(kCaptureType, &index, 300)) {
        mCaptureBusy[captureIndex] = false;
        drainOutputs();
        ALOGE("%s: capture timeout", __func__);
        return false;
    }
    if (index >= 0 && index < mCaptureCount) {
        mCaptureBusy[index] = false;
    }
    drainOutputs();
    return true;
}

void RgaConverter::release() { drainOutputs(); }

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

    struct v4l2_requestbuffers req {};
    req.type = kOutputType;
    req.memory = V4L2_MEMORY_DMABUF;
    xioctl(mFd, VIDIOC_REQBUFS, &req);
    req.type = kCaptureType;
    req.memory = V4L2_MEMORY_DMABUF;
    xioctl(mFd, VIDIOC_REQBUFS, &req);

    ::close(mFd);
    mFd = -1;
    mOutputCount = 0;
    mCaptureCount = 0;
    mOutputBusy.clear();
    mCaptureBusy.clear();
}

}  // namespace camera
}  // namespace sixyun
