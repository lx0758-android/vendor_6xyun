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

#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

namespace sixyun {
namespace camera {

// 一帧 V4L2 NV12 数据的只读视图。uv 可能位于独立 plane，也可能紧跟在 data 之后。
struct RkispFrame {
    int index = -1;
    const uint8_t *data = nullptr;
    size_t length = 0;
    const uint8_t *uv = nullptr;
    size_t uvLength = 0;
    int width = 0;
    int height = 0;
    int stride = 0;    // Y 行字节数
    int uvStride = 0;  // UV 行字节数
    int dmabufFd = -1; // 导出给 RGA 等下游的 dmabuf fd；导出失败为 -1
    size_t uvOffset = 0; // NV12 的 UV 平面相对 Y 的字节偏移（gralloc 可能带高度对齐）
    int64_t timestampNs = 0;
};

// /dev/video1（rkisp_mainpath）的 V4L2 capture 封装，只处理 NV12。
class RkispCapture {
  public:
    RkispCapture() = default;
    ~RkispCapture();

    RkispCapture(const RkispCapture &) = delete;
    RkispCapture &operator=(const RkispCapture &) = delete;

    bool open(const std::string &path);
    bool setFormat(int width, int height);
    bool requestBuffers(int count);
    // A 路径：CAPTURE 队列使用 DMABUF，由 HAL 按请求把 framework buffer 排入。
    bool requestBuffersDmabuf(int count);
    bool start();
    void stop();
    void close();

    // 等待并取出一帧。timeoutMs 为单次 poll 的超时，函数内部按 stop 标志重试。
    bool dequeueFrame(RkispFrame *frame, int timeoutMs = 200);
    // 把帧归还驱动。
    bool queueFrame(int index);
    void requestStop() { mStopRequested = true; }
    bool isStreaming() const { return mStreaming; }

    bool isDmabufMode() const { return mDmabufMode; }
    // DMABUF 模式下分配一个空闲槽位并以 fd 入队；返回槽位号，失败 -1。
    int acquireSlot();
    bool queueDmabuf(int index, int fd, size_t length, size_t dataOffset = 0);

    int width() const { return mWidth; }
    int height() const { return mHeight; }
    int stride() const { return mStride; }
    size_t sizeImage() const { return mSizeImage; }

  private:
    struct MappedBuffer {
        std::vector<void *> planes;
        std::vector<size_t> lengths;
        std::vector<int> fds;  // VIDIOC_EXPBUF 导出的 dmabuf，失败为 -1
    };

    bool queryCapabilities();
    bool dequeueRaw(int timeoutMs, RkispFrame *frame);
    void unmapBuffers();

    int mFd = -1;
    bool mMplane = false;
    bool mStreaming = false;
    int mWidth = 0;
    int mHeight = 0;
    int mStride = 0;
    int mUvStride = 0;
    size_t mSizeImage = 0;
    int mNumPlanes = 0;
    std::vector<MappedBuffer> mBuffers;
    bool mDmabufMode = false;
    std::vector<int> mSlotFds;
    std::vector<size_t> mSlotLengths;
    std::vector<size_t> mSlotUvOffsets;
    std::vector<bool> mSlotBusy;
    std::atomic<bool> mStopRequested{false};
};

}  // namespace camera
}  // namespace sixyun
