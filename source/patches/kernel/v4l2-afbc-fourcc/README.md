# kernel/v4l2-afbc-fourcc

内核 v4l2 core 对 Rockchip 私有 AFBC fourcc 的描述补齐。

## 现象

启动或媒体服务 (`Codec2`) 打开 `/dev/video11`（rkvdec）/`/dev/video12`（rkvenc）
执行 `VIDIOC_ENUM_FMT` 时，内核 `v4l_enum_fmt()` 打印：

```text
------------[ cut here ]------------
Unknown pixelformat 0x38305559
WARNING: CPU: ... at drivers/media/v4l2-core/v4l2-ioctl.c:1561 v4l_enum_fmt+...
```

`0x38305559` 是 `YU08`（'Y','U','0','8'）的 fourcc。`v4l_fill_fmtdesc()` 的
描述表没有 Rockchip 私有 AFBC fourcc，走到 `default` 分支触发 `WARN(1, ...)`。

## 涉及的 fourcc

| fourcc | 值 | 用途 |
| --- | --- | --- |
| `YU08` | `0x38305559` | AFBC V2 YUV420 8bit（rkvdec 输出 / rkvenc 输入） |
| `YV08` | `0x38305659` | AFBC V1 YUV420 8bit（ISP/相机输出，rkvenc 输入） |
| `YU10` | `0x30315559` | AFBC V2 YUV420 10bit（rkvdec Main10 输出） |
| `AB08` | `0x38304241` | RGB AFBC（rkvenc 识别后拒绝，回退 ABGR32） |

## 补丁

| 文件 | 内容 |
| --- | --- |
| `0001-media-v4l2-core-describe-rockchip-afbc-fourccs.patch` | 在 `include/uapi/linux/videodev2.h` 增加 `V4L2_PIX_FMT_ROCKCHIP_AFBC_YU08` / `V4L2_PIX_FMT_ROCKCHIP_AFBC_YV08` / `V4L2_PIX_FMT_ROCKCHIP_AFBC_YU10` / `V4L2_PIX_FMT_ROCKCHIP_AFBC_AB08` 常量，并在 `v4l_fill_fmtdesc()` 用常量补充描述；不改变枚举顺序与能力声明，也不改格式布局计算 |

## 应用与验证

补丁不参与 Android 构建，需要维护者在板级内核仓库应用并重新产出内核发布目录：

```bash
cd /home/liux/projects/android/kernel_android-17-6.18/common
patch -p1 < /home/liux/projects/android/android_lineage_24.0/vendor/6xyun/source/patches/kernel/v4l2-afbc-fourcc/0001-media-v4l2-core-describe-rockchip-afbc-fourccs.patch
cd /home/liux/projects/android/kernel_android-17-6.18
../build-kernel.sh   # 实际执行 tools/bazel run --config=fast ... //common:orangepi3b_dist
```

内核发布产物更新后，重编 Android `bootimage`/`vendorbootimage` 并刷机，验证：

```bash
dmesg | grep -iE 'Unknown pixelformat|v4l_enum_fmt'   # 应无输出
v4l2-ctl_static -d /dev/video11 --list-formats-out
v4l2-ctl_static -d /dev/video12 --list-formats-out
```

枚举应显示各 AFBC 格式描述名，且不再出现 stack trace / WARN。
