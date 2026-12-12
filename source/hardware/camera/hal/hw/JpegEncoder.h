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

#pragma once

#include <string>
#include <vector>

#include "device/StreamBufferCache.h"
#include "hw/RkispCapture.h"

namespace sixyun {
namespace camera {

// 基于 V4L2 M2M（Hantro JPEG 编码器，/dev/video14）的硬件 JPEG 编码。
//
// 输入是 rkisp 的 NV12 帧，OUTPUT 队列使用 NV12M（两平面），CAPTURE 队列是
// V4L2_PIX_FMT_JPEG。编码结果写入 framework 的 BLOB buffer，并按 camera3
// 约定在缓冲区末尾写入 camera3_jpeg_blob。
//
// 说明：Hantro 的 frmsize step 是 16（MB_DIM），1080/1944 会被驱动向上对齐
// 到 1088/1952；本类把多出来的行填成黑色（Y=16, UV=128），JPEG 尺寸随之是
// 对齐后的尺寸。
class JpegEncoder {
  public:
    JpegEncoder() = default;
    ~JpegEncoder();

    JpegEncoder(const JpegEncoder &) = delete;
    JpegEncoder &operator=(const JpegEncoder &) = delete;

    bool open(const std::string &path);
    void close();
    bool isOpen() const { return mFd >= 0; }

    // 编码一帧并写入 csb（BLOB 流）。quality 取 1..100。
    bool encode(CachedStreamBuffer *csb, const RkispFrame &frame, int quality);

    // MMAP 出来的 V4L2 缓冲；公开给匿名命名空间里的 mapBuffers 使用。
    struct Plane {
        void *addr = nullptr;
        size_t length = 0;
    };
    struct Buffer {
        std::vector<Plane> planes;
    };

  private:

    bool setup(int width, int height, int quality);
    void teardown();
    bool queueOutput(const RkispFrame &frame);
    bool writeBlob(CachedStreamBuffer *csb, const void *data, size_t size) const;

    int mFd = -1;
    int mWidth = 0;   // 编码尺寸（已按 16 对齐）
    int mHeight = 0;
    int mQuality = 0;
    bool mStreaming = false;
    std::vector<Buffer> mOut;
    std::vector<Buffer> mCap;
    size_t mJpegSize = 0;
};

}  // namespace camera
}  // namespace sixyun
