# Tasks

## 1. 确认硬件上限

- [x] 1.1 用 `v4l2-ctl -d /dev/video2 --set-fmt-video-out=width=4096,height=2304,pixelformat=NV12 --get-fmt-video-out` 确认返回 4096×2304；验证：输出与 `rkvenc.c` 的 `pic_size=0` 分支一致
- [x] 1.2 记录 `dmesg | grep -i rkvenc` 与 `/sys/class/video4linux/video2/name`，作为 `pic_size=0` 的辅助证据；验证：证据写入 design 或 change 备注

## 2. 放开清单闸门

- [x] 2.1 修改 `media_codecs_c2.xml`：H.264 `size` 4096×2304、`blocks-per-second` 884736（@24）；HEVC `size` 4096×2304、`blocks-per-second` 55296（@24）；验证：XML 可解析，`git diff` 只含这两组 Limit 与注释
- [x] 2.2 在 XML 注释里写清推导依据（`pic_size=0`、尺寸×帧率×块数的算式、40Mbps 上限、不声明 4K@30/60）；验证：注释与 spec 的“尺寸与块率一致”场景一致

## 3. 4K 录制实测

- [x] 3.1 4K HEVC：`screenrecord --codec-name c2.v4l2.hevc.encoder --size 3840x2160 --bit-rate 40000000 --time-limit 10`；验证：`ffprobe` 显示 3840×2160、画面完整；动态实测 18.4fps，硬件单帧中位数 34.5ms/均值 42.1ms（≈24fps），按 24fps 声明
- [x] 3.2 4K H.264：同上换 `--codec-name c2.v4l2.avc.encoder`；验证：3840×2160、画面完整；动态实测 18.4fps，按 24fps 声明；H.264 需补 Level 5.2 与宽图 slice split
- [x] 3.3 确认走的是硬编：`logcat` / `dumpsys media.codec` 中出现 `c2.v4l2.hevc.encoder` 或 `c2.v4l2.avc.encoder`；验证：没有落到软件编码器
- [x] 3.4 资源与稳定性：记录编码期间 CPU 占用、温度、峰值内存、是否出现 `rkvenc` 超时；验证：CPU 约 145%、温度 48.3/47.8°C、Used RAM 1.43GB、`dmesg` 无 rkvenc 超时

## 4. 收口

- [x] 4.1 按实测结论收口：画面完整、稳定性/温度正常，但 4K@30 帧率不达标；保留 4K `size`，把 `blocks-per-second` 降到实测可持续的 24fps，并写明原因
- [x] 4.2 同步文档：XML 注释、proposal、design、spec delta 统一为“4K 实验性、24fps、不声明 30/60”；验证：文档与 XML 一致
- [x] 4.3 归档本 change 前跑一遍 1080p 编码回归，确认 4K 改动没有影响原有路径；验证：1080p HEVC 动态 28fps、H.264 动态 28.6fps，画面完整
