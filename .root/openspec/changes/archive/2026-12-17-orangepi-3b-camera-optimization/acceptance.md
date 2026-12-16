# 验收记录

环境：Orange Pi 3B（RK3566），Android 17，`orangepi_3b-userdebug`。
镜像：2026-12-15 构建的 `boot.img`、`vendor_boot.img`、`vendor.img`。

## 烧录（主机端）

```bash
adb reboot bootloader
fastboot flash boot       out/target/product/orangepi_3b/boot.img
fastboot flash vendor_boot out/target/product/orangepi_3b/vendor_boot.img
fastboot flash vendor     out/target/product/orangepi_3b/vendor.img
fastboot reboot
```

## 验收检查项

### 1. 启动与 IOMMU 链路（P4）

设备端：

```bash
dmesg | grep -iE "rkisp|iommu|fault|ebusy"
media-ctl -p
```

通过标准：
- `dmesg` 不出现 `no iommu attached, using non-iommu buffers` / `iommu is disabled`；
- 不出现 `fault addr:` 页错误；
- `ov5647 -> rockchip-csi2-dphy1 -> rkisp` 链路 ENABLED。

### 2. 内核出流（P4，1080p30 / 5MP）

设备端：

```bash
v4l2-ctl -d /dev/video1 --set-fmt-video=width=1920,height=1080,pixelformat=NV12 \
    --stream-mmap=3 --stream-count=300
v4l2-ctl -d /dev/video1 --set-fmt-video=width=2592,height=1944,pixelformat=NV12 \
    --stream-mmap=3 --stream-count=30 --stream-to=/tmp/5mp.nv12
```

通过标准：
- 1080p 平均 ≥29fps，无超时/缺帧；
- 5MP 无错误，`/tmp/5mp.nv12` 大小符合多帧 NV12，且第 2 帧起非全零；
- 反复执行上述两条（切换尺寸）后 `dmesg` 仍无 `fault addr`。

### 3. 回退路径（P4）

临时将 dts 的 `rkisp_mmu` 关闭、移除 `rkisp` 的 `iommus` 后重编内核并启动：

设备端：
```bash
dmesg | grep -i "no iommu attached"
v4l2-ctl -d /dev/video1 --set-fmt-video=width=1920,height=1080,pixelformat=NV12 \
    --stream-mmap=3 --stream-count=60
```

通过标准：日志出现 `no iommu attached, using non-iommu buffers` 且 1080p 正常出流。

### 4. 1080p-only 30fps 与默认帧率（P1/P2）

设备端（打开 AOSP Camera2 预览/录像时观察日志）：

```bash
logcat -c
logcat -s 6xyun-camera-device:* 6xyun-camera-session:* 6xyun-camera-rkisp:* 6xyun-camera-rga:*
```

通过标准：
- 5MP ZSL 会话：`tpl=... capture=2592x1944 fps=15`，预览约 15fps；
- 录像/1080p-only 会话：`capture=1920x1080 fps=30`，实测帧率 ≥29fps。

### 5. RGA DMABUF 直读（P3）

在 5MP ZSL 预览下观察日志与画面：

通过标准：
- 日志出现 `RgaConverter::configure: ... output=dmabuf`；
- 不出现 `RGA scale failed` / `no dmabuf fd` 等回退日志；
- 预览画面与改动前一致（完整 FOV，无错行/花屏）；
- `cameraserver`/HAL CPU 占用较改动前下降（记录实测值）。

### 6. CMA 与内存（P6）

设备端：
```bash
cat /proc/meminfo | grep -i cma
dmesg | grep -i cma
```
记录 IOMMU 启用后 CMA 使用变化；`BoardConfig.mk` 注释与现状一致。
`cma=` 是否下调待 P4/P5 实测后决定。

### 7. 回归（集成）

- 预览 / 5MP 拍照 / 录像 / 3A 收敛不回归；
- 连续 open/close 20 次不崩溃、无相机永久占用；
- 本地视频播放（rkvdec）不回归。

## 结果汇总

| 项 | 状态 | 实测记录 |
| --- | --- | --- |
| P4 IOMMU 启动/出流/无 page fault | 通过 | devlink `fdff1a00.iommu--fdff0000.rkisp`；attach domain type=3；`rockchip_iommu_enable` 成功。修复 v2 页表 `GFP_DMA32`（dt_dma `0x101aaf000` → `0x485000`）后无 `BUS_ERROR` / `Page fault`；5MP 与 1080p 反复切换无 IOMMU 报错 |
| P4 IOMMU 关闭回退 | 未验证 | 需临时关 `rkisp_mmu` 移除 `iommus` 重编内核 |
| P1/P2 1080p-only 30fps 与默认帧率 | 通过 | 5MP ZSL：`tpl=1 capture=2592x1944 fps=15`；录像：`capture=1920x1080`、`tpl=3 fps=30`。DPHY 在 5MP/1080p 下分别为 350/326；rkaiq 按模式固定 30/15fps 后，录像实测约 30fps |
| P3 RGA DMABUF 直读与 CPU 对比 | 通过（已记录优化后采样） | `RgaConverter::configure: ... output=dmabuf`；无 `RGA scale failed`/`no dmabuf fd` 回退日志；5MP→1080p 预览正常，无绿线。`top` 采样见下表（优化前基线未单独采集） |
| P5 A+B 零拷贝 | 通过 | A：ISP 直写编码 YUV 流（`reconfigure in place ... rga=on direct=2`）；B：RGA 从直写 dmabuf 写预览；`0013` 透传 CAPTURE `data_offset`；采集线程 3 深度预取后 1080p 约 30fps；拍照预览/文件、录像预览/文件均无绿线 |
| RGA 源格式高度（1088）与 CROP（1080） | 通过 | `RGA_DBG` 显示 OUT `data_offset=2088960 offsets=0/2088960/2088960`；RGA OUTPUT 格式高度改为 1088 后录像预览绿线消失 |
| 传感器模式切换（5MP↔1080p） | 通过 | `setSensorMode` 双向成功；切回 5MP 时 `setFormat: 2592x1944` 不再被 clamp；录像/拍照往复切换正常 |
| P6 CMA 收敛 | 已移除 cmdline `cma=512M`（回默认 16 MiB） | 相机 IOMMU 后不占 CMA；Hantro JPEG/解码 fallback 仍可能用 CMA，待 6.1 回归观察，必要时加回 `cma=64M/128M` |
| 集成回归 | 部分通过 | 预览/5MP 拍照/录像/3A/切换正常；open/close 20 次与长稳未单独复测 |
| P7 ZSL 默认预览 30fps | 不纳入 | 物理不可达，见 design D7 |

## CPU 采样（用户真机 `top`，优化后，4 核总 400%）

| 场景 | camera HAL | cameraserver | rkaiq_3A_server | 备注 |
| --- | --- | --- | --- | --- |
| 录像（1080p30） | 7.6% | 8.0% | 5.3% | 另 mediaserver 19%、media.swcodec 16%；经 Codec2 日志确认视频编码为硬件 `c2.v4l2.avc.encoder`（vendor c2 服务 pid 536），音频为软件 `c2.android.aac.encoder`（media.swcodec），mediaserver 为 CCodec/MediaRecorder 宿主 |
| 拍照预览（5MP ZSL→1080p，RGA 直写） | 7.6% | 6.3% | 4.0% | HAL/相机服务占用低 |
| 录像预览（ISP 直写编码流 + RGA 写预览） | 9.6% | 9.0% | 6.0% | 零拷贝数据路径下 HAL 仍为个位数占比 |

结论：A+B 零拷贝路径下 HAL 占用约 7.6%–9.6%、cameraserver 6.3%–9.0%；录像时另有 mediaserver + media.swcodec 约 35% 占用，经 `logcat` Codec2 日志确认属 `c2.android.aac.encoder` 音频编码与 CCodec/封装宿主，视频 H.264 由硬件 `c2.v4l2.avc.encoder` 承担，并非误选软件视频编码器。

## 已知问题 / 备注

- P5（A+B）：已交付，默认 `debug.6xyun.camera.isp_direct=true`。A 直写 framework dmabuf（需 0013 透传 CAPTURE `data_offset`），B 由 RGA 从直写 dmabuf 写预览/缩放输出；采集线程需预取 3 个 direct buffer 维持 30fps；RGA OUTPUT 格式高度需填源 buffer 真实高度（1088）并用 CROP 取 1080 行。
- 一次性观察到烧录后“整屏马赛克、随后恢复”，未复现，暂记为疑点，后续长稳回归时关注。
- 录像偶发失败（约 23:37–23:56 多次出现，表现为 `.pending-*.mp4`）：日志为编码器输入队列 `VIDIOC_QBUF failed`（`c2.v4l2.avc.encoder`），非相机 HAL 报错；随后不再复现。已在 `0009-v4l2-device-log-qbuf-failure-details.patch` 补充 errno 与各 plane 参数日志，若复现可直接定位。
- 早期切模式偶发 `MIPI error: packet` / “连接摄像头错误”：在补齐 sensor 模式切换、ISP pipeline 刷新与 rkaiq 按实际分辨率重新 prepare 后，本轮双向切换测试未再复现；仍建议后续做多次快速切换压测确认。
- `constructDefaultRequestSettings` 在 `configureStreams` 之前被调用时 `capture=0x0`；录像模板按模板给 30fps 无影响；纯 1080p-only 会话若在 configure 前请求 PREVIEW 模板会先给 15fps，可在后续用“configure 后框架重取模板/会话级能力”修正。

