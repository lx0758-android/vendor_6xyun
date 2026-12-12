# 验收记录

环境：Orange Pi 3B（RK3566），Android 17（CP2A.260605.016），`orangepi_3b-userdebug`，
vendor 镜像 2026-12-13。

## 功能

| 项 | 结果 | 说明 |
| --- | --- | --- |
| provider 注册 | 通过 | `ICameraProvider/internal/0`，服务 running |
| Camera 0 | 通过 | `dumpsys media.camera`：1 device，facing BACK |
| 预览 | 通过 | 1080p NV12；5MP ZSL 下约 15fps；RGA 全 FOV 缩放 |
| 5MP 拍照 | 通过 | 2592×1944 JPEG；AOSP Camera2 ZSL YUV + 应用软编码 |
| AE/AWB | 通过 | 遮挡/恢复无持续偏绿或偏紫 |
| 固定焦距/无闪光灯 | 通过 | `afAvailableModes=[OFF]`，`flash.info.available=false` |
| 不支持能力 | 通过 | 仅 `BACKWARD_COMPATIBLE`；无 4K/60/RAW/HDR/双摄 |
| open/close 20 次 | 通过 | crash 空；关闭后 fd 恒为 8；clients 全部释放 |
| 应用异常退出恢复 | 通过 | force-stop 后可重新打开 |
| SELinux | 通过 | `rkaiq_3A_server`/`hal_camera` 无 avc denied（permissive 下验证） |
| 录像视频轨 | 通过 | API1 预览+录像+JPEG 三路；5 分钟编码 3321 帧 / 167MB，视频轨 Status:0 |
| 录像音频轨 | 通过 | `proxy_open(card:1 device:0 PCM_IN)`；21 秒 1051 buffers / 1050 帧，`Audio track stopped. Status:0`，mp4 12.4MB 落盘 |
| JPEG BLOB 流 | 通过 | Hantro `/dev/video14`（NV12M→JPEG）；录像中单击预览拍照，输出 1920×1088 / 342KB，`camera3_jpeg_blob` 正确，ffmpeg 解码无误 |
| 本地视频播放 | 通过 | 修复 cros-codecs 枚举后恢复；`video11 + media1` |
| 录像音画稳定性 | 通过 | 30 秒录制：无周期性静音、无削顶、帧率恢复正常 |

## 性能基线（预览打开，15fps 5MP ZSL + 1080p 预览）

| 进程 | CPU（单核 %） | PSS | RSS |
| --- | --- | --- | --- |
| camera HAL | 13.3 | 78 MB | 85 MB |
| cameraserver | 6.6 | 16 MB | 39 MB |
| rkaiq_3A_server | 3.3 | 33 MB | 36 MB |

- 首帧（CameraService connect → Start camera streaming）：743 ms
- 应用冷启动（`am start -W` TotalTime）：1186 ms
- 系统内存：约 2.4 GB / 7.8 GB 已用

## 待定

| 项 | 状态 | 说明 |
| --- | --- | --- |
| 1080p30 预览 | 延后 | OV5647 5MP 模式 15fps；见 design D14 |
| 录像音频 | 已修复 | HAL 原先把采集开到 card0(HDMI)；已用属性注入 primary card=1 + 采集口立体声修正，见 D15 |
| 1080p30 录像/预览 | 延后 | 5MP ZSL 15fps；1080p30 需 1080p 模式或非 ZSL 切换（D14） |
| JPEG BLOB | 延后 | API1 拍照/JPEG 流需要 Hantro 或 libjpeg（5.7） |
| 无 sensor 启动 | 通过 | 0 个相机、无 ADD、provider pid 稳定、rkaiq 静默等待；AOSP Camera2 自身对零相机越界崩溃（应用侧已知限制） |
| 硬件 H.264 编码 | 通过 | 修复组件枚举（`/dev/videoN` 上限 10→128）后 `allocate(c2.v4l2.avc.encoder)`；scrcpy 时 swcodec 由 120% 降至 ~16%（余量为 Opus 音频） |
| I2C1 共用（DSI 屏/触摸） | 通过 | 同时接屏与相机，预览/录像正常，无 I2C 超时 |
| 10 分钟录像稳定性 | 通过 | 长时录像无异常，音视频轨正常记录，硬件编码器接管 |
