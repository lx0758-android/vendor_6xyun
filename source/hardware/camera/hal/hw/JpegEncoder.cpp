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

#define LOG_TAG "CameraJpeg"

#include "hw/JpegEncoder.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/videodev2.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

#include <algorithm>
#include <cstring>
#include <ctime>
#include <string>
#include <vector>

#include <android-base/properties.h>
#include <log/log.h>
#include <ui/GraphicBufferMapper.h>
#include <ui/Rect.h>

#include <aidl/android/hardware/graphics/common/BufferUsage.h>

#include "common/JpegBlob.h"

using ::aidl::android::hardware::graphics::common::BufferUsage;

namespace sixyun {
namespace camera {
namespace {

int xioctl(int fd, unsigned long request, void *arg) {
    int ret;
    do {
        ret = ::ioctl(fd, request, arg);
    } while (ret < 0 && errno == EINTR);
    return ret;
}

// 把 MPLANE 队列的缓冲全部 MMAP 出来。
bool mapBuffers(int fd, v4l2_buf_type type, std::vector<JpegEncoder::Buffer> *buffers) {
    v4l2_requestbuffers req {};
    req.count = 2;
    req.type = type;
    req.memory = V4L2_MEMORY_MMAP;
    if (xioctl(fd, VIDIOC_REQBUFS, &req) < 0 || req.count < 1) {
        ALOGE("VIDIOC_REQBUFS(type=%d) failed: %s", type, strerror(errno));
        return false;
    }
    for (uint32_t i = 0; i < req.count; ++i) {
        v4l2_buffer buf {};
        v4l2_plane planes[VIDEO_MAX_PLANES] {};
        buf.type = type;
        buf.memory = V4L2_MEMORY_MMAP;
        buf.index = i;
        buf.m.planes = planes;
        buf.length = VIDEO_MAX_PLANES;
        if (xioctl(fd, VIDIOC_QUERYBUF, &buf) < 0) {
            ALOGE("VIDIOC_QUERYBUF(%u) failed: %s", i, strerror(errno));
            return false;
        }
        JpegEncoder::Buffer buffer;
        for (uint32_t p = 0; p < buf.length; ++p) {
            void *addr = mmap(nullptr, planes[p].length, PROT_READ | PROT_WRITE, MAP_SHARED, fd,
                              static_cast<off_t>(planes[p].m.mem_offset));
            if (addr == MAP_FAILED) {
                ALOGE("mmap plane %u failed: %s", p, strerror(errno));
                return false;
            }
            buffer.planes.push_back(JpegEncoder::Plane{addr, planes[p].length});
        }
        buffers->push_back(std::move(buffer));
    }
    return true;
}


void put16(std::string *out, uint16_t value) {
    out->push_back(static_cast<char>(value & 0xff));
    out->push_back(static_cast<char>(value >> 8));
}

void put32(std::string *out, uint32_t value) {
    for (int i = 0; i < 4; ++i) {
        out->push_back(static_cast<char>((value >> (8 * i)) & 0xff));
    }
}

std::string nowString() {
    char buffer[20] = {};
    const time_t now = time(nullptr);
    struct tm local {};
    localtime_r(&now, &local);
    strftime(buffer, sizeof(buffer), "%Y:%m:%d %H:%M:%S", &local);
    return buffer;
}

// Hantro 只输出裸 JPEG。Camera2 应用保存时会用 ExifInterface 把收到的 EXIF
// 原样写回（Storage.addImage -> writeExif），所以 HAL 必须自己带最小 EXIF，
// 否则 DateTime/Make/Model 全缺失，相册里的拍摄时间与普通拍照不一致。
std::vector<uint8_t> insertExif(const uint8_t *jpeg, size_t size) {
    std::vector<uint8_t> result;
    if (jpeg == nullptr || size < 4 || jpeg[0] != 0xFF || jpeg[1] != 0xD8) {
        return result;
    }
    std::string make = ::android::base::GetProperty("ro.product.manufacturer", "");
    std::string model = ::android::base::GetProperty("ro.product.model", "");
    if (make.empty()) {
        make = "Android";
    }
    if (model.empty()) {
        model = "Android";
    }
    make.push_back('\0');
    model.push_back('\0');
    const std::string date = nowString() + '\0';  // 20 字节，含结尾 0

    // TIFF 布局：8 字节头 + IFD0(5 项) + 数据区 + ExifIFD(3 项) + 数据区。
    const uint32_t kIfd0Offset = 8;
    const uint32_t kIfd0Size = 2 + 5 * 12 + 4;
    const uint32_t makeOffset = kIfd0Offset + kIfd0Size;
    const uint32_t modelOffset = makeOffset + static_cast<uint32_t>(make.size());
    const uint32_t dateOffset = modelOffset + static_cast<uint32_t>(model.size());
    uint32_t exifIfdOffset = dateOffset + static_cast<uint32_t>(date.size());
    if (exifIfdOffset & 1) {
        ++exifIfdOffset;
    }
    const uint32_t kExifIfdSize = 2 + 3 * 12 + 4;
    const uint32_t dateOrigOffset = exifIfdOffset + kExifIfdSize;

    std::string tiff = "II";
    put16(&tiff, 42);
    put32(&tiff, kIfd0Offset);

    put16(&tiff, 5);
    // Make
    put16(&tiff, 0x010F);
    put16(&tiff, 2);
    put32(&tiff, static_cast<uint32_t>(make.size()));
    put32(&tiff, makeOffset);
    // Model
    put16(&tiff, 0x0110);
    put16(&tiff, 2);
    put32(&tiff, static_cast<uint32_t>(model.size()));
    put32(&tiff, modelOffset);
    // Orientation = 1（正常）
    put16(&tiff, 0x0112);
    put16(&tiff, 3);
    put32(&tiff, 1);
    put16(&tiff, 1);
    put16(&tiff, 0);
    // DateTime
    put16(&tiff, 0x0132);
    put16(&tiff, 2);
    put32(&tiff, static_cast<uint32_t>(date.size()));
    put32(&tiff, dateOffset);
    // ExifIFDPointer
    put16(&tiff, 0x8769);
    put16(&tiff, 4);
    put32(&tiff, 1);
    put32(&tiff, exifIfdOffset);
    put32(&tiff, 0);  // 下一个 IFD

    tiff += make;
    tiff += model;
    tiff += date;
    if (tiff.size() & 1) {
        tiff.push_back('\0');
    }
    // ExifIFD
    put16(&tiff, 3);
    put16(&tiff, 0x9003);  // DateTimeOriginal
    put16(&tiff, 2);
    put32(&tiff, static_cast<uint32_t>(date.size()));
    put32(&tiff, dateOrigOffset);
    put16(&tiff, 0x9004);  // DateTimeDigitized
    put16(&tiff, 2);
    put32(&tiff, static_cast<uint32_t>(date.size()));
    put32(&tiff, dateOrigOffset + static_cast<uint32_t>(date.size()));
    put16(&tiff, 0x9000);  // ExifVersion "0220"，4 字节内联
    put16(&tiff, 7);
    put32(&tiff, 4);
    tiff += "0220";
    put32(&tiff, 0);  // 下一个 IFD
    tiff += date;
    tiff += date;

    const uint16_t app1Length = static_cast<uint16_t>(2 + 6 + tiff.size());
    result.reserve(size + 6 + tiff.size() + 4);
    result.push_back(0xFF);
    result.push_back(0xD8);
    result.push_back(0xFF);
    result.push_back(0xE1);
    result.push_back(static_cast<uint8_t>(app1Length >> 8));
    result.push_back(static_cast<uint8_t>(app1Length & 0xff));
    const char kExifHeader[6] = {'E', 'x', 'i', 'f', 0, 0};
    result.insert(result.end(), kExifHeader, kExifHeader + 6);
    result.insert(result.end(), tiff.begin(), tiff.end());
    result.insert(result.end(), jpeg + 2, jpeg + size);
    return result;
}

}  // namespace

JpegEncoder::~JpegEncoder() {
    close();
}

bool JpegEncoder::open(const std::string &path) {
    if (mFd >= 0) {
        return true;
    }
    mFd = ::open(path.c_str(), O_RDWR | O_CLOEXEC);
    if (mFd < 0) {
        ALOGE("open %s failed: %s", path.c_str(), strerror(errno));
        return false;
    }
    v4l2_capability cap {};
    if (xioctl(mFd, VIDIOC_QUERYCAP, &cap) < 0 ||
        !(cap.capabilities & V4L2_CAP_VIDEO_M2M_MPLANE)) {
        ALOGE("%s is not a M2M MPLANE device", path.c_str());
        ::close(mFd);
        mFd = -1;
        return false;
    }
    ALOGI("JPEG encoder opened: %s (%s)", path.c_str(), reinterpret_cast<char *>(cap.card));
    return true;
}

void JpegEncoder::teardown() {
    if (mFd < 0) {
        return;
    }
    if (mStreaming) {
        v4l2_buf_type outType = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE;
        v4l2_buf_type capType = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
        xioctl(mFd, VIDIOC_STREAMOFF, &outType);
        xioctl(mFd, VIDIOC_STREAMOFF, &capType);
        mStreaming = false;
    }
    for (auto &buffer : mOut) {
        for (auto &plane : buffer.planes) {
            if (plane.addr != nullptr) {
                munmap(plane.addr, plane.length);
            }
        }
    }
    for (auto &buffer : mCap) {
        for (auto &plane : buffer.planes) {
            if (plane.addr != nullptr) {
                munmap(plane.addr, plane.length);
            }
        }
    }
    mOut.clear();
    mCap.clear();
    v4l2_requestbuffers req {};
    req.count = 0;
    req.memory = V4L2_MEMORY_MMAP;
    req.type = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE;
    xioctl(mFd, VIDIOC_REQBUFS, &req);
    req.type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
    xioctl(mFd, VIDIOC_REQBUFS, &req);
    mWidth = 0;
    mHeight = 0;
    mQuality = 0;
    mJpegSize = 0;
}

void JpegEncoder::close() {
    teardown();
    if (mFd >= 0) {
        ::close(mFd);
        mFd = -1;
    }
}

bool JpegEncoder::setup(const int width, const int height, const int quality) {
    if (mFd < 0) {
        return false;
    }
    if (mStreaming && mWidth == width && mHeight == height && mQuality == quality) {
        return true;
    }
    teardown();

    // 顺序很重要：Hantro 在设置 CAPTURE 格式时会调用 hantro_reset_raw_fmt()
    // 把 OUTPUT 格式重置为默认（YUV420M，3 平面）。因此必须先设 CAPTURE(JPEG)，
    // 再设 OUTPUT(NV12M)，否则 REQBUFS 拿到的是 3 平面队列，QBUF 只给 2 个
    // plane 会返回 -EINVAL。
    v4l2_format cap {};
    cap.type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
    cap.fmt.pix_mp.width = width;
    cap.fmt.pix_mp.height = height;
    cap.fmt.pix_mp.pixelformat = V4L2_PIX_FMT_JPEG;
    cap.fmt.pix_mp.field = V4L2_FIELD_NONE;
    cap.fmt.pix_mp.num_planes = 1;
    cap.fmt.pix_mp.plane_fmt[0].sizeimage = static_cast<uint32_t>(width) * height * 2;
    if (xioctl(mFd, VIDIOC_S_FMT, &cap) < 0) {
        ALOGE("S_FMT CAPTURE(JPEG %dx%d) failed: %s", width, height, strerror(errno));
        return false;
    }
    const int codedWidth = static_cast<int>(cap.fmt.pix_mp.width);
    const int codedHeight = static_cast<int>(cap.fmt.pix_mp.height);

    v4l2_format out {};
    out.type = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE;
    out.fmt.pix_mp.width = codedWidth;
    out.fmt.pix_mp.height = codedHeight;
    out.fmt.pix_mp.pixelformat = V4L2_PIX_FMT_NV12M;
    out.fmt.pix_mp.field = V4L2_FIELD_NONE;
    out.fmt.pix_mp.num_planes = 2;
    out.fmt.pix_mp.plane_fmt[0].sizeimage = static_cast<uint32_t>(codedWidth) * codedHeight;
    out.fmt.pix_mp.plane_fmt[0].bytesperline = static_cast<uint32_t>(codedWidth);
    out.fmt.pix_mp.plane_fmt[1].sizeimage = static_cast<uint32_t>(codedWidth) * codedHeight / 2;
    out.fmt.pix_mp.plane_fmt[1].bytesperline = static_cast<uint32_t>(codedWidth);
    if (xioctl(mFd, VIDIOC_S_FMT, &out) < 0) {
        ALOGE("S_FMT OUTPUT(NV12M %dx%d) failed: %s", codedWidth, codedHeight, strerror(errno));
        return false;
    }

    // Hantro 的 frmsize step 是 16，2592x1944 会被对齐成 2592x1952。
    // 驱动支持 OUTPUT 队列 CROP：源仍按宏块对齐编码，但 JPEG SOF 中的
    // 输出尺寸使用裁剪后的可见尺寸（高度可为任意值，宽度需 4 对齐）。
    // 不设置时照片会多出底部 8 行填充。
    bool cropSet = false;
    if (codedWidth != width || codedHeight != height) {
        v4l2_selection sel {};
        sel.type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
        sel.target = V4L2_SEL_TGT_CROP;
        sel.r.left = 0;
        sel.r.top = 0;
        sel.r.width = width;
        sel.r.height = height;
        if (xioctl(mFd, VIDIOC_S_SELECTION, &sel) < 0) {
            ALOGW("JPEG crop %dx%d failed: %s; keep aligned %dx%d", width, height,
                  strerror(errno), codedWidth, codedHeight);
        } else {
            cropSet = true;
        }
    }

    v4l2_control ctl {};
    ctl.id = V4L2_CID_JPEG_COMPRESSION_QUALITY;
    ctl.value = std::clamp(quality, 1, 100);
    if (xioctl(mFd, VIDIOC_S_CTRL, &ctl) < 0) {
        ALOGW("set JPEG quality %d failed: %s", ctl.value, strerror(errno));
    }

    if (!mapBuffers(mFd, V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE, &mOut) ||
        !mapBuffers(mFd, V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE, &mCap)) {
        teardown();
        return false;
    }

    for (uint32_t i = 0; i < mCap.size(); ++i) {
        v4l2_buffer buf {};
        v4l2_plane planes[VIDEO_MAX_PLANES] {};
        buf.type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
        buf.memory = V4L2_MEMORY_MMAP;
        buf.index = i;
        buf.m.planes = planes;
        buf.length = 1;
        if (xioctl(mFd, VIDIOC_QBUF, &buf) < 0) {
            ALOGE("queue capture buffer %u failed: %s", i, strerror(errno));
            teardown();
            return false;
        }
    }

    v4l2_buf_type capType = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
    if (xioctl(mFd, VIDIOC_STREAMON, &capType) < 0) {
        ALOGE("STREAMON capture failed: %s", strerror(errno));
        teardown();
        return false;
    }
    v4l2_buf_type outType = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE;
    if (xioctl(mFd, VIDIOC_STREAMON, &outType) < 0) {
        ALOGE("STREAMON output failed: %s", strerror(errno));
        teardown();
        return false;
    }

    mWidth = codedWidth;
    mHeight = codedHeight;
    mQuality = quality;
    mStreaming = true;
    ALOGI("JPEG encoder configured: src=%dx%d coded=%dx%d visible=%dx%d crop=%d quality=%d",
          width, height, mWidth, mHeight, cropSet ? width : mWidth, cropSet ? height : mHeight,
          cropSet ? 1 : 0, mQuality);
    return true;
}

bool JpegEncoder::queueOutput(const RkispFrame &frame) {
    if (mOut.empty()) {
        return false;
    }
    Buffer &buffer = mOut[0];
    auto *dstY = static_cast<uint8_t *>(buffer.planes[0].addr);
    auto *dstUV = static_cast<uint8_t *>(buffer.planes[1].addr);

    const int copyWidth = std::min(frame.width, mWidth);
    const int lumaRows = std::min(frame.height, mHeight);
    for (int row = 0; row < lumaRows; ++row) {
        memcpy(dstY + static_cast<size_t>(row) * mWidth,
               frame.data + static_cast<size_t>(row) * frame.stride, copyWidth);
    }
    // 对齐补出的行填成黑色（limited range Y=16）。
    for (int row = lumaRows; row < mHeight; ++row) {
        memset(dstY + static_cast<size_t>(row) * mWidth, 16, mWidth);
    }

    const int srcChromaRows = frame.height / 2;
    const int dstChromaRows = mHeight / 2;
    const int chromaRows = std::min(srcChromaRows, dstChromaRows);
    for (int row = 0; row < chromaRows; ++row) {
        uint8_t *dst = dstUV + static_cast<size_t>(row) * mWidth;
        memcpy(dst, frame.uv + static_cast<size_t>(row) * frame.uvStride, copyWidth);
        if (copyWidth < mWidth) {
            memset(dst + copyWidth, 128, mWidth - copyWidth);
        }
    }
    for (int row = chromaRows; row < dstChromaRows; ++row) {
        memset(dstUV + static_cast<size_t>(row) * mWidth, 128, mWidth);
    }

    v4l2_buffer buf {};
    v4l2_plane planes[VIDEO_MAX_PLANES] {};
    buf.type = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE;
    buf.memory = V4L2_MEMORY_MMAP;
    buf.index = 0;
    buf.field = V4L2_FIELD_NONE;
    buf.m.planes = planes;
    buf.length = 2;
    planes[0].bytesused = static_cast<uint32_t>(mWidth) * mHeight;
    planes[1].bytesused = static_cast<uint32_t>(mWidth) * mHeight / 2;
    if (xioctl(mFd, VIDIOC_QBUF, &buf) < 0) {
        ALOGE("queue output buffer failed: %s", strerror(errno));
        return false;
    }
    return true;
}

bool JpegEncoder::writeBlob(CachedStreamBuffer *csb, const void *data, const size_t size) const {
    if (csb == nullptr || data == nullptr || size == 0) {
        return false;
    }
    if (size + sizeof(Camera3JpegBlob) > kJpegMaxSize) {
        ALOGE("JPEG too large: %zu bytes (max buffer %zu)", size, kJpegMaxSize);
        return false;
    }
    if (!csb->waitAcquireFence(1000)) {
        return false;
    }
    android::GraphicBufferMapper &mapper = android::GraphicBufferMapper::get();
    void *vaddr = nullptr;
    const android::Rect bounds(static_cast<int32_t>(kJpegMaxSize), 1);
    if (mapper.lock(csb->getBuffer(), static_cast<uint32_t>(BufferUsage::CPU_WRITE_OFTEN),
                    bounds, &vaddr) != android::NO_ERROR ||
        vaddr == nullptr) {
        ALOGE("lock BLOB buffer failed");
        return false;
    }
    auto *base = static_cast<uint8_t *>(vaddr);
    memcpy(base, data, size);
    auto *blob = reinterpret_cast<Camera3JpegBlob *>(base + kJpegMaxSize -
                                                     sizeof(Camera3JpegBlob));
    blob->jpegBlobId = kCamera3JpegBlobId;
    blob->jpegSize = static_cast<uint32_t>(size);
    mapper.unlock(csb->getBuffer());
    return true;
}

bool JpegEncoder::encode(CachedStreamBuffer *csb, const RkispFrame &frame, const int quality) {
    if (!setup(frame.width, frame.height, quality)) {
        return false;
    }
    if (!queueOutput(frame)) {
        teardown();  // 队列状态可能已不可恢复，下次重新配置。
        return false;
    }

    pollfd pfd {mFd, POLLIN | POLLERR, 0};
    if (poll(&pfd, 1, 2000) <= 0) {
        ALOGE("poll JPEG capture timed out");
        teardown();
        return false;
    }

    v4l2_buffer cap {};
    v4l2_plane capPlanes[VIDEO_MAX_PLANES] {};
    cap.type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
    cap.memory = V4L2_MEMORY_MMAP;
    cap.m.planes = capPlanes;
    cap.length = 1;
    if (xioctl(mFd, VIDIOC_DQBUF, &cap) < 0) {
        ALOGE("dequeue JPEG failed: %s", strerror(errno));
        teardown();
        return false;
    }
    mJpegSize = capPlanes[0].bytesused;
    const uint8_t *src = static_cast<const uint8_t *>(mCap[cap.index].planes[0].addr);
    const std::vector<uint8_t> withExif = insertExif(src, mJpegSize);
    const bool ok = withExif.empty()
                            ? writeBlob(csb, src, mJpegSize)
                            : writeBlob(csb, withExif.data(), withExif.size());

    // 归还 capture buffer，再回收 output buffer。
    v4l2_buffer requeue {};
    v4l2_plane requeuePlanes[VIDEO_MAX_PLANES] {};
    requeue.type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
    requeue.memory = V4L2_MEMORY_MMAP;
    requeue.index = cap.index;
    requeue.m.planes = requeuePlanes;
    requeue.length = 1;
    xioctl(mFd, VIDIOC_QBUF, &requeue);

    pollfd outPfd {mFd, POLLOUT | POLLERR, 0};
    if (poll(&outPfd, 1, 500) > 0) {
        v4l2_buffer out {};
        v4l2_plane outPlanes[VIDEO_MAX_PLANES] {};
        out.type = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE;
        out.memory = V4L2_MEMORY_MMAP;
        out.m.planes = outPlanes;
        out.length = 2;
        if (xioctl(mFd, VIDIOC_DQBUF, &out) < 0) {
            ALOGW("reclaim output buffer failed: %s", strerror(errno));
        }
    }
    return ok;
}

}  // namespace camera
}  // namespace sixyun
