# RGA 补丁：dmabuf 尺寸与 YVU420 色度平面顺序

对应变更：`openspec/changes/orangepi-3b-decode-bringup`（RGA 硬件搬运阶段）。

本目录保存主线 `drivers/media/platform/rockchip/rga/` 的本地增量补丁。补丁不参与
Android 构建，由维护者在板级内核仓库（`kernel-6.18/common`）执行 `git apply`。

## 背景

主线 RGA（V4L2 mem2mem）默认假设导入的 dma-buf 页面数不超过格式所需：

```c
for_each_sgtable_dma_page(sgt, &iter, 0) {
    if (n_desc > max_desc)
        return -EINVAL;
    ...
}
```

`max_desc` 由 `sizeimage` 换算而来。rkvdec 的 CAPTURE buffer 在 YUV 平面之后还带有
colmv（HEVC 参考帧运动向量缓存）和少量余量，实际 dma-buf 比 `sizeimage` 大，于是
QBUF 直接返回 `-EINVAL`。

## 改动

`fill_descriptors()` 在填满格式所需的描述符后停止，忽略 dma-buf 尾部的多余页面；
不再因为 dmabuf 更大而拒绝整个 buffer。硬件只访问 `[0, sizeimage)`，忽略多余部分
是安全的。

## 验证

- 修改前：`rga_m2m_test` 用精确尺寸的 dmabuf 可以跑通，但 Codec2 的 4K/1080p
  解码帧（带 colmv 的更大 dmabuf）QBUF 失败，日志回退 `copy backend: CPU`。
- 修改后：`/data/local/tmp/rga_m2m_test 3840 2160 100 dmabuf` 正常，Codec2 日志
  `copy backend: RGA`，RGA 抽样校验（源 NV12 与目标 YV12 逐字节对比）通过。

## 0002: 修正 YVU420 的色度平面顺序

### 问题

V4L2 规定 `V4L2_PIX_FMT_YVU420` 的平面顺序是 **Y, Cr, Cb**（plane 1 是 Cr），
但主线驱动在 `rga_buf_prepare()` 里把 plane 1 当作 Cb 填给了 `u_off`：

```c
rbuf->offset.u_off = offsets[1];
rbuf->offset.v_off = offsets[2];
```

RGA 硬件（RK3566，0x03.02）实测把源的 Cb 写到 `u_off`、Cr 写到 `v_off`，
结果 Android YV12（Y, Cr, Cb）的目标 buffer 第一个色度平面被写成了 Cb，
颜色错位。Codec2 组件侧的抽样校验会失败并回退 CPU，日志 `copy backend: CPU`。

### 改动

单平面 YVU420 时交换 `u_off/v_off`，让 Cr 落在 plane 1、Cb 落在 plane 2。
YUV420（plane 1 = Cb）和其它多平面格式保持原行为。

### 验证

`rga_m2m_test` 的目标校验改为 plane1(V)=0x60、plane2(U)=0x50；
应用补丁后应输出 `OK`，未应用时会 `MISMATCH`。

## 上游状态

这两个都是主线驱动的通用/规范问题：

- 0001 可整理为 `media: rockchip: rga: accept dma-buf larger than the format size`；
- 0002 可整理为 `media: rockchip: rga: fix YVU420 chroma plane order`。

两者都值得提交 linux-media。

## 0003: 支持 NV15（packed 10bit）作为源，硬件降为 8bit

### 规格依据（先定规格，再实现）

| 能力 | 证据 | 结论 |
|---|---|---|
| VDPU346 的 10bit 输出 | 主线驱动只注册 `NV15`，设备输出与参考逐字节一致 | 解码侧固定为 packed NV15 |
| RGA2-Enhance 10bit 输入 | RK3566 数据手册 §1.2.10：输入支持 `YUV420SP10bit`，输出 `YUV-8bits` | NV15 → 8bit YUV 应在 RGA 内完成 |
| 硬件 10bit unpack/舍入 | 厂商 RGA2 寄存器（`yuv10_e`/`yuv10_round_e`、1:1 scaler bypass）与上游同名补丁 | 不需要 CPU 参与像素转换 |

因此主线 RGA 驱动缺的不是硬件能力，而是 `V4L2_PIX_FMT_NV15` 的注册和两个控制位。

### 改动

- `rga.c`：注册 `NV15`（`depth=15`、`uv_factor=4`），只允许作为 OUTPUT 源；
- `rga-hw.c`：源为 10bit 时置 `yuv10_e`、`yuv10_round_e`；无缩放/旋转/镜像时把
  `hscl_mode`/`vscl_mode` 改为 1:1 bypass，绕开“每两个 128 像素块的后一块错位”的
  硬件 quirk；
- `rga-buf.c`：平面偏移改用 `stride * height`，因为 packed 10bit 的 stride ≠ width；
- `rga-hw.h`、`rga.h`：新增 bypass 模式、`yuv10` 位域与格式标志。

移植自 `libva-v4l2_request`（avd-fixes，Ondrej Jirman）的
`0001-media-rockchip-rga-Add-support-for-downconverting-fr.patch`；其中
`fill_descriptors()` 的 hunk 已由本目录 0001 覆盖，未重复引入。

### 验证

- `v4l2-ctl -d /dev/video0 --list-formats-out` 应出现 `NV15`；
- 播放 1080p/4K HEVC Main10，Codec2 日志应为 `copy backend: RGA`；
- RGA 不可用或失败时 shim 仍回退 `CPU-NV15`（画面正确但 4K 掉帧）。
