# NV15 解码直出闭环测试

验证 **rkvdec 解码 → minigbm NV15 GEM → VOP2 直接扫描**，不经过 RGA2 或
CPU 拷贝。对应 OpenSpec change `orangepi-3b-nv15-direct-scanout` 的 Phase 1。

## 前提

- 内核与 minigbm 已包含 NV15 支持（minigbm 补丁
  `0003-minigbm-nv15-packed-10bit.patch`）；
- VOP2 的 NV15 Esmart 平面已验证（`source/hardware/display/test`）；
- 测试只解码并显示第一帧，不处理 DPB/播放生命周期。

## 构建与运行

```bash
m nv15_decode_scanout_test
adb push out/target/product/orangepi_3b/vendor/bin/nv15_decode_scanout_test /vendor/bin/
adb push <4k-main10>.annexb /data/local/tmp/
```

> 与 `nv15_scanout_test` 一样，**必须从 `/vendor/bin` 运行**，否则动态链接器
> 会加载旧 `/system/lib64/libgbm.so`（没有 NV15 支持）。

释放 DRM master 后运行（DSI 在 VP1，所以 crtc index 通常传 1）：

```bash
stop surfaceflinger
stop vendor.hwcomposer-3
/vendor/bin/nv15_decode_scanout_test hevc /data/local/tmp/4k-main10.annexb /dev/dri/card0 1
start vendor.hwcomposer-3
start surfaceflinger
```

## 预期输出

```text
connector=... crtc=...(index=1) mode=... 800x480
capture[0]: 3840x2160 stride=4800 uv_off=10368000 size=...（minigbm NV15）
frame: 3840x2160 fourcc=NV15 wait=...ms fd=...
解码帧已由 VOP2 直出（3840x2160 -> 800x480），保持 10 秒...
```

关键判读：

| 现象 | 含义 |
|---|---|
| `minigbm NV15` + `fourcc=NV15` | 解码器 CAPTURE 已使用 Surface/minigbm 的 NV15 块 |
| `uv_off == stride × coded_height` | minigbm 与 rkvdec 的 UV 偏移一致 |
| 画面正确、无 RGA 日志 | 零拷贝直出链路成立 |
| `gbm_bo_create(NV15)` 失败 | minigbm 补丁未生效或组合 use_flags 不匹配 |
| QBUF `-EINVAL` | minigbm 分配大小未覆盖 rkvdec 的 `sizeimage`（含 colmv） |
| 花屏/斜纹 | stride 或 UV 偏移与解码器不一致 |

---

# AFBC 解码直出闭环测试（YU08/YU10）

验证 **rkvdec 解码 → minigbm AFBC（YU08/YU10）→ VOP2 Cluster 平面扫描**，
对应 OpenSpec change `orangepi-3b-afbc-bringup` 的 tasks 7.1–7.6。

## 前提

- 内核带 `patches/kernel/rkvdec-afbc/0001`（AFBC 捕获与寄存器）；
- minigbm 带 `patches/aosp/external/minigbm/0006`（YU08/YU10 布局）；
- cros-codecs 带 `patches/aosp/system/cros-codecs/0012`（CAPTURE fourcc 覆盖）；
- 只在 Cluster 平面能解 AFBC，且 AFBC 源矩形必须 4 像素对齐。

## 构建与运行

```bash
m afbc_yuv_decode_scanout_test
adb push out/target/product/orangepi_3b/vendor/bin/afbc_yuv_decode_scanout_test /vendor/bin/
adb push <stream>.annexb /data/local/tmp/

stop surfaceflinger
stop vendor.hwcomposer-3
/vendor/bin/afbc_yuv_decode_scanout_test hevc /data/local/tmp/4k-main10.annexb yu10 /dev/dri/card0 1
# 8bit H.264/HEVC 用 yu08
start vendor.hwcomposer-3
start surfaceflinger
```

## 预期输出

```text
capture[0]: 3840x2160 pitch=7200（线性等效，非 header stride）size=...（minigbm AFBC）
frame: 3840x2160 fourcc=YU10 ...
AddFB ok: fb=... pitch=3840 modifier=0x0800000000000041
解码帧已由 VOP2 直出（YU10，src y=4 h=2160 -> 800x480），保持 10 秒...
---- .../vop2/summary ----
    Cluster0-win0: ACTIVE
        format: YU10 little-endian (...)[AFBC]
```

| 现象 | 含义 |
|---|---|
| `fourcc=YU08/YU10` | 驱动接受了 AFBC 捕获格式，没有回退 NV12/NV15 |
| `[AFBC]` 出现在 Cluster0 | VOP2 确实按 AFBC 解码 |
| 画面顶部有 4 行错位/灰线 | `offset_y` 补偿不对，调整测试里的 `src_y` |
| 偏色/块错位 | payload 偏移或 10bit body padding 与 Mesa/驱动不一致 |
| QBUF `-EINVAL` | minigbm 分配大小小于驱动的 `sizeimage`（检查 colmv） |
| 找不到平面 | 内核没 advertise `(YU08/YU10, 0x…41)` 组合 |

---

# 编码器 AFBC 输入闭环测试（YU08 → VEPU540）

验证 **rkvdec 解码 → YU08 AFBC dma-buf → rkvenc 编码**，全程不经过 CPU
拷贝，对应驱动补丁 `kernel/rkvenc-v1/0009-rkvenc-afbc-input.patch`。

## 前提

- 内核带 `patches/kernel/rkvenc-v1/0009`；
- minigbm 带 `0006`（YU08/YU10 布局）；
- cros-codecs 带 `0012`（CAPTURE fourcc 覆盖）；
- 输入码流必须是 **8bit**（VEPU540 不接收 10bit 源）；
- 第一轮先测 **HEVC**：MPP 的解码器对 HEVC 用 `ALIGN(h,16)+64` 行计算
  payload 偏移，与 minigbm/编码器一致；H.264 的解码器配方是 `+16` 行，
  与 minigbm 的 `+64` 不一致，需要后续单独对齐后再验证。

## 构建与运行

```bash
m afbc_encode_test
adb push out/target/product/orangepi_3b/vendor/bin/afbc_encode_test /vendor/bin/
adb push <8bit-单帧>.annexb /data/local/tmp/

/vendor/bin/afbc_encode_test hevc /data/local/tmp/8bit-main-1f.annexb /data/local/tmp/out.h265
```

> 输入必须是**单帧** Annex-B（探针只取第一帧就销毁解码器；多帧码流会在
> cros-codecs 里留下未回收的 queued frame 并 panic）。生成方式：
> `ffmpeg ... -frames:v 1 -f hevc out.h265`。

不需要停 SurfaceFlinger；探针只碰 `/dev/dri/card0`（gbm）和 rkvenc。

## 预期输出

```text
capture[0]: 1920x1080 pitch=2880（线性等效）size=...（minigbm AFBC）
decoded: 1920x1080 fourcc=YU08 fd=... bpl=1920 coded_h=1088
encoder: /dev/videoN driver=rkvenc card=rockchip-rkvenc
OUTPUT fmt: YU08 1920x1080 planes=1 bpl=1920 size=...
CAPTURE fmt: HEVC 1920x1080 planes=1 bpl=0 size=...
encoded: bytesused=...
wrote ... bytes to /data/local/tmp/out.h265
```

| 现象 | 含义 |
|---|---|
| `OUTPUT fmt ... bpl=1920` | 驱动把 AFBC header stride 协商成 `ALIGN(width,64)` |
| `DQBUF` 超时 | `afbcd_en`/`ADR_SRC1`/header stride 有误，硬件没有完成 |
| 输出能软解但花屏 | body 基址或 payload 偏移与解码器不一致 |
| `QBUF -EINVAL` | minigbm 缓冲小于驱动 `sizeimage`，或 plane length 没给够 |
| `fourcc=NV12` | `CROS_CODECS_CAPTURE_FOURCC=YU08` 没生效 |

## 已验证结论（2026-12-09）

1080p HEVC 8bit 单帧：输出可正常解码，画面与源一致（PSNR≈30dB，差异来自
x265 编码损失）。关键点是 **`ADR_SRC1` 必须传 header 基址**：AFBC_V2 的
header 内部已经带 body 偏移，再叠加 `payload_offset` 会让每个 16x16 块
读到错误数据，表现为整屏块状噪声。

---

# 零拷贝转码探针（解码 surface → 编码器）

验证 v4l2_codec2 的 AFBC 输入识别与首帧重协商（补丁
`v4l2_codec2/0005`）。解码器的输出 surface 直接作为编码器 input surface，
不经过 CPU 拷贝，也不经过 SurfaceFlinger。

## 构建与运行

```bash
m afbc_transcode_test
adb push $OUT/system/bin/afbc_transcode_test /data/local/tmp/
adb push <8bit>.mp4 /data/local/tmp/

/data/local/tmp/afbc_transcode_test /data/local/tmp/in.mp4 /data/local/tmp/out.h265 h265
```

> 这是**系统**可执行文件（依赖 `libmediandk`），不要放到 `/vendor/bin`。
> 输入必须是 8bit 视频（VEPU540 不支持 10bit 源）。

## 判读

```bash
logcat -c
/data/local/tmp/afbc_transcode_test /data/local/tmp/in.mp4 /data/local/tmp/out.h265 h265
logcat -d -s V4L2EncodeComponent:* V4L2Encoder:* | grep -i 'afbc\|YU08\|format'
```

期望看到：

```text
Input frame format: NV12 (AFBC)
Input format set to ... (coded size: ...)
```

| 现象 | 含义 |
|---|---|
| `Input frame format: NV12 (AFBC)` | 解码器确实把 0x160 AFBC 缓冲交给了编码器 |
| `YU08` / `bpl=1920` | 编码器首帧成功重协商到 AFBC 输入 |
| 只有线性格式日志 | 转码 surface 没有传 AFBC（framework 选了线性缓冲） |
| 编码器报 `AFBC input format change requested too late` | 首帧重协商时机不对（不应出现） |

输出码流在主机上验证：

```bash
ffprobe -hide_banner out.h265
ffmpeg -hide_banner -i out.h265 -frames:v 1 -y out.png
```
