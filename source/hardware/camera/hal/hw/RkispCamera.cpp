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

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>

#include <fcntl.h>
#include <linux/media-bus-format.h>
#include <linux/v4l2-subdev.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

#include <android-base/properties.h>
#include <log/log.h>

#include <map>
#include <system/graphics.h>
#include <ui/GraphicBufferMapper.h>
#include <ui/Rect.h>

#include <aidl/android/hardware/graphics/common/BufferUsage.h>
#include <aidl/android/hardware/graphics/common/PixelFormat.h>

#include "hw/RgaConverter.h"
#include "hw/RkispCamera.h"

namespace sixyun {
namespace camera {

using ::aidl::android::hardware::graphics::common::BufferUsage;
using ::aidl::android::hardware::graphics::common::PixelFormat;

namespace {

bool isSupportedFormat(const int format) {
    return format == static_cast<int>(PixelFormat::YCBCR_420_888) ||
           format == static_cast<int>(PixelFormat::IMPLEMENTATION_DEFINED) ||
           format == HAL_PIXEL_FORMAT_YCbCr_420_888 ||
           format == HAL_PIXEL_FORMAT_IMPLEMENTATION_DEFINED ||
           format == HAL_PIXEL_FORMAT_BLOB;
}

bool isSmallPreviewSize(const int32_t width, const int32_t height) {
    return (width == 640 && height == 480) || (width == 640 && height == 360);
}

bool isSupportedSize(const int32_t width, const int32_t height) {
    return (width == 1920 && height == 1080) || (width == 2592 && height == 1944) ||
           isSmallPreviewSize(width, height);
}

bool isSupportedJpegSize(const int32_t width, const int32_t height) {
    return (width == 1920 && height == 1080) || (width == 2592 && height == 1944);
}

// 把 OV5647 切到对应传感器模式：1080p 采集是 1080p30 模式，5MP 采集是
// 2592x1944@15 模式。不切换传感器模式时 ISP 只是把 5MP@15 裁成 1080p。
bool setSensorMode(const int width, const int height) {
    for (int i = 0; i < 16; ++i) {
        char path[40];
        snprintf(path, sizeof(path), "/dev/v4l-subdev%d", i);
        int fd = open(path, O_RDWR | O_CLOEXEC);
        if (fd < 0) {
            continue;
        }

        bool isSensor = false;
        char namePath[64];
        snprintf(namePath, sizeof(namePath), "/sys/class/video4linux/v4l-subdev%d/name", i);
        int nfd = open(namePath, O_RDONLY | O_CLOEXEC);
        if (nfd >= 0) {
            char name[64] {};
            const ssize_t n = read(nfd, name, sizeof(name) - 1);
            close(nfd);
            if (n > 0 && strstr(name, "ov5647") != nullptr) {
                isSensor = true;
            }
        }
        if (!isSensor) {
            struct v4l2_capability cap {};
            if (ioctl(fd, VIDIOC_QUERYCAP, &cap) == 0 &&
                (strstr(reinterpret_cast<char *>(cap.driver), "ov5647") != nullptr ||
                 strstr(reinterpret_cast<char *>(cap.card), "ov5647") != nullptr)) {
                isSensor = true;
            }
        }
        if (!isSensor) {
            close(fd);
            continue;
        }

        struct v4l2_subdev_format fmt {};
        fmt.pad = 0;
        fmt.which = V4L2_SUBDEV_FORMAT_ACTIVE;
        if (ioctl(fd, VIDIOC_SUBDEV_G_FMT, &fmt) < 0) {
            ALOGE("%s: G_FMT on %s failed: %s", __func__, path, strerror(errno));
            close(fd);
            return false;
        }
        if (static_cast<int>(fmt.format.width) == width &&
            static_cast<int>(fmt.format.height) == height) {
            ALOGI("%s: sensor already %dx%d (%s)", __func__, width, height, path);
            close(fd);
            return true;
        }

        const int oldWidth = fmt.format.width;
        const int oldHeight = fmt.format.height;
        fmt.format.width = width;
        fmt.format.height = height;
        fmt.format.code = MEDIA_BUS_FMT_SBGGR10_1X10;
        if (ioctl(fd, VIDIOC_SUBDEV_S_FMT, &fmt) < 0) {
            ALOGE("%s: S_FMT %dx%d on %s failed: %s", __func__, width, height, path,
                  strerror(errno));
            close(fd);
            return false;
        }
        ALOGI("%s: sensor mode %dx%d -> %ux%u (%s)", __func__, oldWidth, oldHeight,
              fmt.format.width, fmt.format.height, path);
        close(fd);
        return true;
    }
    ALOGE("%s: no ov5647 subdev found", __func__);
    return false;
}

// 把一块 NV12 源写入 framework 的 YUV buffer（含 fence 等待与 plane 拷贝）。
bool writeNv12(CachedStreamBuffer *csb, const uint8_t *y, const int yStride, const uint8_t *uv,
               const int uvStride, const int width, const int height) {
    if (csb == nullptr || y == nullptr || uv == nullptr) {
        return false;
    }
    if (!csb->waitAcquireFence(1000)) {
        return false;
    }

    android::GraphicBufferMapper &mapper = android::GraphicBufferMapper::get();
    android_ycbcr ycbcr {};
    const android::Rect bounds(width, height);
    const android::status_t lockResult =
            mapper.lockYCbCr(csb->getBuffer(),
                             static_cast<uint32_t>(BufferUsage::CPU_WRITE_OFTEN), bounds, &ycbcr);
    if (lockResult != android::NO_ERROR) {
        ALOGE("%s: lockYCbCr failed: %d", __func__, lockResult);
        return false;
    }

    if (ycbcr.y != nullptr) {
        for (int row = 0; row < height; ++row) {
            memcpy(static_cast<uint8_t *>(ycbcr.y) + static_cast<size_t>(row) * ycbcr.ystride,
                   y + static_cast<size_t>(row) * yStride, width);
        }
    }

    if (ycbcr.cb != nullptr && ycbcr.cr != nullptr) {
        const int chromaHeight = height / 2;
        if (ycbcr.chroma_step == 2) {
            for (int row = 0; row < chromaHeight; ++row) {
                memcpy(static_cast<uint8_t *>(ycbcr.cb) +
                               static_cast<size_t>(row) * ycbcr.cstride,
                       uv + static_cast<size_t>(row) * uvStride, width);
            }
        } else {
            const int chromaWidth = width / 2;
            for (int row = 0; row < chromaHeight; ++row) {
                const uint8_t *src = uv + static_cast<size_t>(row) * uvStride;
                uint8_t *dstU = static_cast<uint8_t *>(ycbcr.cb) +
                                static_cast<size_t>(row) * ycbcr.cstride;
                uint8_t *dstV = static_cast<uint8_t *>(ycbcr.cr) +
                                static_cast<size_t>(row) * ycbcr.cstride;
                for (int col = 0; col < chromaWidth; ++col) {
                    dstU[static_cast<size_t>(col) * ycbcr.chroma_step] = src[col * 2];
                    dstV[static_cast<size_t>(col) * ycbcr.chroma_step] = src[col * 2 + 1];
                }
            }
        }
    }

    if (mapper.unlock(csb->getBuffer()) != android::NO_ERROR) {
        ALOGE("%s: unlock failed", __func__);
        return false;
    }
    return true;
}

// framework buffer 的实际 NV12 布局。minigbm 常见 layout 是 height 按 16 对齐
// （例如 1080 -> 1088），UV 平面在 ystride * alignedHeight，而非 width*height。
struct BufferLayout {
    bool valid = false;
    bool direct = false;   // ystride/cstride == width，chroma_step == 2
    size_t ystride = 0;
    size_t cstride = 0;
    size_t chromaStep = 0;
    size_t uvOffset = 0;
    size_t alignedHeight = 0;
};

std::map<int64_t, BufferLayout> gLayoutCache;

void clearBufferLayoutCache() { gLayoutCache.clear(); }

const BufferLayout *getBufferLayout(CachedStreamBuffer *csb, int width, int height,
                                    const char *tag) {
    static std::map<int64_t, BufferLayout> &cache = gLayoutCache;
    const int64_t key = (static_cast<int64_t>(csb->getStreamId()) << 40) |
                        (static_cast<int64_t>(width) << 20) | height;
    const auto it = cache.find(key);
    if (it != cache.end()) {
        return &it->second;
    }

    BufferLayout layout;
    android::GraphicBufferMapper &mapper = android::GraphicBufferMapper::get();
    android_ycbcr ycbcr {};
    const android::Rect bounds(width, height);
    if (mapper.lockYCbCr(csb->getBuffer(),
                         static_cast<uint32_t>(BufferUsage::CPU_READ_OFTEN), bounds,
                         &ycbcr) == android::NO_ERROR) {
        layout.valid = true;
        layout.ystride = ycbcr.ystride;
        layout.cstride = ycbcr.cstride;
        layout.chromaStep = ycbcr.chroma_step;
        layout.uvOffset = reinterpret_cast<const uint8_t *>(ycbcr.cb) -
                          reinterpret_cast<const uint8_t *>(ycbcr.y);
        layout.alignedHeight = layout.ystride ? layout.uvOffset / layout.ystride : 0;
        layout.direct = layout.ystride == static_cast<size_t>(width) &&
                        layout.cstride == static_cast<size_t>(width) &&
                        layout.chromaStep == 2 &&
                        layout.alignedHeight >= static_cast<size_t>(height) &&
                        layout.uvOffset == layout.ystride * layout.alignedHeight;
        ALOGI("%s: layout %dx%d ystride=%zu cstride=%zu step=%zu uvOff=%zu alignedH=%zu -> %s",
              tag, width, height, layout.ystride, layout.cstride, layout.chromaStep,
              layout.uvOffset, layout.alignedHeight, layout.direct ? "direct" : "cpu-fallback");
        mapper.unlock(csb->getBuffer());
    } else {
        ALOGW("%s: lockYCbCr failed, cpu-fallback", tag);
    }
    const auto [inserted, _] = cache.emplace(key, layout);
    (void)inserted;
    return &cache[key];
}

}  // namespace

bool RkispCamera::configure(const std::vector<StreamTarget> &targets,
                            const int32_t directStreamId) {
    if (targets.empty()) {
        ALOGE("%s: no stream targets", __func__);
        return false;
    }
    mDirectStreamId = directStreamId;
    clearBufferLayoutCache();

    bool hasJpeg = false;
    bool has5mpTarget = false;
    bool has1080pTarget = false;
    bool has5mpJpeg = false;
    int32_t captureWidth = 0;
    int32_t captureHeight = 0;
    for (const auto &target : targets) {
        const bool isJpeg = target.format == HAL_PIXEL_FORMAT_BLOB;
        const bool formatOk = isSupportedFormat(target.format);
        const bool sizeOk = isJpeg ? isSupportedJpegSize(target.width, target.height)
                                   : isSupportedSize(target.width, target.height);
        if (!formatOk || !sizeOk) {
            ALOGE("%s: unsupported stream id=%d %dx%d fmt=0x%x", __func__, target.id,
                  target.width, target.height, target.format);
            return false;
        }
        if (isJpeg) {
            hasJpeg = true;
            if (target.width == 2592 && target.height == 1944) {
                has5mpJpeg = true;
            }
            continue;
        }
        if (target.width == 2592 && target.height == 1944) {
            has5mpTarget = true;
        } else if (target.width == 1920 && target.height == 1080) {
            has1080pTarget = true;
        }
    }

    // 采集尺寸仍只使用两种 sensor 模式：
    //   * 非 BLOB 流显式请求 5MP -> 5MP@15；
    //   * 非 BLOB 流请求 1080p（含 API1 录像的 1080p 预览/编码 + 5MP JPEG）
    //     优先 1080p@30，避免 5MP 采集与 30fps 请求导致 sensor/DPHY 模式不匹配；
    //   * 只有小尺寸预览（如 CameraX Aperture 的 640x480 预览 + 5MP JPEG）时，
    //     若存在 5MP JPEG 则按 5MP 采集，否则按 1080p 采集；
    //   * 小尺寸预览统一由 RGA 从采集帧缩放输出。
    if (has5mpTarget || (!has1080pTarget && has5mpJpeg)) {
        captureWidth = 2592;
        captureHeight = 1944;
    } else {
        captureWidth = 1920;
        captureHeight = 1080;
    }
    bool hasMixedOutputSizes = false;
    for (const auto &target : targets) {
        if (target.format != HAL_PIXEL_FORMAT_BLOB &&
            (target.width != captureWidth || target.height != captureHeight)) {
            hasMixedOutputSizes = true;
            break;
        }
    }
    if (hasJpeg && !mJpeg.open("/dev/video14")) {
        ALOGW("%s: Hantro JPEG encoder unavailable, BLOB stream will fail", __func__);
    }

    const auto applyTargets = [&]() {
        for (const auto &target : targets) {
            mTargets[target.id] = target;
        }
    };

    const auto findRgaTarget = [&]() -> const StreamTarget * {
        // 优先缩放输出（如 5MP -> 1080 预览）。A 模式下 direct 流之外的
        // 同尺寸预览（IMPLEMENTATION_DEFINED）也交给 RGA，从 direct dmabuf
        // 直写预览 buffer，避免 CPU 拷贝拖低帧率。
        const StreamTarget *sameSize = nullptr;
        for (const auto &target : targets) {
            if (target.format == HAL_PIXEL_FORMAT_BLOB || target.id == mDirectStreamId) {
                continue;
            }
            if (target.width != captureWidth || target.height != captureHeight) {
                return &target;
            }
            if (sameSize == nullptr) {
                sameSize = &target;
            }
        }
        if (mDmabufMode && sameSize != nullptr &&
            sameSize->format == static_cast<int>(PixelFormat::IMPLEMENTATION_DEFINED)) {
            return sameSize;
        }
        return nullptr;
    };

    const auto applyRga = [&]() {
        const StreamTarget *rgaTarget = findRgaTarget();
        if (rgaTarget != nullptr) {
            if (mRgaConfigured && mRgaDstWidth == rgaTarget->width &&
                mRgaDstHeight == rgaTarget->height) {
                return;
            }
            int cropX = 0;
            int cropY = 0;
            int cropWidth = captureWidth;
            int cropHeight = captureHeight;
            if (rgaTarget->width != captureWidth || rgaTarget->height != captureHeight) {
                // 按目标宽高比从采集帧中心裁出最大合法区域，再交给 RGA 缩放。
                // 不能只按目标宽度反推高度：例如 1080p(16:9) 出 640x480(4:3)
                // 会算出 cropHeight=1440 > 1080、cropY=-180，导致 RGA 配置失败
                // 并回退到 CPU 中心裁剪（录像预览被裁成画面中心的一小块）。
                const int64_t captureScaled =
                        static_cast<int64_t>(captureWidth) * rgaTarget->height;
                const int64_t targetScaled =
                        static_cast<int64_t>(captureHeight) * rgaTarget->width;
                if (captureScaled >= targetScaled) {
                    // 采集宽高比比目标更宽：保留全高，水平居中裁剪。
                    cropHeight = captureHeight;
                    cropWidth = static_cast<int>(
                            static_cast<int64_t>(captureHeight) * rgaTarget->width /
                            rgaTarget->height);
                    cropWidth &= ~1;
                    if (cropWidth > captureWidth) {
                        cropWidth = captureWidth & ~1;
                    }
                    cropX = ((captureWidth - cropWidth) / 2) & ~1;
                    cropY = 0;
                } else {
                    // 采集宽高比比目标更高（更窄）：保留全宽，垂直居中裁剪。
                    cropWidth = captureWidth;
                    cropHeight = static_cast<int>(
                            static_cast<int64_t>(captureWidth) * rgaTarget->height /
                            rgaTarget->width);
                    cropHeight &= ~1;
                    if (cropHeight > captureHeight) {
                        cropHeight = captureHeight & ~1;
                    }
                    cropX = 0;
                    cropY = ((captureHeight - cropHeight) / 2) & ~1;
                }
            }
            if (mRgaConfigured) {
                mRga.close();
                mRgaConfigured = false;
            }
            mRgaCropX = cropX;
            mRgaCropY = cropY;
            mRgaSrcWidth = cropWidth;
            mRgaSrcHeight = cropHeight;
            mRgaDstWidth = rgaTarget->width;
            mRgaDstHeight = rgaTarget->height;
            mRgaDstBufferHeight = (rgaTarget->height + 15) & ~15;
            // framework 直写 buffer 高度按 16 对齐（1080 -> 1088），ISP MMAP buffer 紧凑。
            // RGA OUTPUT 格式用真实 buffer 高度，CROP 只取可见区域。
            const int srcBufferHeight =
                    mDmabufMode ? ((captureHeight + 15) & ~15) : captureHeight;
            mRgaConfigured = mRga.configure(captureWidth, captureHeight, srcBufferHeight, cropX,
                                            cropY, cropWidth, cropHeight, rgaTarget->width,
                                            rgaTarget->height, mRgaDstBufferHeight);
            if (!mRgaConfigured) {
                ALOGW("%s: RGA unavailable, output falls back to CPU copy", __func__);
            }
        } else if (mRgaConfigured) {
            mRga.close();
            mRgaConfigured = false;
        }
    };

    const bool wantDirect =
            directStreamId >= 0 && !hasMixedOutputSizes &&
            android::base::GetBoolProperty("debug.6xyun.camera.isp_direct", true);

    // 采集尺寸和 DMABUF 模式都不变时就地重配，绝不能中途 STREAMOFF/STREAMON：
    // rkaiq server 在 STREAM_STOP 后会关闭并重新订阅事件 fd，紧跟着的
    // STREAM_START 可能丢失，导致 3A 不再启动、ISP 一直不出帧。
    // 1080p 会话开局即 DMABUF，录像新增编码流只在这里追加 RGA 目标。
    if (mConfigured && mCapture.isStreaming() && captureWidth == mWidth &&
        captureHeight == mHeight && mDmabufMode == wantDirect) {
        applyTargets();
        applyRga();
        ALOGI("%s: reconfigure in place, capture=%dx%d, %zu target(s), rga=%s direct=%d", __func__,
              mWidth, mHeight, mTargets.size(), mRgaConfigured ? "on" : "off", mDirectStreamId);
        return true;
    }

    close();

    mDmabufMode = false;

    if (!setSensorMode(captureWidth, captureHeight)) {
        ALOGW("%s: failed to select sensor mode %dx%d, keep current mode", __func__,
              captureWidth, captureHeight);
    }

    if (!mCapture.open(kDevicePath)) {
        return false;
    }
    if (!mCapture.setFormat(captureWidth, captureHeight)) {
        mCapture.close();
        return false;
    }

    if (wantDirect) {
        mDmabufMode = mCapture.requestBuffersDmabuf(3);
        if (!mDmabufMode) {
            ALOGW("%s: dmabuf capture setup failed, fallback to mmap", __func__);
        }
    }
    if (!mDmabufMode) {
        mDirectStreamId = -1;
        if (!mCapture.requestBuffers(4)) {
            mCapture.close();
            return false;
        }
    }
    if (!mCapture.start()) {
        mCapture.close();
        return false;
    }

    mWidth = captureWidth;
    mHeight = captureHeight;
    mConfigured = true;
    applyTargets();
    mRgaConfigured = false;
    mRgaCropX = 0;
    mRgaCropY = 0;
    mRgaSrcWidth = 0;
    mRgaSrcHeight = 0;
    mRgaDstWidth = 0;
    mRgaDstHeight = 0;
    mRgaDstBufferHeight = 0;
    applyRga();

    ALOGI("%s: capture=%dx%d, %zu target(s), rga=%s direct=%d dmabuf=%d", __func__, mWidth,
          mHeight, mTargets.size(), mRgaConfigured ? "on" : "off", mDirectStreamId,
          mDmabufMode ? 1 : 0);
    return true;
}

void RkispCamera::close() {
    if (!mConfigured && mTargets.empty()) {
        return;
    }
    mCapture.requestStop();
    mCapture.close();
    mRga.close();
    mJpeg.close();
    mRgaConfigured = false;
    mTargets.clear();
    mConfigured = false;
    mWidth = 0;
    mHeight = 0;
    mDmabufMode = false;
    mMappedDirect = nullptr;
}

bool RkispCamera::waitFrame(RkispFrame *frame, const int timeoutMs) {
    if (!mCapture.isStreaming()) {
        return false;
    }
    return mCapture.dequeueFrame(frame, timeoutMs);
}

void RkispCamera::releaseFrame(const int index) {
    if (index >= 0 && !mDmabufMode) {
        mCapture.queueFrame(index);
    }
}

bool RkispCamera::queueDirect(CachedStreamBuffer *csb) {
    if (!mDmabufMode || csb == nullptr) {
        return false;
    }
    if (!csb->waitAcquireFence(1000)) {
        return false;
    }
    const int fd = csb->getDmabufFd();
    if (fd < 0) {
        ALOGE("%s: no dmabuf fd for stream %d", __func__, csb->getStreamId());
        return false;
    }
    const BufferLayout *layout = getBufferLayout(csb, mWidth, mHeight, "isp");
    if (layout == nullptr || !layout->direct) {
        ALOGW("%s: direct buffer layout not usable for ISP", __func__);
        return false;
    }
    const int slot = mCapture.acquireSlot();
    if (slot < 0) {
        ALOGE("%s: no free slot", __func__);
        return false;
    }
    const size_t uvSize = layout->ystride * (static_cast<size_t>(mHeight) / 2);
    (void)uvSize;
    /* gralloc 可能把 UV 放在 stride*alignedHeight；由内核 vb2 透传 data_offset。 */
    const size_t uvOffset = layout->uvOffset;
    if (!mCapture.queueDmabuf(slot, fd, 0, uvOffset)) {
        return false;
    }
    return true;
}

bool RkispCamera::mapDirectFrame(CachedStreamBuffer *csb, RkispFrame *frame) {
    if (csb == nullptr || frame == nullptr) {
        return false;
    }
    unmapDirectFrame();
    android::GraphicBufferMapper &mapper = android::GraphicBufferMapper::get();
    android_ycbcr ycbcr {};
    const android::Rect bounds(frame->width, frame->height);
    if (mapper.lockYCbCr(csb->getBuffer(),
                         static_cast<uint32_t>(BufferUsage::CPU_READ_OFTEN), bounds,
                         &ycbcr) != android::NO_ERROR) {
        return false;
    }
    frame->data = static_cast<const uint8_t *>(ycbcr.y);
    frame->uv = static_cast<const uint8_t *>(ycbcr.cb);
    frame->stride = static_cast<int>(ycbcr.ystride);
    frame->uvStride = static_cast<int>(ycbcr.cstride);
    frame->uvOffset = reinterpret_cast<const uint8_t *>(ycbcr.cb) -
                      reinterpret_cast<const uint8_t *>(ycbcr.y);
    mMappedDirect = csb;
    return frame->data != nullptr && frame->uv != nullptr;
}

bool RkispCamera::finishDirect(CachedStreamBuffer *csb) {
    if (csb == nullptr) {
        return false;
    }
    // ISP 已按 gralloc 报告的 UV 偏移（对齐高度）写入，不再补 padding。
    return getBufferLayout(csb, mWidth, mHeight, "isp") != nullptr;
}

void RkispCamera::unmapDirectFrame() {
    if (mMappedDirect != nullptr) {
        android::GraphicBufferMapper::get().unlock(mMappedDirect->getBuffer());
        mMappedDirect = nullptr;
    }
}

bool RkispCamera::needsCpu(CachedStreamBuffer *csb, CachedStreamBuffer *direct) const {
    if (csb == nullptr) {
        return false;
    }
    if (mDmabufMode && csb == direct) {
        return false;
    }
    const auto it = mTargets.find(csb->getStreamId());
    if (it == mTargets.end()) {
        return true;
    }
    const StreamTarget &target = it->second;
    if (target.format == HAL_PIXEL_FORMAT_BLOB) {
        return true;
    }
    if (mRgaConfigured && target.width == mRgaDstWidth && target.height == mRgaDstHeight) {
        return false;
    }
    return true;
}

bool RkispCamera::fill(CachedStreamBuffer *csb, const RkispFrame &frame) {
    if (csb == nullptr) {
        return false;
    }
    const auto it = mTargets.find(csb->getStreamId());
    if (it == mTargets.end()) {
        ALOGE("%s: unknown stream id %d", __func__, csb->getStreamId());
        return false;
    }
    const StreamTarget &target = it->second;

    if (target.format == HAL_PIXEL_FORMAT_BLOB) {
        // BLOB 按采集帧的实际尺寸编码（API1 下是 1080p）；Hantro 的 16 像素
        // 对齐由编码器内部补齐，JPEG 末尾写入 camera3_jpeg_blob。
        if (frame.data == nullptr || frame.uv == nullptr) {
            ALOGW("%s: CPU frame unavailable for BLOB stream", __func__);
            return false;
        }
        return mJpeg.encode(csb, frame, kJpegQuality);
    }

    if (target.width > frame.width || target.height > frame.height) {
        ALOGE("%s: target %dx%d larger than frame %dx%d", __func__, target.width,
              target.height, frame.width, frame.height);
        return false;
    }

    // RGA 直写 framework buffer（B）：读 frame 的 dmabuf，写目标 buffer 的 dmabuf。
    // framework NV12 的 UV 偏移通常按 height 对齐（如 1080 -> 1088），RGA 的
    // CAPTURE 高度已按 mRgaDstBufferHeight 配置并用 COMPOSE 只写可见区域。
    if (mRgaConfigured && target.width == mRgaDstWidth && target.height == mRgaDstHeight) {
        const BufferLayout *layout = getBufferLayout(csb, target.width, target.height, "rga");
        const int dstFd = csb->getDmabufFd();
        if (layout != nullptr && layout->direct && dstFd >= 0 &&
            csb->waitAcquireFence(1000) &&
            mRga.scaleTo(frame, dstFd, layout->uvOffset)) {
            mRga.release();
            return true;
        }
        ALOGW("%s: RGA direct write unavailable, falling back to CPU copy", __func__);
    }

    // 以下为 CPU 拷贝/裁剪路径，必须有可读的 CPU 帧（BLOB 或 A 路径会先 mapDirectFrame）。
    if (frame.data == nullptr || frame.uv == nullptr) {
        ALOGW("%s: CPU frame unavailable for stream %d", __func__, csb->getStreamId());
        return false;
    }

    // 同尺寸：直接拷贝。
    if (target.width == frame.width && target.height == frame.height) {
        return writeNv12(csb, frame.data, frame.stride, frame.uv, frame.uvStride, target.width,
                         target.height);
    }

    // 中心裁剪：大流给小流做 16:9 裁切。
    int srcX = (frame.width - target.width) / 2;
    int srcY = (frame.height - target.height) / 2;
    srcX &= ~1;
    srcY &= ~1;

    const uint8_t *srcYPlane = frame.data + static_cast<size_t>(srcY) * frame.stride + srcX;
    const uint8_t *srcUvPlane = frame.uv + static_cast<size_t>(srcY / 2) * frame.uvStride + srcX;
    return writeNv12(csb, srcYPlane, frame.stride, srcUvPlane, frame.uvStride, target.width,
                     target.height);
}

}  // namespace camera
}  // namespace sixyun
