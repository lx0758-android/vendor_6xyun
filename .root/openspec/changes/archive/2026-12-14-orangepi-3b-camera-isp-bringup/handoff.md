# 交接：Orange Pi 3B camera HAL（2026-12-13）

## 当前状态

已上机验证：

- 自研 AIDL provider/device/session V2，注册 `ICameraProvider/internal/0`
- Camera2 预览：1080p NV12；AOSP ZSL 下 5MP YUV + 1080p 预览，15fps；RGA 全 FOV
- 5MP 拍照：2592×1944 JPEG（应用侧软编码）
- open/close 20 次、fd 无泄漏、异常退出恢复
- SELinux：`hal_camera_default` / `rkaiq_3A_server` 无 denied
- 录像视频轨：API1 三路流（预览+录像+JPEG），5 分钟 3321 帧 / 167MB，视频轨 Status:0

未完成：

1. ~~板载 mic 采集~~ **已完成**：HAL 用属性注入的 card1/device0 打开采集，21 秒录像
   音频 1050 帧、`Audio track stopped. Status:0`，mp4 正常落盘（`/sdcard/Movies`）。
2. ~~JPEG BLOB 流~~ **已完成**：Hantro `/dev/video14`（NV12M→JPEG），录像中单击预览即可拍照；
   输出 1920×1088（16 对齐补黑），`camera3_jpeg_blob` 正确。验收入口：录像中**单击预览画面**
   （`VideoModule.onSingleTapUp` → `takeASnapshot`），不是快门按钮。注意顺序：先 S_FMT CAPTURE 再
   S_FMT OUTPUT，否则驱动会把 OUTPUT 重置成 YUV420M（3 平面）导致 QBUF -EINVAL。
3. 1080p30（D14 延后）；无 sensor 启动；I2C1 共用；10 分钟录像稳定性。

## 代码位置

```text
vendor/6xyun/source/hardware/camera/
├── README.md
├── rkaiq/                       # 3A / IQ
└── hal/
    ├── provider/CameraProvider.*
    ├── device/CameraDevice.*        # 静态能力、模板
    ├── device/CameraDeviceSession.* # 流配置、请求、结果
    ├── device/StreamBufferCache.*
    ├── hw/RkispCapture.*            # /dev/video1
    ├── hw/RkispCamera.*             # 目标流、RGA、filling
    ├── hw/RgaConverter.*            # /dev/video0 V4L2 M2M
    └── metadata/MetadataUtils.*
```

集成：

- `vendor/6xyun/product/orangepi_3b/ProductConfig.mk`（包、特性 XML、media_profiles）
- `vendor/6xyun/product/orangepi_3b/sepolicy/`（hal_camera_default、rkaiq）
- 内核补丁：`vendor/6xyun/source/patches/kernel/camera-isp-v21/`

## 关键实现点

- 设备名 `device@1.1/internal/0`（AIDL 设备名 major 必须为 1）
- Buffer 用 `libui` `GraphicBufferMapper::importBufferNoValidate + lockYCbCr`
- `HalStream.overrideDataSpace` 只对 `IMPLEMENTATION_DEFINED` 覆盖；YUV/JPEG 保持请求值
- 采集尺寸只取非 BLOB 流的最大尺寸；API1 的 5MP JPEG+30fps 会触发 MIPI 错误，所以 API1 按 1080p 采集
- 采集尺寸不变时“就地重配”，不 stop/start V4L2；否则 rkaiq 重新初始化会卡在第一帧
- `dequeueFrame` 最多等 2 秒，避免 sensor 异常时永久占用 framework buffer
- `media_profiles_V1_0.xml` 必须有 3 档 `ImageEncoding`

## 构建与烧写（用户执行）

```bash
cd /projects/android/android_17
source build/envsetup.sh
lunch orangepi_3b cp2a userdebug
m vendorimage -j$(nproc)
# 内核/DTS 改动后：
cd /projects/android && bash build-kernel.sh
```

当前镜像：`out/target/product/orangepi_3b/vendor.img`（2026-12-13 15:55 之后）。

## 下一轮顺序

1. ~~音频~~ **已完成**（见 D15）。若复现排查，关键证据是
   `alsa_device_proxy: proxy_open(card:X device:Y PCM_IN)`，以及
   `AHAL_AlsaUtils: openProxyForAttachedDevice ... address=<c,d>`。
   补丁在 `source/patches/aosp/hardware/interfaces/0001-audio-primary-alsa-card-configurable.patch`。
2. **Hantro JPEG**：实现 `/dev/video14` 的 `NM12 -> JPEG`，写入 BLOB buffer + `camera3_jpeg_blob`；`libjpeg` 回退。
3. **10 分钟录像**：音频修复后跑 7.3，记录 CPU/帧率。
4. **5.5 无 sensor**：拔模组开机，确认 provider 不崩、0 设备。
5. **7.2 I2C1 共用**：接 DSI 屏/触摸做预览压力。
6. **D14/1080p30**：非 ZSL 模式切换或 1080p-only 分支，按需再做。


## 视频播放回归（已修复）

- 现象：所有本地视频黑屏、有声音、进度条前进；日志 `RkvdecC2Decoder: rkvdec_create
  failed` → `NuPlayerDecoder: Failed to start [c2.rkvdec.avc.decoder] (err=-12)`。
- 根因：cros-codecs 的 `enumerate_devices()` 只检查 OUTPUT_MPLANE，相机补丁引入的
  `video7 = rkisp_rawrd0_m`（只有输出队列、bus 与 media0 匹配）排在 `video11 = rkvdec`
  之前被选中；建 CAPTURE_MPLANE 队列时失败。
- 修复：`patches/aosp/system/cros-codecs/0014-enumerate-require-capture-queue.patch`，
  枚举时同时要求两个队列。实测恢复为 `video11 + media1`。
- 排查工具：`codec2/rkvdec/shim/src/lib.rs` 已内置 android_logger（tag `rkvdec`），
  解码器创建失败时会打印每个 video/media 节点的判定结果。

## 已知坑

- 硬件编码器“装了但没被选中”：先看 `Codec2InfoBuilder: could not create interface` /
  `V4L2EncodeInterface: No supported profiles`（枚举上限）→ 再看 `media_codecs_c2.xml`
  的 `rank` → 最后看能力过滤。
- AOSP Camera2 在零相机设备上会因 `cameras[0]` 越界崩溃，属应用侧限制。

- 失败会话（MIPI 错误/配置失败）会留下 ISP/3A 脏状态，重启恢复；不要连续在脏状态里判断。
- `rockchip,trcm-sync-tx-only` 是“TX 时钟供 RX 用”，不是关闭采集；删掉会导致连 playback PCM 都没有。
- AOSP Camera2 的录像走 API1，不是 API2；API1 在 startPreview 阶段就配置 BLOB。
- 相机应用软编码 JPEG 依赖 `media_profiles` 的 3 档 `ImageEncoding`。
