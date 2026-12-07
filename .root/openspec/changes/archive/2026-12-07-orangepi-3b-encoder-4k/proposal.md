# Proposal

## Why

RK3566 的编码驱动在 probe 时按 VERSION 寄存器推导尺寸上限：`pic_size=0 → 4096×2304`，`pic_size=1 → 1920×1088`，且只有 `pic_size!=0` 才会打印 `RKVENC VERSION`。本机 dmesg 没有该行，`v4l2-ctl --set-fmt-video-out=width=4096,height=2304` 返回 4096×2304 未被 clamp，说明 `pic_size=0`——**硬件 4K 编码通路是开着的**。

但 `media_codecs_c2.xml` 把编码器的 `size` 和 `blocks-per-second` 都卡在 1080p：

| 项 | 当前 | 4096×2304@24 需要 |
| --- | --- | --- |
| H.264 `size` | 1920×1080 | 4096×2304 |
| H.264 `blocks-per-second` | 489600 | 256×144×24 = 884,736 |
| HEVC `size` | 1920×1080 | 4096×2304 |
| HEVC `blocks-per-second` | 30600 | 64×36×24 = 55,296 |

结果就是：硬件能做，框架在 `MediaCodecList` 匹配阶段就把 4K 请求过滤掉了，4K 录制无从谈起。

4K 帧率实测：`screenrecord` 动态画面 18.4fps，硬件单帧耗时中位数 34.5ms、均值
42.1ms（≈24fps），因此只声明到 24fps，不声明 30/60fps。

## What Changes

- 把 H.264 / HEVC 编码器的 `size` 上限改成 4096×2304；
- 同步把 `blocks-per-second` 按 4096×2304@24 重算（**只放尺寸不放块率等于没放**）；
- 用 `screenrecord` 实测 4K HEVC / H.264 编码，记录帧率、码率、温度与内存；
- 4K 帧率达不到 30fps 时按实测可持续帧率（24fps）降级声明，画面/稳定性失败才回退；
- 明确不声明 4K@30 / 4K@60（未验证）。

## Capabilities

### New Capabilities

（无）

### Modified Capabilities

- `device/video-encoder`：新增“编码尺寸上限必须来自驱动的运行时能力”的要求——`size` 与 `blocks-per-second` 必须同时匹配驱动推导出的上限，未实测的帧率组合不得声明。

## Impact

- `vendor/6xyun/source/hardware/media/codec2/media_codecs_c2.xml`（两处 `Limit`）；
- 文档：编码器能力边界（4K 为实验性，需实测）；
- 测试：`screenrecord` 4K 输出文件 + `ffprobe` 校验 + 温度/内存记录；
- 不影响解码、显示与现有 1080p 编码路径。

## Non-goals

- 不声明 4K@30 / 4K@60 编码（实测 18.4fps，硬件单帧均值≈24fps）；
- 不改驱动码率上限（40Mbps 写死在 `rkvenc-v4l2.c`）；
- 不引入 10bit / 4:2:2 编码；
- 不动 HWC、解码器与 Surface 布局。
