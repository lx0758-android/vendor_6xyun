# 自研 camera HAL

规划见 OpenSpec `orangepi-3b-camera-isp-bringup` 的 design **D12 / D13**。

## 依赖的硬件节点

| 节点 | 名称 | 用途 |
| --- | --- | --- |
| `/dev/video1` | `rkisp_mainpath` | NV12 预览/拍照源（1080p30、2592×1944） |
| `/dev/video0` | `rockchip-rga` | 缩放/格式转换（V4L2 M2M，P2） |
| `/dev/video14` | `rockchip,rk3568-vepu-enc` | 硬件 JPEG（output `YM12`/`NM12`，capture `JPEG`，P3） |
| `/dev/video9` `/dev/video10` | `rkisp-statistics` / `rkisp-input-params` | rkaiq 3A 统计/参数（独立进程） |

## 当前状态（2026-12-13）

已上机验证：**provider/device/session V2 + 预览 + 5MP 拍照 + 录像视频轨**。

- 预览：AOSP ZSL 请求 `2592x1944 YUV + 1920x1080 IMPL`，按 5MP 采集、RGA 缩放到 1080p，约 15fps（D14）。
- 拍照：应用侧把 5MP YUV 软编码成 JPEG；`media_profiles` 必须 3 档 `ImageEncoding`。
- 录像：API1 请求 `1080p 预览 + 1080p YUV + 5MP BLOB` 三路；采集按 1080p，支持就地重配（不 stop/start V4L2）。
- 录像视频轨已验证（5 分钟 3321 帧/167MB）；音频轨受板载 mic capture PCM 问题阻塞。
- BLOB/JPEG：`/dev/video14`（Hantro M2M，NV12M → JPEG），写入 `camera3_jpeg_blob`；
  API1 下按 1080p 采集编码，Hantro 16 像素对齐后会补到 1088 高（补黑行）。
- 暂不支持：1080p30（D14）、离线会话、torch。

```text
hal/
├── Android.bp
├── android.hardware.camera.provider-service.6xyun.rc
├── android.hardware.camera.provider.6xyun.xml   # VINTF: ICameraProvider/internal/0, version 2
├── main.cpp
├── provider/   CameraProvider                   # 注册 internal/0，枚举 camera 0
├── device/     CameraDevice / CameraDeviceSession / StreamBufferCache
├── hw/         RkispCapture（V4L2）/ RkispCamera / RgaConverter / JpegEncoder
└── metadata/   MetadataUtils                    # camera_metadata 序列化
```

- 设备名：`device@1.1/internal/0`（AIDL 设备名 major 必须为 1）。
- 输出：`YCBCR_420_888` 或 `IMPLEMENTATION_DEFINED`（HAL 覆盖为 YCBCR_420_888），1920×1080 / 2592×1944。
- buffer：framework 分配，HAL 用 `libui` 的 `GraphicBufferMapper` 导入并 `lockYCbCr` 写入。
- 3A：rkaiq 独立运行，HAL 不链接 `librkaiq`，也不读写 stats/params 节点。
- RGA：`/dev/video0` V4L2 M2M，5MP→1080p；不可用时回退中心裁剪。
- 多流：最多 3 路（预览 + 录像 + JPEG），`overrideDataSpace` 只对 IMPL_DEFINED 覆盖。

## 关键约束

- HAL 直接消费 V4L2，不引入 MPP、`libhwjpeg`、用户态 `librga`、legacy HAL3。
- Camera3 metadata 只覆盖用到的子集，不追求完整 CTS。
- `ro.hardware.gralloc=minigbm`，gralloc0 模块与 AIDL mapper 均已存在。

## AOSP 侧声明

| 项 | 内容 |
| --- | --- |
| VINTF | `android.hardware.camera.provider` v2，`ICameraProvider/internal/0`（模块内 `vintf_fragments`） |
| 特性 | `/vendor/etc/permissions/android.hardware.camera.xml`，声明 `android.hardware.camera` 与 `android.hardware.camera.any`；不声明 autofocus / flash / front / full / raw |
| init | `vendor.camera-provider-6xyun`（模块内 `init_rc`） |
| SELinux | 二进制 `hal_camera_default_exec`，域 `hal_camera_default` |

## 构建与验证（由用户执行）

```bash
cd /home/liux/projects/android/android_17
source build/envsetup.sh
lunch <product>-userdebug
m android.hardware.camera.provider-service.6xyun -j$(nproc)
```

烧录后：

```bash
# 主机
adb push out/target/product/<product>/vendor/bin/hw/android.hardware.camera.provider-service.6xyun /vendor/bin/hw/
adb push out/target/product/<product>/vendor/etc/init/android.hardware.camera.provider-service.6xyun.rc /vendor/etc/init/
adb push out/target/product/<product>/vendor/etc/vintf/manifest.xml /vendor/etc/vintf/manifest.xml
adb shell sync

# 设备
stop vendor.camera-provider-6xyun
start vendor.camera-provider-6xyun
getprop | grep camera
dumpsys media.camera
```

预期：`dumpsys media.camera` 中 Camera 0 为 back facing，`provider` 一栏有 `internal/0`。

预览验证可打开 AOSP Camera2，或先用 `cmd media.camera` / 自定义测试 App 打开、配置 1920×1080、观察 logcat：

```bash
logcat -s 6xyun-camera-provider:* 6xyun-camera-device:* 6xyun-camera-session:* 6xyun-camera-rkisp:*
```

## 后续

- **P2**：RGA（`/dev/video0`）处理非 1080p/非 NV12 流。
- **P3**：Hantro JPEG（`/dev/video14`），`libjpeg` 软件回退。
- **P4**：AOSP 集成收尾（VINTF、sepolicy、ueventd）、Camera2 预览/5MP 拍照、20 次 open/close。
