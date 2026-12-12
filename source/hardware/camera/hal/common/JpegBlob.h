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

namespace sixyun {
namespace camera {

// 与 hardware/libhardware/include_all/hardware/camera3.h 中的定义一致。
// transport header 放在 BLOB 缓冲区末尾，JPEG 数据从缓冲区起始处开始。
// 注意：保持自然对齐（uint16 + 2 字节 padding + uint32 = 8 字节），
// 不能按 1 字节打包，否则框架按 8 字节结构读取时 jpeg_size 会错位。
struct Camera3JpegBlob {
    uint16_t jpegBlobId;
    uint32_t jpegSize;
};
static_assert(sizeof(Camera3JpegBlob) == 8, "camera3_jpeg_blob must be 8 bytes");

constexpr uint16_t kCamera3JpegBlobId = 0x00FF;

// 必须与 CameraDevice 上报的 ANDROID_JPEG_MAX_SIZE 一致：framework 按该值
// 分配 BLOB 输出缓冲（graphic buffer 的 width = maxSize, height = 1）。
constexpr size_t kJpegMaxSize = 8 * 1024 * 1024;

}  // namespace camera
}  // namespace sixyun
