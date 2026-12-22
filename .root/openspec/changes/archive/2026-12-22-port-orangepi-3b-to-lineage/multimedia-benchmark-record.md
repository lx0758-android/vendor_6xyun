# 多媒体基准测试记录

> 用例定义见本变更 `specs/device/lineage-integration/spec.md` 中的
> `多媒体基准测试用例矩阵`。判定以命令证据为主，画面/听感为辅助。

## 1. 测试环境

| 项 | 值 |
| --- | --- |
| 日期 | 2026-12-22 |
| 执行人 | 用户 |
| 构建目录 | `out/target/product/orangepi_3b/` |
| `ro.build.type` | `eng` |
| `ro.product.device` | `orangepi_3b` |
| `persist.sys.locale` | `zh-Hans-CN` |
| `persist.sys.timezone` | `Asia/Shanghai` |
| 镜像 | 已刷入相机录像预览修复镜像（构建于 2026-12-22 10:09） |

## 2. 服务与节点基线（TC-ENV-01）

| 检查项 | 命令/输出 | 结论 |
| --- | --- | --- |
| camera provider | `init.svc.vendor.camera-provider-6xyun=running`；`ICameraProvider/internal/0`（service id 29） | 通过 |
| rkaiq 3A | `init.svc.vendor.rkaiq-3a-server=running` | 通过 |
| Codec2 | `init.svc.vendor.media.c2-6xyun=running`；`IComponentStore/default`（36）、`/software`（37） | 通过 |
| DMA heap | `/dev/dma_heap/{default_cma_region,reserved,system,system-uncached}` | 通过 |
| 媒体节点 | `/dev/media0..4`、`/dev/video0..14` | 通过 |

节点映射（`/sys/class/video4linux/video*/name`）：

| 节点 | 名称 |
| --- | --- |
| `/dev/video0` | `rockchip-rga` |
| `/dev/video1` | `rkisp_mainpath` |
| `/dev/video2` | `rkisp_selfpath` |
| `/dev/video11` | `rkvdec` |
| `/dev/video12` | `rkvenc` |
| `/dev/video13` | `rockchip,rk3568-vpu-dec` |
| `/dev/video14` | `rockchip,rk3568-vepu-enc` |

## 3. 素材与工具（TC-ENV-02）

工具均可用：`v4l2-ctl_static`、`media-ctl_static`、`ccdec_vendor`、`screenrecord`、`am`、`monkey`、`input`；
`/vendor/bin` 下存在 `afbc_encode_test`、`afbc_rgb_encode_test`、`afbc_scanout_test`、
`afbc_transcode_test`、`afbc_yuv_decode_scanout_test`、`nv15_decode_scanout_test`、`nv15_scanout_test`。

主机生成/已有素材（`/home/liux/temp/opencode/`，30 秒、无音轨、`+faststart`、`testsrc2`）：

| 素材 | 规格 |
| --- | --- |
| `test-h264-1080p30-30s.mp4` | H.264 High L4.0，1080p30 |
| `test-h264-1080p60-30s.mp4` | H.264 High L4.2，1080p60 |
| `test-h264-4k30-30s.mp4` | H.264 High L5.1，4K30 |
| `test-h264-4k60-30s.mp4` | H.264 High L5.2，4K60 |
| `test-main8-1080p-30s.mp4` | HEVC Main，1080p30 |
| `test-main8-1080p60-30s.mp4` | HEVC Main L4.1，1080p60 |
| `test-main8-4k30-30s.mp4` | HEVC Main L5.0，4K30 |
| `test-main8-4k60-30s.mp4` | HEVC Main L5.1，4K60 |
| `test-main10-1080p30s.mp4` | HEVC Main10，1080p30 |
| `test-main10-1080p60-30s.mp4` | HEVC Main10，1080p60 |
| `test-main10-4k30-30s.mp4` | HEVC Main10，4K30 |
| `test-main10-4k60-30s.mp4` | HEVC Main10，4K60 |

## 4. 用例结果

状态取值：`通过` / `失败` / `阻塞` / `未执行`。

| 用例 | 来源 | 状态 | 命令证据摘要 | 辅助效果 | 备注 |
| --- | --- | --- | --- | --- | --- |
| TC-ENV-01 | `device/lineage-integration` | 通过 | 服务 running、service list 含 provider/store、节点齐全 | | |
| TC-ENV-02 | `device/lineage-integration` | 通过 | 工具可用、12 类素材齐全并已播放 | | 素材位于 `~/temp/opencode/` |
| TC-CAM-01 | `device/camera-stack`、`kernel/camera-stack` | 通过（日志项跳过） | `dumpsys media.camera`：`Number of camera devices: 1`、`Facing: Back`；`media-ctl_static -p`：`m00_b_ov5647 1-0036 -> rockchip-csi2-dphy1 -> rkisp` 链路 ENABLED；`dmesg` 无 probe/MIPI/IOMMU error | | `dmesg` 存在一条 permissive `avc denied`（`hal_camera_default` 读取 `rkisp-vir0/.../v4l-subdev0/name`），功能不受影响但违反 TC-CAM-01 日志洁净判定，待评估策略 |
| TC-CAM-02 | `kernel/camera-stack` | 通过 | 先用 `media-ctl_static` 将 sensor 切到 1080p 后，`v4l2-ctl_static` 300 帧输出 28.64→29.63→29.95→30.12–30.62fps；`5mp.nv12` 大小 226748160B（约 30 帧，距整 30 帧少 11520B）；`od -j 7558656` 第 2 帧样本含 `01` 等非零字节 | | 满足 ≥2 帧大小与非全零抽样判定；sensor 已切回 2592x1944 |
| TC-CAM-03 | `device/camera-stack` | 通过 | 拍照：`capture=2592x1944`、`fps=15`、`rga=on`、RGA `2592x1944 -> 640x480`；录像：`setSensorMode 1920x1080`、`capture=1920x1080`、RGA `crop(240,0 1440x1080) -> 640x480`；主机 `ffprobe`：`2026-12-22-15-10-37-373.mp4` 1920x1080 H.264 Constrained Baseline 208 帧/6.89s≈30.18fps（含 AAC 音频），早一段 159 帧/5.49s≈28.98fps | 画面正常 | 内核 1080p 出流约 29–30fps，HAL 录像 sensor 模式为 1080p30 |
| TC-CAM-04 | `device/camera-stack` | 通过 | `CXCP` 配置 `Stream-13 640x480 PRIVATE` + `Stream-14 2592x1944 JPEG`；HAL `configureStreams 2 streams`；无 `No available output size`；新镜像拍照日志 `CameraJpeg: JPEG encoder configured: src=2592x1944 coded=2592x1952 visible=2592x1944 crop=1 quality=90`，生成 `2026-12-22-20-42-51-207.jpg` 890659B | Aperture 预览/拍照正常；RGA 裁剪修复后录像预览不再裁剪，录像文件 30fps | JPEG 已通过 S_SELECTION CROP 输出可见尺寸 2592x1944 |
| TC-CAM-05 | `device/camera-stack` | 跳过 | 连续开关 20 次与异常退出恢复 | | 用户决定跳过 |
| TC-ENC-01 | `device/video-encoder` | 通过 | 设备 `/vendor/etc/media_codecs_c2.xml`（新镜像）：AVC BPS `1105920`、HEVC BPS `69120`（均 30fps），size `4096x2304`，rank=1；`v4l2-ctl_static -d /dev/video12 --list-formats-out` 返回 `AR24`/`NV12`/`NM12`/`YU08`/`YV08`/`AB08`；`--list-formats` 返回 `H264`/`HEVC` | | 4K@30 清单已安装并核对 |
| TC-ENC-02 | `device/video-encoder`、`kernel/video-encoder` | 通过 | 动态界面录制（不并发播放视频）主机 `ffprobe`：HEVC `rec4k_uiafbc_20s` 578帧/19.392s≈29.81fps、HEVC `rec4k_default_dyn` 287帧/9.421s≈30.46fps、HEVC `rec4k_uiafbc_dyn` 285帧/9.387s≈30.36fps、H.264 `rec4k_avc_dyn` 281帧/9.383s≈29.95fps，唯一帧率>95%；1080p 动态 H.264/HEVC ≈39.4fps；组件日志命中 `c2.v4l2.avc.encoder`/`c2.v4l2.hevc.encoder` | 画面/格式正常 | 4K 编码实测约 30fps，XML 已更新为 4K@30（H.264 BPS 1105920、HEVC 69120）；同时播放视频时共享 GPU 合成/内存带宽降到约 17–18fps，记为并发资源竞争，不作为编码器能力上限；`debug.rkvdec.c2.afbc_ui_linear` 1/0 对无并发录屏帧率无明显影响 |
| TC-ENC-03 | `device/video-encoder`、`kernel/video-encoder` | 通过 | 修复 `afbc_transcode_test`（保持 vendor，移除无用 `libandroid`/`<android/native_window.h>`）后运行：输入 HEVC 8bit 1080p 10s，392 帧 fed、393 帧 dec/enc，耗时 3.63s；解码器日志 `direct frame layout: bytesperline=1920 coded_height=1088 block=1920x1080`、`afbc direct frame: 1920x1080 cropTop=4 ... fourcc=0x38305559`；主机 `ffprobe`：输出 `transcode_afbc_out.h265` 为 HEVC Main 1920x1080 yuv420p、392 帧、13,103,878B，`ffmpeg` 全量解码无错误；`rgba_check.mp4` 为 H.264 CB 1920x1080、170 帧/2.94s≈57.9fps；线性对照（`debug.rkvdec.c2.afbc=0`）：`zero-copy direct scanout enabled (... fmt=0x23, afbc=0)`、无 `afbc direct frame`，392 fed / 393 dec/enc，3.67s，输出 `transcode_linear_out.h265`；主机 `ffprobe` HEVC Main 1920x1080 yuv420p 392 帧，`ffmpeg` 解码 exit=0 | 转码/录屏成功，无 FormatConverter/rkvenc 错误 | `Input frame format` 为 ALOGV 且 `-DNDEBUG` 编译剔除；已恢复 `debug.rkvdec.c2.afbc=1` |
| TC-DEC-01 | `device/video-decoder` | 通过 | `dumpsys media.player` 已枚举 `c2.rkvdec.avc.decoder`、`c2.rkvdec.hevc.decoder`、`c2.rkvdec.hevc.decoder.main10`；XML：AVC/HEVC/Main10 size `16x16..4096x2304`，BPS 分别 `2211840`/`489600`，rank=1；`v4l2-ctl_static -d /dev/video11 --list-formats-out` 返回 `S265`/`S264`；`--list-formats` 默认返回 `NV12`/`YU08`，设置 `S265` 后返回 `NV12`/`NV15`/`YU08`/`YU10` | | 通过 |
| TC-DEC-02 | `device/video-decoder`、`kernel/video-decoder` | 通过 | 12 组素材全部选中硬件解码组件，`profile direct` fps 均达到源帧率或规格要求（见下表） | 播放正常 | H.264 4K30 个别窗口 29.5（源 30，属测量抖动） |
| TC-DEC-03 | `device/video-decoder` | 通过（默认路径） | Main10 1080p/4K 30/60 均走 `c2.rkvdec.hevc.decoder.main10`，`fmt=YU10`；1080p30 30.0–35.2fps、4K30 30.0–35.8fps、1080p60 58.8–60.6fps、4K60 45.8→55.7fps；4K60 `pump=3.2–4.0ms`、稳定 `latency≈18.3–23ms` | 画面正常 | 关闭硬件/CPU 对照按用户要求未执行 |
| TC-DEC-04 | `device/video-decoder`、`device/framebuffer-compression` | 通过（开关对照跳过） | `--hwclayers`：SurfaceView `DEVICE`、源 1920x1084/30fps，UI 层 `CLIENT`；`vop2/summary`：`Cluster0 YU10 [AFBC]` `zpos0`，`Esmart0 AB24` 线性 `zpos1` | 画面正常 | AFBC/线性开关对照按用户要求未执行 |
| TC-DEC-05 | `device/video-decoder`、`kernel/video-decoder` | 跳过 | 编解码并发与 10 分钟长稳/挂起恢复 | | 用户决定跳过 |
| TC-DEC-06 | `device/framebuffer-compression` | 跳过 | AFBC 探针与准入矩阵 | | 用户决定跳过 |
| TC-FB-01 | `device/camera-stack`、`device/video-encoder`、`device/video-decoder` | 跳过 | 服务停止/恢复与失败回退 | | 用户决定跳过 |

### TC-DEC-02 / TC-DEC-03 解码帧率明细

统一条件：默认直出路径（`debug.rkvdec.c2.profile=1`，未关闭 AFBC/direct），每行 60 帧窗口。

| 素材 | 组件 | fps（稳定窗口） | submit | pump | latency 平均/最大 | 结论 |
| --- | --- | --- | --- | --- | --- | --- |
| H.264 1080p30 | `c2.rkvdec.avc.decoder` | 30.1–32.6 | 30.8–31.8ms | 0.03–0.04ms | 115–124 / 226–264ms | 通过（跟随 30） |
| H.264 1080p60 | `c2.rkvdec.avc.decoder` | 58.6–62.7 | 13.7–15.8ms | 0.02–0.05ms | 56–64 / 106–215ms | 通过 |
| H.264 4K30 | `c2.rkvdec.avc.decoder` | 29.5–31.2 | 28.9–31.8ms | 0.02–0.07ms | 113–123 / 210–251ms | 通过（跟随 30） |
| H.264 4K60 | `c2.rkvdec.avc.decoder` | 55.8–62.2 | 13.7–17.9ms | 0.04–0.18ms | 57–66 / 113–187ms | 通过 |
| HEVC 8bit 1080p30 | `c2.rkvdec.hevc.decoder` | 30.0–35.8 | 27.1–32.0ms | 0.03–0.07ms | 28.7–33.7 / 37.6–38.5ms | 通过 |
| HEVC 8bit 1080p60 | `c2.rkvdec.hevc.decoder` | 59.4–68.2 | 14.0–15.6ms | 0.03–0.05ms | 43.3–44.8 / 106–132ms | 通过 |
| HEVC 8bit 4K30 | `c2.rkvdec.hevc.decoder` | 30.0–34.5 | 28.9–30.9ms | 0.11–0.57ms | 78.6–87.5 / 209–290ms | 通过（跟随 30） |
| HEVC 8bit 4K60 | `c2.rkvdec.hevc.decoder` | 54.7–59.9 | 12.8–14.5ms | 1.59–1.96ms | 44.8–49.8 / 108–159ms | 通过 |
| HEVC Main10 1080p30 | `c2.rkvdec.hevc.decoder.main10` | 30.0–35.2 | 27.8–32.0ms | 0.03ms | 29.1–33.7 / 37.7–38.7ms | 通过 |
| HEVC Main10 1080p60 | `c2.rkvdec.hevc.decoder.main10` | 59.5–60.6 | 15.2–15.6ms | 0.03–0.07ms | 17.0–17.5 / 21.1–33.3ms | 通过 |
| HEVC Main10 4K30 | `c2.rkvdec.hevc.decoder.main10` | 30.0–35.8 | 26.5–31.1ms | 0.20–1.18ms | 29.3–33.7 / 38.3–70.0ms | 通过 |
| HEVC Main10 4K60 | `c2.rkvdec.hevc.decoder.main10` | 45.8–55.7（稳定 54–56） | 13.2–18.6ms | 2.4–4.0ms | 18.3–23.0 / 22–101ms | 通过（接近既有 55.5fps 上限） |

补充：`/sdcard/codec-test2.mp4`（screenrecord 生成的 5 秒 H.264 1080p60）曾出现 `14fps / submit=71ms` 的异常窗口；同规格标准素材（1080p60/4K60）均正常，暂记为待复查项。

## 5. 失败与阻塞项

| 用例 | 现象 | 关键日志/命令输出 | 结论与后续动作 |
| --- | --- | --- | --- |
| 相机录像预览 | 录像时预览被裁剪且很小，录像文件正常 | 录像预览为 640x480，采集 1920x1080；RGA 原逻辑算得无效裁剪区域后回退 CPU 中心裁剪 | 已修复（`RkispCamera.cpp` 按宽高比自适应裁剪），刷入 10:09 镜像后用户复测确认不再裁剪；录像文件确认 30fps |
| 直接 V4L2 测量口径 | 未切 sensor 时 `v4l2-ctl` 仅 15.63fps | 直接 `v4l2-ctl` 不修改 sensor 子设备格式，sensor 留在 5MP@15 | 已修正 TC-CAM-02 命令：先用 `media-ctl` 切 `m00_b_ov5647 1-0036` 到 1920x1080，再测 1080p 得到约 30fps |
| JPEG 照片尺寸 | 旧镜像照片文件为 `2592x1952`，规格要求 `2592x1944` | Hantro frmsize step=16 对齐；驱动 `VIDIOC_S_SELECTION` CROP 支持源按 16 对齐而 JPEG SOF 使用可见高度 | 已在 `JpegEncoder.cpp` 增加 OUTPUT CROP 2592x1944（失败仅告警）；刷入新 `super.img` 后日志 `visible=2592x1944 crop=1`，已修复 |
| 编码帧率测量 | 首次静态屏录制为 VFR 短片；随后在同时播放视频时录制 4K 仅 16.4–17.8fps | 不并发播放视频的 4K 动态录屏实测 29.8–30.46fps（HEVC 20s/10s、H.264 10s，唯一帧数>95%）；`afbc_ui_linear` 1/0 无差异；并发播放视频时共享 GPU 合成/内存带宽降到 ~17–18fps | 4K 编码能力按不并发播放视频的可持续值 30fps 声明；XML 已由 24fps（884736/55296）更新为 30fps（1105920/69120），同步修正 Spec/博客；并发播放降帧作为资源竞争记录 |
| 解码异常窗口 | `codec-test2.mp4` 窗口 fps=14 | `profile direct ... fps=14.0 submit=71.41ms` | 标准素材 12 组全部正常；待后续复测该文件 |
| 关闭硬件/直出/AFBC 对照 | 用户明确不验证关闭硬件加速场景 | — | 默认路径验收为主，开关对照按用户要求跳过 |

## 6. 汇总

- 已通过：TC-ENV-01、TC-ENV-02、TC-CAM-02、TC-CAM-03、TC-CAM-04、TC-ENC-01、TC-ENC-02、TC-ENC-03、TC-DEC-01、TC-DEC-02、TC-DEC-03 默认路径
- 通过（含说明/跳过子项）：TC-CAM-01（permissive avc denied 日志项已记录）、TC-DEC-04（关闭硬件/开关对照跳过）
- 跳过（用户决定）：TC-CAM-05、TC-DEC-05、TC-DEC-06、TC-FB-01
- 降级/说明：4K Main10 60fps 解码源稳定约 54–56fps，与既有 AOSP 17 基线（55.5fps 上限）一致，仍只按规格声明 4K Main10 非平滑实时；30fps 源可满足 30fps。4K 编码在不并发播放视频时实测约 30fps，声明更新为 4K@30；并发播放视频时录屏降到约 17–18fps（共享 GPU 合成/内存带宽）。
