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

    bool configure(const std::vector<StreamTarget> &targets);
    // 仅置停止标志，不释放映射；用于先让采集线程退出，再 close()。
    void requestStop() { mCapture.requestStop(); }
    void close();
    bool isConfigured() const { return mConfigured; }
    bool isStreaming() const { return mCapture.isStreaming(); }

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
};

}  // namespace camera
}  // namespace sixyun
