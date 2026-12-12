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
#include <cstring>

#include <log/log.h>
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

bool isSupportedSize(const int32_t width, const int32_t height) {
    return (width == 1920 && height == 1080) || (width == 2592 && height == 1944);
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

}  // namespace

bool RkispCamera::configure(const std::vector<StreamTarget> &targets) {
    if (targets.empty()) {
        ALOGE("%s: no stream targets", __func__);
        return false;
    }

    int32_t captureWidth = 0;
    int32_t captureHeight = 0;
    bool hasPreview = false;
    bool hasJpeg = false;
    for (const auto &target : targets) {
        if (!isSupportedFormat(target.format) || !isSupportedSize(target.width, target.height)) {
            ALOGE("%s: unsupported stream id=%d %dx%d fmt=0x%x", __func__, target.id,
                  target.width, target.height, target.format);
            return false;
        }
        if (target.format == HAL_PIXEL_FORMAT_BLOB) {
            // BLOB（JPEG）流不参与采集尺寸选择：API1 会同时配置 5MP JPEG +
            // 1080p 预览，5MP 采集与 30fps 请求会让 sensor/DPHY 模式不匹配。
            hasJpeg = true;
            continue;
        }
        if (target.width == 1920 && target.height == 1080) {
            hasPreview = true;
        }
        const int64_t area = static_cast<int64_t>(target.width) * target.height;
        if (area > static_cast<int64_t>(captureWidth) * captureHeight) {
            captureWidth = target.width;
            captureHeight = target.height;
        }
    }

    if (captureWidth == 0 || captureHeight == 0) {
        ALOGE("%s: no YUV stream target", __func__);
        return false;
    }
    if (hasJpeg && !mJpeg.open("/dev/video14")) {
        ALOGW("%s: Hantro JPEG encoder unavailable, BLOB stream will fail", __func__);
    }

    const auto applyTargets = [&]() {
        mTargets.clear();
        for (const auto &target : targets) {
            mTargets.emplace(target.id, target);
        }
    };

    const auto applyRga = [&]() {
        if (captureWidth == 2592 && captureHeight == 1944 && hasPreview) {
            if (mRgaConfigured) {
                return;
            }
            const int cropWidth = captureWidth;
            int cropHeight = cropWidth * 1080 / 1920;
            cropHeight &= ~1;
            mRgaCropX = 0;
            mRgaCropY = ((captureHeight - cropHeight) / 2) & ~1;
            mRgaSrcWidth = cropWidth;
            mRgaSrcHeight = cropHeight;
            mRgaConfigured = mRga.configure(cropWidth, cropHeight, 1920, 1080);
            if (!mRgaConfigured) {
                ALOGW("%s: RGA unavailable, preview falls back to center crop", __func__);
            }
        } else if (mRgaConfigured) {
            mRga.close();
            mRgaConfigured = false;
        }
    };

    // 采集尺寸不变时不要 stop/start V4L2：rkaiq 会因流停止而重新初始化，
    // 若 HAL 已经重新 STREAMON，ISP 可能只出一帧就停住。
    if (mConfigured && mCapture.isStreaming() && captureWidth == mWidth &&
        captureHeight == mHeight) {
        applyTargets();
        applyRga();
        ALOGI("%s: reconfigure in place, capture=%dx%d, %zu target(s), rga=%s", __func__,
              mWidth, mHeight, mTargets.size(), mRgaConfigured ? "on" : "off");
        return true;
    }

    close();

    if (!mCapture.open(kDevicePath)) {
        return false;
    }
    if (!mCapture.setFormat(captureWidth, captureHeight)) {
        mCapture.close();
        return false;
    }
    if (!mCapture.requestBuffers(4)) {
        mCapture.close();
        return false;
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
    applyRga();

    ALOGI("%s: capture=%dx%d, %zu target(s), rga=%s", __func__, mWidth, mHeight,
          mTargets.size(), mRgaConfigured ? "on" : "off");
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
}

bool RkispCamera::waitFrame(RkispFrame *frame, const int timeoutMs) {
    if (!mCapture.isStreaming()) {
        return false;
    }
    return mCapture.dequeueFrame(frame, timeoutMs);
}

void RkispCamera::releaseFrame(const int index) {
    if (index >= 0) {
        mCapture.queueFrame(index);
    }
}

bool RkispCamera::fill(CachedStreamBuffer *csb, const RkispFrame &frame) {
    if (csb == nullptr || frame.data == nullptr || frame.uv == nullptr) {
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
        return mJpeg.encode(csb, frame, kJpegQuality);
    }

    if (target.width > frame.width || target.height > frame.height) {
        ALOGE("%s: target %dx%d larger than frame %dx%d", __func__, target.width,
              target.height, frame.width, frame.height);
        return false;
    }

    // 同尺寸：直接拷贝。
    if (target.width == frame.width && target.height == frame.height) {
        return writeNv12(csb, frame.data, frame.stride, frame.uv, frame.uvStride, target.width,
                         target.height);
    }

    // 5MP -> 1080p：优先用 RGA 硬件缩放（先裁成 16:9），失败则退回中心裁剪。
    if (mRgaConfigured && target.width == 1920 && target.height == 1080) {
        RkispFrame cropped = frame;
        cropped.data = frame.data + static_cast<size_t>(mRgaCropY) * frame.stride + mRgaCropX;
        cropped.uv = frame.uv + static_cast<size_t>(mRgaCropY / 2) * frame.uvStride + mRgaCropX;
        cropped.width = mRgaSrcWidth;
        cropped.height = mRgaSrcHeight;
        RgaConverter::Frame scaled;
        if (mRga.scale(cropped, &scaled)) {
            const bool ok = writeNv12(csb, scaled.data, scaled.stride, scaled.uv,
                                      scaled.uvStride, scaled.width, scaled.height);
            mRga.release();
            if (ok) {
                return true;
            }
        } else {
            ALOGW("%s: RGA scale failed, falling back to center crop", __func__);
        }
    }

    // 中心裁剪：大流（5MP）给小流（预览）做 16:9 裁切；同尺寸时偏移为 0。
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
