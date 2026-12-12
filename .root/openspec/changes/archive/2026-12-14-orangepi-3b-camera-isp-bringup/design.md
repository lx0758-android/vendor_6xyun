# Design

## Context

见 `proposal.md - Why`。本设计只处理实现路径与关键取舍，能力边界以 `specs/kernel/camera-stack/spec.md` 和 `specs/device/camera-stack/spec.md` 为准。

当前可核实的约束：

- 板级 `CAM1` 为 30-pin、2-lane MIPI，走 I2C1，PDN 为 `GPIO2_C6`，与 DSI 屏/触摸共用 I2C1。
- 板级内核是 6.18.33 mixed build：bool 选项只能进 GKI，tristate 才能作为板级模块；GKI 有 KMI 符号白名单约束。
- 6.18 主线只有 `rkisp1` 的 V10/V12，不支持 RK3566 的 ISP V21；也没有 `rkcif`。
- Rockchip BSP 有完整的 `rkisp` V21、`phy-rockchip-csi2-dphy` 与 OV5647 驱动，且 rk356x 有现成 OV5647 IQ 文件。
- 可用的 Rockchip BSP 源码有两个：`orangepi-xunlong/linux-orangepi` 的 `orange-pi-6.1-rk35xx`，以及 `armbian/linux-rockchip` 的 `rk-6.12-rkr1.1`。后者是 6.12 内核，API 与 6.18 更接近，且带 Orange Pi 3B v1.1/v2.1 的相机 DTS，作为首选移植基线。
- Android 侧没有 camera provider/HAL；`cameraserver` 已存在。

## Goals / Non-Goals

**Goals:**

- 用硬件 ISP v2.1 打通 OV5647 的后置主摄链路，Camera2 可预览、录像、拍照。
- 把内核移植、DTS、HAL、rkaiq、IQ、sepolicy 的接口和回退点定清楚，避免边做边改能力边界。
- 保持系统在相机缺失或相机链路失败时仍能正常启动。

**Non-Goals:**

- 不实现 HDR、4K、双摄、1080p60、5MP30。
- 不实现 RAW Capture、可动对焦、闪光灯。
- 不引入软件 ISP 作为生产回退；软件 ISP 只作为内核移植失败时的独立评估项，不进入本变更。
- 不改动 AOSP 上游相机框架；全部通过 vendor 组件、产品配置与内核补丁完成。

## Decisions

### D1：采用 Rockchip BSP 的硬件 ISP 栈

选择 vendor `rkisp` V21 + `csi2-dphy` + `ov5647`，而不是“6.19 rkcif 裸采集 + 软件 ISP”。理由：

- 产品目标是 Camera2 预览/拍照，硬件 ISP 是唯一能同时满足帧率、功耗与画质的路径。
- Rockchip 6.1/6.12 栈已在 RK3566 上验证，rkaiq/isp21 IQ 与 Android camera HAL 是配套的。

源码基线优先取 `armbian/linux-rockchip` 的 `rk-6.12-rkr1.1`：它的 `rkisp` V21、`videobuf2-cma-sg`、`phy-rockchip-csi2-dphy`、`ov5647` 与 6.18 的 API 差距更小，并且自带 Orange Pi 3B v1.1/v2.1 的相机 DTS 与分 lane 配置。`orangepi-xunlong/linux-orangepi` 的 `orange-pi-6.1-rk35xx` 作为对照与回退基线。

已核对的两条源码事实：

- 6.12 vendor `rkisp` 的 Kconfig 仍有 `VIDEO_ROCKCHIP_ISP_VERSION_V21`（`depends on CPU_RK3568`），`capture_v21.c`、`isp_params_v21.c`、`isp_stats_v21.c` 齐备。
- 6.12 vendor 提供 `drivers/media/common/videobuf2/videobuf2-cma-sg.c` 与 `include/media/videobuf2-cma-sg.h`，对应 `VIDEOBUF2_CMA_SG`。
- 主线 `rkcif` 只能输出 RAW，软件 debayer 在低端 ARM 上性能不足；`rkisp2` 当前只覆盖 RK3588。

备选：回移 6.19 rkcif + libcamera softISP。保留为“内核移植不可行”时的独立评估项，不作为本变更的并行实现。

### D2：内核以板级模块为主，必要时提升到 GKI

优先把 `video_rkisp`、`phy-rockchip-csi2-dphy`、`ov5647` 作为板级模块构建，沿用 rkvdec/rkvenc 的移植模式：

- 模块方式改动小，便于快速迭代和回退。
- 若 ISP 依赖的 vb2/CMA 或 V4L2 符号不在 KMI 白名单，先把必要符号加入板级白名单；仍不可行时，再把 ISP 核心提升为 GKI 内建，并在 `gki_defconfig` 显式开启。

不在第一轮就改 GKI，避免把相机问题扩散到全系统。

### D3：DTS 放在共享板级 dtsi

已核对 `armbian/linux-rockchip` 的 `rk3566-orangepi-3b-v1.1.dts` 与 `rk3566-orangepi-3b-v2.1.dts`（提交 `9b8d2a3`）：两版的 `ov5647@36`、`csi2_dphy1`、`rkisp`、`rkisp_vir0` 节点除缩进外完全一致，均为 I2C1、PDN `GPIO2_C6`、`data-lanes = <1 2>`、25 MHz 外部时钟。因此相机节点放在 `rk3566-orangepi-3b.dtsi`，v1.1/v2.1 共用，不按版本拆分。

### D4：DPHY 先用 split mode 的 `csi2_dphy1`

板级 CAM1 走物理 lane0/lane1 与 CLK0，对应 vendor 参考的 split mode `csi2_dphy1`。因此第一选择是：

```text
ov5647 -> csi2_dphy1 -> rkisp_vir0
```

如果 6.18 上 split mode 的时钟/PHY 配置不兼容，再评估 full mode `csi2_dphy0` + 2-lane。full mode 只作为 bring-up 备选，不作为最终 DTS 的默认形态。

### D5：OV5647 使用 vendor sensor 驱动

使用 6.1 BSP 的 `ov5647.c`，而不是 6.18 主线的精简驱动。理由：

- vendor 驱动实现 `RKMODULE_GET_MODULE_INFO`，rkaiq/camera HAL 依赖它读取 module/lens/facing 信息。
- vendor 驱动的上电时序、PDN、时钟和模式表与 Rockchip ISP 栈配套。

主线驱动只作为寄存器/模式表对照，不直接替换 vendor 驱动。

### D6：Android 侧曾评估 Rockchip AIDL camera provider（已由 D12 修订）

选择 Rockchip `camera_aidl` + `camera_engine_rkaiq`，而不是 AOSP External Camera Provider：

- External Camera Provider 面向 UVC，无法消费 RAW + ISP 的 vendor 节点。
- Rockchip AIDL provider 与 Android 17 的 AIDL 相机方向一致，且已有 rk356x 配置参考。
- rkaiq 负责 3A 与 IQ，camera HAL 负责 Camera3 流与 metadata。

### D7：IQ 以 rk356x 的 OV5647 基线起步

Orange Pi 3B 的 CAM1 在 vendor DTS 里把模组声明为 `LMM248` / `YXC-M804A2`（`rockchip,camera-module-name` / `lens-name`）。Orange Pi 自己的 BSP 随镜像安装的 IQ 文件是 `ov5647_rpi-camera-v1_default.json`，Radxa 对应 `ov5647_rpi-camera-v1p3_default.json` / `ov5647_OKDO-5MP_default.json`。

落地方式：保留 DTS 的真实模组名，把 `ov5647_rpi-camera-v1_default.json` 以 `ov5647_LMM248_YXC-M804A2.json` 安装到 `/vendor/etc/camera/rkisp2/`，使 rkaiq 按 `{sensor}_{module}_{lens}.json` 命中。若实物模组不是 Orange Pi 官方件，再按实际丝印改名，不改 DTS 的语义。

### D8：能力边界按数据手册冻结

- ISP 最大 4096×2304，但本产品只用 OV5647 的 2592×1944。
- RK3566 标注为 ISP21 Lite / No HDR，规格不声明 HDR。
- OV5647 固定焦距，规格不声明 AF 马达与闪光灯。
- 720p60 不进入基线，先保证 1080p30 与 5MP15。

### D9：失败时系统可无相机启动

相机 provider/HAL 以独立服务运行；sensor 缺失、ISP probe 失败或 IQ 缺失时：

- 内核不 oops/panic；
- Android 相机服务仍启动，只是没有 camera 0；
- 系统其余功能不受影响。

回退方式：产品包层面移除 camera provider/HAL 与 IQ；内核层面回退相机补丁与 DTS。由于 DTS 在 boot 镜像内，内核回退需要重新构建/刷写 boot，不能只靠运行期开关。

### D10：首轮 ISP 使用 CMA 直连，暂不启用 IOMMU

6.18 主线的 `rockchip,rk3568-iommu` 与 vendor `rkisp` 组合下，MI 拿到的 IOVA 没有完成翻译，表现为 `STREAMON` 正常、帧率正常，但采集 buffer 始终是 `0`。同时 `rkisp_mmu@fdff1a00` 落在 `rkisp@fdff0000` 的 64K 窗口内，会触发 `-EBUSY` 并退回 `ioremap`。

首轮处理：去掉 `rkisp` 的 `iommus`、关闭 `rkisp_mmu`，让驱动走 `is_dma_contig = true`，采集 buffer 使用 512 MB CMA，MI 直接拿物理地址。已验证 1080p 30 fps 出流、帧内有真实图像。IOMMU 作为后续独立优化项，不在相机功能闭环前继续扩大改动面。

### D11：首帧是 dummy buffer

`rkisp` 的第一帧写入内部 dummy buffer，实际用户 buffer 从第二帧开始。抓单帧时可能拿到全 0 或平场，验收时至少抓 2 帧，或直接从第 2 帧开始判断。

### D12：ISP/3A 用闭源 rkaiq，HAL 自研并优先使用硬件

图像调试（3A/IQ）不是本项目专长，且各 SoC 厂家普遍以“闭源算法 + 调优工具”交付，因此 ISP 链路继续使用 Rockchip `rkaiq`：3A（AE/AWB/AF）用其二进制，IQ 用 Rockchip 的 JSON。这部分不再追求开源，接受厂家方案。

Camera HAL 不使用 Rockchip `camera_aidl`，原因有三：

1. 它只是 AIDL 适配层，底层通过 `hw_get_module("camera")` 加载 legacy HAL3 `camera.<board>.so`，自身不做取流；
2. 项目没有这个 legacy HAL3 module，补齐它还要引入 `librga`、`libhwjpeg`（乃至 `libmpp`）等闭源用户态库；
3. 与“HAL 自己写、硬件优先”的目标相反。

改为自研最小 AIDL provider/device：

- 直接消费 rkisp 的 V4L2 节点（预览 NV12）；
- 缩放/格式转换走 RGA 的 V4L2 M2M；
- JPEG 走 RK3566 独立 Hantro 编码器的 V4L2 节点（`rockchip,rk3568-vepu`），libjpeg 软件编码作为回退；
- 不引入 MPP、libhwjpeg、用户态 librga，避免额外闭源与重依赖；
- 目标形态为最小可用：1080p30 预览 + 2592×1944 JPEG，固定焦距，不做 RAW/多摄/HDR；
- 取舍：Camera3 metadata 只覆盖用到的子集，不追求完整 CTS。

### D13：camera HAL 自研的接口与硬件通路

- AIDL 版本：`android.hardware.camera.provider` V2、`android.hardware.camera.device` V2、`android.hardware.camera.common` V1，与 AOSP 17 兼容（cameraserver 支持 V1–V4；设备名 `device@1.1/internal/0`，AIDL 设备名 major 必须为 1）。
- 源码位置：`vendor/6xyun/source/hardware/camera/hal/`，自研实现，无外部 HAL 依赖；目录为 `provider/`、`device/`、`hw/`、`metadata/`。
- 进程与 SELinux：`android.hardware.camera.provider-service.6xyun` 以 `internal/0` 注册，沿用 AOSP 的 `hal_camera_default` 域，仅补 `hal_client_domain(..., hal_graphics_allocator)` 以便使用 mapper。
- 能力声明：安装 `android.hardware.camera.xml` 到 `/vendor/etc/permissions`，声明 `android.hardware.camera` / `android.hardware.camera.any`；不声明 autofocus、flash、front、full、raw，避免应用误判。
- buffer 路径：framework 分配 gralloc buffer，HAL 用 `libui` 的 `GraphicBufferMapper::{importBufferNoValidate, lockYCbCr, unlock}` 写入，不依赖 minigbm 私有 handle 结构。
- 预览：`/dev/video1`（rkisp_mainpath）NV12；P1 实测 AOSP Camera2 走 **ZSL 组合**：`2592x1944 YCBCR_420_888`（picture）+ `1920x1080 IMPLEMENTATION_DEFINED`（preview）。
- 采集策略：sensor 模式决定上限——OV5647 `2592x1944` 为 15fps（datasheet 与驱动时序一致：`pixel_rate/(hts*vts) = 87.5M/(2844*1968) ≈ 15.6fps`），`1920x1080` 为 30fps 且是 sensor 内部裁剪。P1 按最大输出（5MP）出流；5MP 流直接写 YUV，1080p 预览用 RGA（`/dev/video0`）做 `2592x1458 -> 1920x1080` 缩放（先垂直居中裁成 16:9），实测 `rga=on`；RGA 不可用时退回中心裁剪。因此 ZSL 场景预览为 15fps；1080p30 需要独立的 1080p 模式或非 ZSL 模式切换。
- JPEG：AOSP Camera2 的 ZSL 路径在应用侧把 5MP YUV 软编码为 JPEG，不依赖 HAL JPEG 流；Hantro `/dev/video14` 保留给需要 HAL JPEG 的应用（P3）。
- 实测：预览与 2592×1944 拍照已通过；`media_profiles_V1_0.xml` 必须提供 3 档 `ImageEncoding`（CameraProfile 硬性要求），否则应用在软编码 JPEG 时崩溃。
- 3A：rkaiq 独立运行，经 `/dev/video9`（stats）与 `/dev/video10`（params）；HAL 不链接 `librkaiq`，也不直接读写这两个节点。
- 分期：P1 provider/device/session + rkisp 单流预览（已完成代码）；P2 RGA；P3 JPEG；P4 特性与 AOSP 集成。
- 取舍：Camera3 metadata 只覆盖用到的子集（LIMITED、无 RAW/HDR/闪光灯/可动对焦），不追求完整 CTS；P1 不声明 `INFO_SUPPORTED_BUFFER_MANAGEMENT_VERSION`，由 framework 管 buffer。

### D14：5MP ZSL 与 30fps 预览的取舍

AOSP Camera2 的 ZSL 路径会在同一个 session 里请求 `2592x1944 YCBCR_420_888`（拍照）与 `1920x1080 IMPLEMENTATION_DEFINED`（预览）。OV5647 的 5MP 模式上限是 15fps（见 datasheet 与驱动时序），因此两者无法同时满足 1080p30。

选择：**保留 5MP ZSL 与 2592×1944 拍照**，接受预览约 15fps；预览通过 RGA 做 `2592x1458 -> 1920x1080` 缩放，保持完整 FOV。1080p30 需要 1080p sensor 模式或非 ZSL 拍照时切模式，列为后续优化，不在当前基线内声明。

### D15：API1 录像、JPEG 流与音频

- AOSP Camera2 的录像模块走 **API1**：`startPreview` 会同时配置 `1920x1080 IMPL`（预览）与 `2592x1944 BLOB`（拍照/JPEG）；开始录像时再增加 `1920x1080 YCBCR`（编码流），共 3 路。
- `HalStream.overrideDataSpace` 只允许对 `IMPLEMENTATION_DEFINED` 覆盖；显式 YUV/JPEG 流必须保持 framework 请求值。
- 采集尺寸只由 **非 BLOB** 流决定。API1 的 5MP JPEG + 1080p 预览 + 30fps 请求会让 sensor/DPHY 选到不匹配的模式，内核刷 `rkisp-vir0: MIPI error`；因此 API1 会话按 1080p 采集。JPEG 流由 Hantro 编码器（`/dev/video14`）实现：
  NV12M 输入、JPEG 输出，按采集帧的实际尺寸编码（API1 下为 1080p），Hantro 的
  16 像素对齐会把 1080 补到 1088（多出的行填黑），JPEG 末尾写 `camera3_jpeg_blob`。
- 录像开始时若采集尺寸不变，HAL **不重启 V4L2**，只更新目标流列表；否则 rkaiq 会重新初始化，而 HAL 已 STREAMON，ISP 只出一帧就停住。
- 音频：MediaRecorder 视频轨已验证（3321 帧 / 167MB），音频轨 0 样本导致 `stop` 失败。
  内核侧采集 PCM 正常（`/dev/snd/pcmC1D0c`）；`rockchip,trcm-sync-tx-only` 的含义是
  “TX BCLK/LRCK 同时供 RX”，不是关闭采集，不能删除。真正根因在 AIDL ALSA HAL：
  内建麦克风的端口地址被 `XsdcConversion.cpp` 改写成 `"bottom"`，`StreamPrimary`
  解析失败后回落到硬编码的 `card0/device0`，而本板 card0 是 HDMI（只有 playback），
  采集 `proxy_open` 失败、`read` 返回 `-38`。处理：primary card/device 改为
  `ro.vendor.audio.primary.card|device` 注入（AOSP 补丁，默认 0/0）；策略采集口改为
  `AUDIO_CHANNEL_IN_STEREO`（I2S TDM 采集 DAI `channels_min=2`，单声道必然 `-EINVAL`）。
  实测：`proxy_open(card:1 device:0 PCM_IN)`，21 秒录像 1051 buffers / 1050 帧，
  `Audio track stopped. Status:0`，mp4 正常落盘。
- `media_profiles_V1_0.xml` 必须提供 3 档 `ImageEncoding`（CameraProfile 校验），否则应用在软编码 JPEG 时崩溃。

### D16：与上游交互的三处补丁

本轮暴露的问题都不在相机 HAL 内部，而是“相机 + 音频 + Codec2”共享内核资源后的交互
问题，统一以补丁形式管理（`vendor/6xyun/source/patches/aosp/`）：

- **AIDL ALSA HAL primary 卡号**（`hardware/interfaces/.../0001`）：内建麦克风地址被
  `XsdcConversion.cpp` 改写为 `"bottom"` 后回落到硬编码的 `card0/device0`；本板 card0
  是 HDMI。改为 `ro.vendor.audio.primary.card|device` 注入，默认 0/0。
- **primary 流时序模拟**（`hardware/interfaces/.../0002`）：模拟器用的“落后补零”会在
  真实硬件上周期性插入 70ms 数字静音；但整段去掉又会导致采集线程空转、录像掉到 3fps。
  保留睡眠节拍，只把补零改成默认关闭（`ro.vendor.audio.primary.skip_on_behind`）。
- **cros-codecs 解码器枚举**（`system/cros-codecs/0014`）：只检查 OUTPUT_MPLANE 会把
  rkisp 的 rawrd 节点误当解码器；改为同时要求 CAPTURE_MPLANE。

结论：相机 ISP 节点、音频采集与视频解码共享 V4L2/media 命名空间，**枚举类代码必须同时
验证双向队列**；AOSP HAL 中与板级声卡编号相关的硬编码必须可注入。

### D17：硬件编码器的可见性与选择

两个叠加问题导致录像/投屏长期使用软件编码（`media.swcodec` 120% CPU、1080p 仅 ~12fps）：

- `external/v4l2_codec2` 的 `getDeviceInfosForType()` 只扫描 `/dev/video0..9`，而本板
  rkvdec=video11、rkvenc=video12、Hantro=video13/14，编码器设备列表为空，
  `queryEncodingCapabilities()` 返回空 profile，组件以 “No supported profiles” 被丢弃。
  补丁 `0008` 把上限放宽到 128。
- `media_codecs_c2.xml` 的编码器条目缺 `rank`；MediaCodecList 按 rank 升序排序，
  软件编码器默认 0x200，同分时稳定排序把软编排前。补丁在产品 XML 里给编码器
  加 `rank="1"`。

结论：**Codec2 组件“装了”不等于“被选中”**。排查顺序应为：组件是否进列表
（`Codec2InfoBuilder: could not create interface` / `No supported profiles`）→ rank →
能力过滤。相机（rkisp 节点）与多媒体（rkvdec/rkvenc/Hantro）会让 `/dev/videoN`
编号膨胀，任何写死小上限的枚举都必须放宽。

## Risks / Trade-offs

- [6.1 → 6.18 的 V4L2/media API 差异大] → 先做“能编译 + 能 probe + 能抓一帧”的 spike，按编译错误逐项收敛；不在第一轮追求全部功能。
- [GKI KMI 符号不足] → 先加板级符号白名单；仍不足再把 ISP 核心提升为 GKI 内建，并记录对 GKI 的影响。
- [`VIDEOBUF2_CMA_SG` 是 vendor 私有实现] → 随 ISP 驱动一起回移，不假设能用 `VIDEOBUF2_DMA_CONTIG` 替换。
- [split mode DPHY 在 6.18 上未验证] → 先用 vendor 6.1 DTS 的 split mode；失败时用 full mode 2-lane 做硬件 bring-up，最终再回到 split mode 或明确记录限制。
- [OV5647 IQ 与模组不匹配] → 先用 `rpi-camera-v1p3` 基线；偏绿/偏色时按模组重命名或调整 IQ，不把“能出图”当成“画质达标”。
- [Android 14 HAL 迁到 17 的接口差异] → 先以 AIDL provider 为最小闭环，逐步补齐 Camera3 metadata/stream 配置；不修改 AOSP 相机框架。
- [I2C1 与 DSI 屏/触摸共用] → 相机与屏同时使用时验证地址、总线上拉与负载；出现 I2C 超时先隔离屏/触摸。
- [相机与显示/编码同时运行争用带宽] → 1080p30 预览 + 录像 + 显示的组合纳入稳定性验收；不达标时降低预览分辨率或帧率，并记录限制。

## Migration Plan

1. **K1 spike**：内核补丁可编译、可加载，sensor 可 probe，media 拓扑正确，`v4l2-ctl` 能抓一帧。
2. **K2 出流**：1080p30 NV12 长稳，5MP15 单帧正确。
3. **A1 HAL 闭环**：camera provider 注册 camera 0，Camera2 可预览。
4. **A2 拍照与 3A**：5MP JPEG、AE/AWB 收敛、IQ 匹配。
5. **V1 验收**：按两份 spec 的场景逐项验证；失败项回到对应层修正，不通过降低规格来“通过”。

回滚：移除产品包与 IQ、回退内核相机补丁与 DTS，重新构建 boot/vendor；系统回到无相机状态，不影响开机。

## 后续工作交接（HAL / AOSP）

HAL 阶段路线已在 D12 冻结：ISP/3A 继续用闭源 rkaiq，camera HAL 自研并优先走硬件。

已完成：
- rkaiq 3A：`rkaiq_3A_server` 构建、启动、IQ 加载均已验证；1080p 下 AE 约 1 秒收敛，AWB 稳定在中性（`U≈129、V≈127`）。
- camera_aidl：provider 曾在设备上启动并被 cameraserver 接纳（AIDL V2, internal/0），但缺 legacy HAL3 `camera.<board>.so`，枚举 0 设备；按 D12 不再采用，源码保留作参考，不参与构建。

后续顺序：
1. 确认/启用硬件 JPEG：Hantro `rk3568-vepu` 的 V4L2 节点（`/dev/video*`），必要时在 fragment 显式启用 `CONFIG_VIDEO_HANTRO` / `CONFIG_VIDEO_HANTRO_ROCKCHIP`。
2. 自研 AIDL HAL：provider → device → session 骨架，先单流 1080p NV12 预览。
3. 接硬件：RGA（V4L2 M2M）做缩放/格式转换，Hantro JPEG（V4L2）做拍照，libjpeg 软件回退。
4. AOSP 集成：VINTF、init rc、sepolicy、ueventd、camera3 特性。
5. Camera2 验收：预览、5MP 拍照、open/close 20 次。

## Open Questions

- ~~v1.1 与 v2.1 的 CAM1 布线是否完全一致~~：已核对，一致，DTS 放共享 dtsi（见 D3）。
- ~~OV5647 模组的 module/lens 名称~~：vendor DTS 为 `LMM248` / `YXC-M804A2`，IQ 以 `ov5647_rpi-camera-v1_default.json` 为基线按该名字安装（见 D7）；实物丝印在 5.2 复核。
- 1080p30 长稳时 rkaiq/HAL 的实际 CPU 占用与首帧延迟，验收时记录，不提前写死阈值。
