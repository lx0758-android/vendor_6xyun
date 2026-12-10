# kernel/rkvdec-afbc

解码器 AFBC（YU08/YU10）输出相关补丁，对应 OpenSpec 变更
`orangepi-3b-afbc-bringup` 的 tasks 7.1 / 7.2。

## 来源

- 仓库：`kernel-6.18/common`（AOSP 官方内核 + 设备补丁）
- 上游文件：`drivers/media/platform/rockchip/rkvdec/`
- 参考实现：Rockchip MPP `mpp/base/mpp_buf_slot.c`（`get_afbc_min_size()`）、
  `mpp/hal/rkdec/common/vdpu_com.c`（`vdpu_afbc_align_calc()`）、
  `mpp/hal/rkdec/h264d/hal_h264d_vdpu34x.c`、`mpp/hal/rkdec/h265d/hal_h265d_vdpu34x.c`

## 补丁

| 序号 | 文件 | 内容 |
| --- | --- | --- |
| 0001 | `0001-media-rkvdec-vdpu346-afbc-output.patch` | VDPU346 CAPTURE 增加 YU08/YU10、AFBC 布局计算与寄存器配置 |

## 布局契约

```text
0                         header 区
   hdr_stride = ALIGN(width, 64)             每行 16B/超级块
payload_offset = ALIGN(hdr_stride * (ALIGN(height,16) + extra) / 16, 4K)
   H.264: extra = 16        HEVC: extra = 64
body:
   每 16x16 超级块 ALIGN(bpp*256/8, 128) 字节
   8bit  bpp = 12（420 8bit，1.5B/px）
   10bit bpp = 15（420 10bit，1.875B/px）
colmv:
   colmv_offset = payload_offset + body
   size = 128 * DIV_ROUND_UP(w,16) * DIV_ROUND_UP(h,16)
```

- 显示/GPU 只消费 header + body，header 里自带每个超级块的 payload 偏移，
  因此 body 的确切起点由生产端决定，消费端不能假设；
- colmv 仍按既有实现附加在末尾，`sizeimage = payload + body + colmv`；
- AFBC 帧的可见图像从第 4 行开始（MPP `offset_y = 4`），显示/合成需要补偿。

## 应用与验证

```bash
cd <kernel>/common
git apply /path/to/0001-media-rkvdec-vdpu346-afbc-output.patch
```

- `m bootimage` 编译通过；
- 默认路径（NV12/NV15）行为不变；
- 用户态显式请求 YU08/YU10 后再验证画面（见 tasks 7.6/7.7）。
