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

#include <cstddef>
#include <cstdint>
#include <vector>

namespace sixyun {
namespace camera {

struct RkispFrame;

// /dev/video0（rockchip-rga）的 V4L2 M2M 封装：NV12 -> NV12 缩放。
// 输入/输出都用 MMAP buffer；输出视图在下一次 release() 前有效。
class RgaConverter {
  public:
    struct Frame {
        const uint8_t *data = nullptr;
        size_t length = 0;
        int width = 0;
        int height = 0;
        int stride = 0;
        const uint8_t *uv = nullptr;
        int uvStride = 0;
    };

    RgaConverter() = default;
    ~RgaConverter() { close(); }

    RgaConverter(const RgaConverter &) = delete;
    RgaConverter &operator=(const RgaConverter &) = delete;

    bool configure(int srcWidth, int srcHeight, int dstWidth, int dstHeight);
    bool scale(const RkispFrame &src, Frame *out);
    void release();
    void close();

  private:
    struct MappedBuffer {
        void *addr = nullptr;
        size_t length = 0;
    };

    bool openDevice();
    bool setFormats(int srcWidth, int srcHeight, int dstWidth, int dstHeight);
    bool requestAndMap(unsigned int type, int count, std::vector<MappedBuffer> *buffers);
    bool queue(unsigned int type, int index, size_t length);
    bool dequeue(unsigned int type, int *index, int timeoutMs);
    bool dequeueNow(unsigned int type, int *index);
    void drainOutputs();

    int mFd = -1;
    int mSrcWidth = 0;
    int mSrcHeight = 0;
    int mDstWidth = 0;
    int mDstHeight = 0;
    int mSrcStride = 0;
    int mDstStride = 0;
    bool mStreaming = false;
    int mCaptureIndex = -1;
    std::vector<MappedBuffer> mOutputBuffers;
    std::vector<MappedBuffer> mCaptureBuffers;
    std::vector<bool> mOutputBusy;
};

}  // namespace camera
}  // namespace sixyun
