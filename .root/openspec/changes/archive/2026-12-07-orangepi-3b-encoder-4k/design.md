# Design

## Context

- 编码链路已就绪：`c2.v4l2.{avc,hevc}.encoder`，INPUT/OUTPUT 都是 `V4L2_MEMORY_DMABUF`，VEPU541 硬件 CSC 直接吃 BGRA；
- 驱动上限是运行时的：`rkvenc.c:499` 按 `VERSION` 寄存器的 `pic_size` 取 4096×2304 或 1920×1088，且只在 `pic_size!=0` 时打印；
- 本机证据：`dmesg` 无 `RKVENC VERSION` 行；`v4l2-ctl -d /dev/video2 --set-fmt-video-out=width=4096,height=2304,pixelformat=NV12 --get-fmt-video-out` 返回 4096×2304（未被 clamp）；
- 输入格式清单：`AR24`、`NV12`、`NM12`；
- 码率控件上限 40Mbps（`rkvenc-v4l2.c:623`），不可由应用超过。

## Goals / Non-Goals

**Goals:**

- 打开 4K 编码能力，帧率与时延可量化；
- 能力声明与实测一致，失败可回退；
- 不动解码、显示与 1080p 路径。

**Non-Goals:**

- 4K@60；10bit/4:2:2 编码；改驱动码率上限。

## Decisions

### D1：只改 XML 的 `size` 与 `blocks-per-second`

两个闸门必须同时放开，否则 `MediaCodecList` 会在能力匹配阶段继续过滤：

| 组件 | `size` | `blocks-per-second` | 依据 |
| --- | --- | --- | --- |
| H.264 | 4096×2304 | 884736 | 256×144×24（16×16 宏块） |
| HEVC | 4096×2304 | 55296 | 64×36×24（64×64 CTU） |

4K 帧率只声明到 24fps。实测 4K 动态 `screenrecord` 为 18.4fps，硬件单帧耗时
中位数 34.5ms、均值 42.1ms（≈24fps），不满足 30fps，因此不声明 4096×2304@30/60。

`bitrate` 保持 `1-40000000`（驱动上限）。

### D2：验收用 `screenrecord`，不写测试 App

```bash
screenrecord --codec-name c2.v4l2.hevc.encoder --size 3840x2160 --bit-rate 40000000 --time-limit 10 /sdcard/enc4k/enc4k_h265.mp4
screenrecord --codec-name c2.v4l2.avc.encoder  --size 3840x2160 --bit-rate 40000000 --time-limit 10 /sdcard/enc4k/enc4k_h264.mp4
```

判定：

- 文件可解析、分辨率 3840×2160，画面完整（不是顶部若干行 + 下半部分绿/紫）；
- 动态内容 4K 实测 18.4fps；硬件单帧耗时中位数 34.5ms、均值 42.1ms（≈24fps），
  因此清单只声明 24fps；
- `logcat` 中命中的是 `c2.v4l2.*.encoder`，不是软编；
- 记录编码期间 CPU、温度、内存，`dmesg` 不应出现 `rkvenc` 超时。

### D3：帧率不达标降级声明，画面/稳定性失败才回退

若 4K 画面完整、稳定性与温度正常，但帧率达不到 30fps，按实测可持续帧率降级
声明（本机为 24fps），并在文档记录实测数据与降级原因。**不做“声明 30fps 但实际
18fps”的能力虚标。**

若 4K 画面错误（绿屏、下半部为 0）、出现 `rkvenc` 超时或温度异常，则把两个
`Limit` 改回 1080p，并在文档写明“硬件通路存在但不可用”。

### D4：40Mbps 是硬约束

4K 内容用 40Mbps 会有明显压缩痕迹；这是驱动的控件上限，不在本 change 内改。验收时记录实际码率与画质，作为后续是否放开码率的依据。

## Risks / Trade-offs

| 风险 | 说明 | 缓解 |
| --- | --- | --- |
| 硬件跑不动 4K | `pic_size=0` 只证明通路存在，RK3566 公开规格是 1080p@60 | 实测帧率/温度；失败回退 |
| 内存压力 | 4K BGRA 输入 33MB/帧，Surface 池多块 | 限制池深度，记录峰值内存 |
| 40Mbps 画质不足 | 4K 码率偏低 | 记录实测码率，作为后续放开码率的输入 |
| 能力虚标 | 只改 `size` 不改块率，或声明 4K60 | 用 D1 的公式与 spec 的“尺寸与块率一致”场景约束 |
