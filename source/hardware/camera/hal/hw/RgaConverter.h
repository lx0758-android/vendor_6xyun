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
// OUTPUT 读 ISP 的 dmabuf，CAPTURE 直接写 framework buffer 的 dmabuf（零拷贝）。
class RgaConverter {
  public:
    RgaConverter() = default;
    ~RgaConverter() { close(); }

    RgaConverter(const RgaConverter &) = delete;
    RgaConverter &operator=(const RgaConverter &) = delete;

    bool configure(int srcWidth, int srcHeight, int srcBufferHeight, int cropX, int cropY,
                   int cropWidth, int cropHeight, int dstWidth, int dstVisibleHeight,
                   int dstBufferHeight);
    // 把 src 缩放/裁剪后直接写入 dstFd（framework buffer dmabuf）。
    bool scaleTo(const RkispFrame &src, int dstFd, size_t dstDataOffset = 0);
    void release();
    void close();

    int srcStride() const { return mSrcStride; }

  private:
    bool openDevice();
    bool setFormats(int srcWidth, int srcBufferHeight, int dstWidth, int dstBufferHeight);
    bool setCrop(int cropX, int cropY, int cropWidth, int cropHeight);
    bool setCompose(int dstWidth, int dstVisibleHeight);
    bool requestDmabuf(unsigned int type, int count);
    bool queueDmabuf(unsigned int type, int index, int fd, size_t length, size_t dataOffset = 0);
    bool dequeue(unsigned int type, int *index, int timeoutMs);
    bool dequeueNow(unsigned int type, int *index);
    void drainOutputs();

    int mFd = -1;
    int mSrcWidth = 0;
    int mSrcHeight = 0;
    int mSrcBufferHeight = 0;
    int mDstWidth = 0;
    int mDstHeight = 0;
    int mSrcStride = 0;
    int mDstStride = 0;
    int mDstVisibleHeight = 0;
    int mDstBufferHeight = 0;
    bool mStreaming = false;
    int mOutputCount = 0;
    int mCaptureCount = 0;
    std::vector<bool> mOutputBusy;
    std::vector<bool> mCaptureBusy;
};

}  // namespace camera
}  // namespace sixyun
