# external/v4l2_codec2 本地补丁

本目录保存对 `external/v4l2_codec2` 的本地改动，按功能拆成两个补丁：

| 补丁 | 内容 |
| --- | --- |
| `0001-rk3566-rgba-encoder-input.patch` | 让 VEPU541 直接接受 RGBA 输入，省掉 libyuv 的 CPU 转换 |
| `0002-rk3566-hevc-encoder.patch` | 增加 `c2.v4l2.hevc.encoder` 组件与 HEVC 编码路径 |

补丁必须按编号顺序应用：`0002` 的上下文基于 `0001` 应用后的状态。

应用方式：

- `device/6xyun/apply-patches.sh`（幂等）
- `vendorsetup.sh` 在 `source build/envsetup.sh` 时调用
- `post-sync.py` 在 `repo sync` 后调用

## 0001：RGBA 输入

| 文件 | 改动 |
| --- | --- |
| `components/include/v4l2_codec2/components/VideoEncoder.h` | `kInputPixelFormat` 从 NV12 改为 ARGB，优先请求 RGBA 输入 |
| `components/EncodeComponent.cpp` | `getVideoFrameStride()` 对 RGB 格式用 `HPixelFormat::RGBA_8888` 分配，返回 `width * 4` |
| `v4l2/V4L2Encoder.cpp` | `configureInputFormat()` 在多平面映射失败后尝试单平面映射 |

驱动不支持 RGB 时，Codec2 会回退到 `preferredInputFormat()`（NV12M/NV12）
并启用 `FormatConverter`，功能不受影响。

## 0002：HEVC 编码

驱动已经完整支持 HEVC（`V4L2_PIX_FMT_HEVC`、HEVC 控制项、VPS/SPS/PPS
生成与参数集拼接），本补丁只补用户态：

| 文件 | 改动 |
| --- | --- |
| `common/include/v4l2_codec2/common/HEVC.h`（新增） | `isHEVCProfile()` 与 VPS/SPS/PPS 的 NAL type 常量 |
| `common/EncodeHelpers.{h,cpp}` | `c2LevelToV4L2HevcLevel()`、`extractCSDInfoHEVC()` |
| `components/include/v4l2_codec2/components/EncodeInterface.h` | `HEVCProfileLevelSetter` 声明 |
| `components/EncodeInterface.cpp` | HEVC 分支：`video/hevc`、Main profile、level 到 5.2 |
| `components/EncodeComponent.cpp` | CSD 按 profile 分派到 HEVC 提取 |
| `v4l2/include/v4l2_codec2/v4l2/V4L2ComponentCommon.h` | `kHEVCEncoder` |
| `v4l2/V4L2ComponentCommon.cpp` | `c2.v4l2.hevc.encoder` 的名称、编码器判定与 codec 映射 |
| `v4l2/V4L2ComponentStore.cpp` | 注册 HEVC 编码器 |
| `v4l2/include/v4l2_codec2/v4l2/V4L2Encoder.h` | `configureH265()` 声明 |
| `v4l2/V4L2Encoder.cpp` | `configureH265()`、HEVC profile 映射、HEVC 控件 |
| `v4l2/V4L2EncodeComponent.cpp` | HEVC 也要提取 CSD，并按格式转换 level |

HEVC 的 CSD 是 VPS(32) + SPS(33) + PPS(34)，每个 NAL 前带 4 字节起始码。
驱动通过 `V4L2_CID_MPEG_VIDEO_PREPEND_SPSPPS_TO_IDR` 在每个 IDR 前拼接参数集，
用户态不再缓存和注入。

`repo sync` 会把上游重置，补丁由 `post-sync.py` 自动重新应用。上游更新时
优先采用上游实现，再评估本补丁是否还需要保留。
