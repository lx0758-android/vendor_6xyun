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

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "device/StreamBufferCache.h"
#include "hw/JpegEncoder.h"
#include "hw/RgaConverter.h"
#include "hw/RkispCapture.h"

namespace sixyun {
namespace camera {

// 一路输出流的目标参数。
struct StreamTarget {
    int32_t id = -1;
    int32_t width = 0;
    int32_t height = 0;
    int32_t format = 0;
};

// P1：rkisp 按最大的输出尺寸出流；较小的流用中心裁剪填充（暂不引入 RGA）。
class RkispCamera {
  public:
    static constexpr const char *kDevicePath = "/dev/video1";

    RkispCamera() = default;
    ~RkispCamera() { close(); }

    RkispCamera(const RkispCamera &) = delete;
    RkispCamera &operator=(const RkispCamera &) = delete;

    bool configure(const std::vector<StreamTarget> &targets, int32_t directStreamId = -1);
    // 仅置停止标志，不释放映射；用于先让采集线程退出，再 close()。
    void requestStop() { mCapture.requestStop(); }
    void close();
    bool isConfigured() const { return mConfigured; }
    bool isStreaming() const { return mCapture.isStreaming(); }
    bool isDmabufMode() const { return mDmabufMode; }
    int32_t directStreamId() const { return mDirectStreamId; }
    // 该输出流是否必须走 CPU 填充（BLOB 或没有 RGA 直写的流）。
    bool needsCpu(CachedStreamBuffer *csb, CachedStreamBuffer *direct) const;

    // A 路径：把 framework buffer 的 dmabuf 排入 ISP CAPTURE 队列。
    bool queueDirect(CachedStreamBuffer *csb);
    // 把 A 路径的 framework buffer 映射成 CPU 可读视图（供 JPEG/CPU 回退）。
    bool mapDirectFrame(CachedStreamBuffer *csb, RkispFrame *frame);
    void unmapDirectFrame();
    // A 路径：确认 direct buffer 布局可用后返回。
    bool finishDirect(CachedStreamBuffer *csb);

    // 阻塞等待一帧（内部按 stop 标志重试）。
    bool waitFrame(RkispFrame *frame, int timeoutMs = 200);
    void releaseFrame(int index);

    // 把 NV12 帧写进 framework 的 YUV buffer；按 streamId 查目标尺寸。
    bool fill(CachedStreamBuffer *csb, const RkispFrame &frame);

    int width() const { return mWidth; }
    int height() const { return mHeight; }

  private:
    static constexpr int kJpegQuality = 90;

    RkispCapture mCapture;
    RgaConverter mRga;
    JpegEncoder mJpeg;
    std::map<int32_t, StreamTarget> mTargets;
    int mWidth = 0;
    int mHeight = 0;
    bool mConfigured = false;
    bool mRgaConfigured = false;
    int mRgaCropX = 0;
    int mRgaCropY = 0;
    int mRgaSrcWidth = 0;
    int mRgaSrcHeight = 0;
    int mRgaDstWidth = 0;
    int mRgaDstHeight = 0;
    int mRgaDstBufferHeight = 0;
    bool mDmabufMode = false;
    int32_t mDirectStreamId = -1;
    CachedStreamBuffer *mMappedDirect = nullptr;
};

}  // namespace camera
}  // namespace sixyun
