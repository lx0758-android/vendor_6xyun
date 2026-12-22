# device/lineage-integration Specification

## Purpose

定义 OrangePi-3B 在 LineageOS 24.0 构建体系中的仓库接入、产品配置、预编译内核、Recovery 兼容、补丁管理与硬件能力保持契约，确保设备可在 LineageOS 上构建并获得与既有 Android 17 适配同等的运行能力。

## Requirements

### Requirement: 仓库与补丁接入

工作区 MUST 通过本地 manifest 同时挂载 `vendor/6xyun` 与 `system/cros-codecs`，并在同步后自动建立 `kernel-6.18`、`u-boot` 根目录软链接且幂等重放上游补丁。

#### Scenario: 同步后设备树就绪

- **WHEN** 开发者在 LineageOS 工作区执行 `repo sync` 并触发 post-sync 钩子
- **THEN** `vendor/6xyun` 与 `system/cros-codecs` 已检出，根目录存在指向内核与 U-Boot 的软链接，补丁已按序号应用

#### Scenario: 重复同步保持幂等

- **WHEN** 已应用补丁的工作区再次执行 `repo sync` 与 post-sync 钩子
- **THEN** 不会重复应用补丁或报告冲突，上游仓库可通过干净检出加补丁完整复现

#### Scenario: 外部内核或引导目录缺失

- **WHEN** 工作区上级不存在 `kernel_android-17-6.18` 或 `bootloader/u-boot` 目录
- **THEN** 钩子跳过对应软链接并打印提示，不中断其他软链接与补丁处理

### Requirement: LineageOS 产品目标可用

构建系统 MUST 提供 LineageOS 命名方式的产品目标并包含 eng/userdebug/user 变体，产品 MUST 继承 LineageOS 24.0 公共产品配置，同时保留 OrangePi-3B 产品身份与出厂中文、时区默认值。

#### Scenario: 选择 LineageOS 产品变体

- **WHEN** 开发者执行 `lunch lineage_orangepi_3b cp2a <variant>`（或等价三段式 `lunch lineage_orangepi_3b-cp2a-<variant>`）选择产品变体
- **THEN** 构建系统识别产品目标、设备代号与变体，不出现未定义产品错误

#### Scenario: 继承 LineageOS 公共产品配置

- **WHEN** 解析产品配置
- **THEN** 已引入 LineageOS 24.0 面向无蜂窝平板/WiFi-only 设备的公共产品包与属性，且产品属性保持 OrangePi-3B 的品牌、型号、制造商与设备代号

#### Scenario: 出厂默认区域保持

- **WHEN** 首次开机且用户未设置语言与时区
- **THEN** 默认语言与地区为简体中文（中国），默认时区为 `Asia/Shanghai`

### Requirement: 预编译内核与引导产物接入

设备 MUST 使用 LineageOS 构建系统认可的方式接入内核发布目录中的预编译内核镜像、模块与 DTB/DTBO，MUST NOT 在 Android 构建过程中从内核源码树重新编译内核，并保持既有引导产物形态。

#### Scenario: 无内核源码树构建

- **WHEN** 在工作区中不存在可构建的内核源码树但内核发布目录完整
- **THEN** 构建按预编译内核流程完成 boot 与 vendor_boot 镜像，不报缺少内核镜像名或内核配置

#### Scenario: 引导产物形态不变

- **WHEN** 检查生成的 boot、vendor_boot 与 dtbo 镜像
- **THEN** 头部版本、内核命令行、引导配置、模块加载清单、板级设备树与既有 `device/boot-artifacts` 规格一致

#### Scenario: 内核发布产物缺失

- **WHEN** 内核发布目录缺少内核镜像或必需模块
- **THEN** 构建失败并明确指出缺失项，不静默产出无有效内核的镜像

### Requirement: Lineage Recovery 兼容

使用 LineageOS recovery 分支构建的恢复环境 MUST 能在 800x480 面板上显示并操作全部恢复菜单；恢复资源 MUST 仍只打包进 `vendor_boot`，MUST NOT 生成独立 recovery 镜像或划分恢复分区。

#### Scenario: 恢复界面完整可用

- **WHEN** 设备进入 recovery 模式
- **THEN** 标题不溢出，菜单项可通过按键或触控滚动到达并执行，界面不崩溃

#### Scenario: 无独立恢复镜像

- **WHEN** 构建完成并检查产物与分区表
- **THEN** 不存在独立 recovery 镜像，分区表中没有恢复分区，`vendor_boot` 内包含恢复可执行文件与恢复环境所需文件

#### Scenario: fastbootd 可用

- **WHEN** 设备进入 recovery 并触发 fastbootd
- **THEN** 主机可枚举设备并刷写动态分区逻辑分区

### Requirement: 上游补丁在 LineageOS fork 上有效

所有不可避免修改上游的适配 MUST 以补丁形式存于设备补丁目录，并 MUST 能在对应 LineageOS 仓库的干净基线上按序应用，覆盖显示合成、图形分配、音频、硬件编码与软件解码等能力，不得直接依赖上游仓库未提交修改。

#### Scenario: 补丁全量应用成功

- **WHEN** 在干净 LineageOS 仓库上按序号应用全部 AOSP 补丁
- **THEN** 所有补丁应用成功，工作区与设备适配验证状态一致，补丁可幂等重放

#### Scenario: 硬件编码能力保持

- **WHEN** 使用硬件编码器进行 RGBA 输入、H.264 与 HEVC 编码验证
- **THEN** 编码格式支持、控制项与输出码流行为与既有 Android 17 适配等价

#### Scenario: 软件解码能力保持

- **WHEN** 使用 `cros-codecs` 进行 H.264、H.265 等 stateless 解码验证
- **THEN** 解码能力与直出行为与既有 Android 17 适配等价

### Requirement: 既有设备硬件能力保持

LineageOS 构建产物 MUST 保持既有 `device/*`、`kernel/*`、`bootloader/*` 规格所要求的显示、触控、音频、WiFi/蓝牙、相机、视频编解码、GPU、电源、健康、TEE、USB、以太网、加密与启动能力，不因构建平台迁移而退化。

#### Scenario: 系统正常启动

- **WHEN** 设备冷启动 LineageOS 构建产物
- **THEN** 设备正常进入系统界面，显示、触控、音频与各核心系统服务工作正常

#### Scenario: 硬件能力回归通过

- **WHEN** 按既有设备规格对 WiFi/蓝牙、相机、视频编解码、GPU、TEE、USB、以太网与数据加密执行回归
- **THEN** 各项能力达到既有规格要求，不出现平台迁移导致的功能缺失

#### Scenario: 动态分区容量满足

- **WHEN** 构建包含 LineageOS 公共产品包的镜像
- **THEN** system、vendor 与 product 镜像总和不超过动态分区组容量，超限时构建明确失败或通过配置调整满足约束

### Requirement: 多媒体能力验证

LineageOS 产物 MUST 在设备侧完成相机、硬件编码与硬件解码的端到端验证，确认平台迁移后 Camera2/CameraX 与 Codec2 AIDL 链路保持可用，而不只是相关服务进程能够启动。

#### Scenario: 相机与 Codec2 服务注册

- **WHEN** 系统启动完成
- **THEN** camera provider、rkaiq 3A server 与 Codec2 服务均在运行，Service Manager 中存在 `ICameraProvider/internal/0`、`IComponentStore/default`
- **AND** 应用可枚举到后置主摄 camera 0，`getprop init.svc.*` 均为 `running`

#### Scenario: CameraX 应用打开预览与拍照

- **WHEN** 使用 LineageOS Aperture（CameraX）打开相机并绑定预览与拍照用例
- **THEN** 预览成功启动且应用不崩溃，能够拍摄并保存可解码的 5MP JPEG
- **AND** HAL 为 CameraX 提供不超过显示预览尺寸上限的缩放输出，不因 `maxResolution` 过滤导致无可用输出尺寸
- **AND** AOSP Camera2 路径的前后摄配置与预览行为仍然可用

#### Scenario: 硬件编码链路验证

- **WHEN** 使用屏幕录制或相机录像执行 H.264/HEVC 编码
- **THEN** `MediaCodec` 实际选择 `c2.v4l2.avc.encoder` 或 `c2.v4l2.hevc.encoder`，日志、CPU 占用与产物确认未回退软件编码
- **AND** RGBA 输入、AFBC 输入与 1080p/4K 规格行为保持既有 Android 17 适配水平

#### Scenario: 硬件解码链路验证

- **WHEN** 使用播放器或 `cros-codecs` 测试工具播放 H.264/HEVC 素材
- **THEN** `MediaCodec` 实际选择 `c2.rkvdec.avc.decoder` 或 `c2.rkvdec.hevc.decoder`，确认未回退软件解码
- **AND** 1080p、4K/Main10 与直出/帧缓冲压缩行为符合既有 `device/video-decoder` 与 `device/framebuffer-compression` 规格

#### Scenario: 多媒体失败边界与回退

- **WHEN** 某个硬件编解码组件或相机调用失败
- **THEN** 日志给出明确错误信息，软件编解码器仍可枚举并完成回退，相机 provider 不崩溃且可重新打开
### Requirement: 多媒体基准测试约定

LineageOS 产物 MUST 通过可复现的命令型多媒体基准测试验收；测试用例 MUST 覆盖 `device/camera-stack`、`kernel/camera-stack`、`device/video-encoder`、`kernel/video-encoder`、`device/video-decoder`、`kernel/video-decoder` 与 `device/framebuffer-compression` 中定义的相机、硬件编码、硬件解码与 AFBC/直出能力。验收判定 MUST 以设备侧命令输出为主要证据，画面与主观实际效果为辅助证据；只有画面正常而缺少组件选择、帧率、能力声明或布局输出证据的用例 MUST NOT 判定为通过。

#### Scenario: 命令证据优先判定

- **WHEN** 执行任一 TC 用例
- **THEN** 记录实际执行的命令、关键输出行与判定值，关键结论必须来自命令证据（组件名、帧率、`profile` 统计、缓冲格式、合成类型、文件属性、探针输出）
- **AND** 画面、流畅度、声音等实际效果只作为辅助证据；命令输出与画面观察冲突时，以命令输出定位原因并将该用例记为失败或阻塞

#### Scenario: 测试环境与素材基线

- **WHEN** 开始一轮多媒体基准测试
- **THEN** 记录构建标识与变体（`getprop ro.build.type`、`getprop ro.product.device`）、设备节点枚举（`ls /dev/video* /dev/media* /dev/dma_heap/*`、`for f in /sys/class/video4linux/video*/name; do echo "$f: $(cat $f)"; done`）、服务状态（`getprop init.svc.vendor.camera-provider-6xyun`、`getprop init.svc.vendor.rkaiq-3a-server`、`getprop init.svc.vendor.media.c2-6xyun`、`service list | grep -E 'ICameraProvider|IComponentStore'`）
- **AND** 记录测试素材规格、时长与校验和（`sha256sum`），素材至少覆盖 H.264 1080p30、H.264 4K30、HEVC 1080p30、HEVC 4K30、HEVC Main10 1080p30 与 HEVC Main10 4K30，并保留一份软件解码/逐帧对照基线；素材统一放到 `/sdcard/bench/` 或 `/data/local/tmp/bench/`
- **AND** 记录每条用例的前置环境与调试属性原值，执行后恢复（`debug.rkvdec.c2.profile`、`debug.rkvdec.c2.afbc`、`debug.rkvdec.c2.direct`、`debug.rkvdec.c2.rga`、`debug.minigbm.afbc.client_target`、`debug.rkvdec.c2.afbc_ui_linear`、`debug.6xyun.camera.isp_direct`）

#### Scenario: 测试工具与调试开关可用

- **WHEN** 使用 eng/userdebug 调试构建执行基准测试
- **THEN** 设备侧 `command -v` 能解析到 `v4l2-ctl_static`、`media-ctl_static`、`v4l2-compliance_static`、`ccdec_vendor`（或 `ccdec`）、`screenrecord`、`dumpsys`、`logcat`、`am`、`monkey`、`input`，`/vendor/bin/` 下存在 `afbc_scanout_test`、`afbc_yuv_decode_scanout_test`、`afbc_encode_test`、`afbc_transcode_test`、`afbc_rgb_encode_test`、`nv15_scanout_test`
- **AND** 主机侧可用 `ffprobe`/`ffmpeg` 或等价工具解码校验产物；使用 `v4l2-ctl`/`media-ctl` 等价名称时以 `command -v` 实际解析结果为准

#### Scenario: 基准结果记录与判定

- **WHEN** 汇总一轮多媒体基准结果
- **THEN** 每条 TC 用例记录用例编号、来源规格、前置条件、执行命令、关键输出、实测指标、辅助效果观察、通过/失败/阻塞结论与备注
- **AND** 未达到来源规格阈值或缺少命令证据的用例 MUST 判定为未通过，不得以“能播放/能出图”替代帧率、组件选择、能力清单或布局断言

### Requirement: 多媒体基准测试用例矩阵

基准测试 MUST 执行下列以 TC 编号的测试用例；每条用例 MUST 包含可在设备端或主机端直接执行的命令、明确的判定条件和必要的辅助观察。

#### Scenario: TC-ENV-01 服务与节点基线

- **WHEN** 系统启动完成且 `getprop sys.boot_completed` 为 `1`
- **THEN** 执行以下命令并保存输出：

```bash
getprop ro.build.type
getprop ro.product.device
getprop init.svc.vendor.camera-provider-6xyun
getprop init.svc.vendor.rkaiq-3a-server
getprop init.svc.vendor.media.c2-6xyun
service list | grep -E 'ICameraProvider|IComponentStore'
ls /dev/video* /dev/media* /dev/dma_heap/
for f in /sys/class/video4linux/video*/name; do echo "$f: $(cat $f)"; done
```

- **AND** 判定：三个 init 服务均为 `running`；`service list` 包含 `ICameraProvider/internal/0` 与 `IComponentStore/default`；设备节点存在；能识别 ISP、RGA、rkvdec、rkvenc/Hantro JPEG 节点名称
- **AND** 辅助确认：无服务反复重启

#### Scenario: TC-ENV-02 素材与工具检查

- **WHEN** 开始执行多媒体用例前
- **THEN** 准备并校验素材，例如主机端生成 `testsrc2` 素材后推送：

```bash
# 主机端示例（已有等价素材时只需校验 sha256）
ffmpeg -f lavfi -i testsrc2=size=1920x1080:rate=30:duration=20 -c:v libx264 -pix_fmt yuv420p h264_1080p30.mp4
ffmpeg -f lavfi -i testsrc2=size=3840x2160:rate=30:duration=20 -c:v libx264 -pix_fmt yuv420p h264_4k30.mp4
ffmpeg -f lavfi -i testsrc2=size=1920x1080:rate=30:duration=20 -c:v libx265 -pix_fmt yuv420p hevc_1080p30.mp4
ffmpeg -f lavfi -i testsrc2=size=3840x2160:rate=30:duration=20 -c:v libx265 -pix_fmt yuv420p hevc_4k30.mp4
ffmpeg -f lavfi -i testsrc2=size=1920x1080:rate=30:duration=20 -c:v libx265 -pix_fmt yuv420p10le -profile:v main10 hevc_main10_1080p30.mp4
ffmpeg -f lavfi -i testsrc2=size=3840x2160:rate=30:duration=20 -c:v libx265 -pix_fmt yuv420p10le -profile:v main10 hevc_main10_4k30.mp4
adb push h264_1080p30.mp4 h264_4k30.mp4 hevc_1080p30.mp4 hevc_4k30.mp4 hevc_main10_1080p30.mp4 hevc_main10_4k30.mp4 /data/local/tmp/bench/
```

- **AND** 设备端执行：

```bash
sha256sum /data/local/tmp/bench/*.mp4
command -v v4l2-ctl_static media-ctl_static ccdec_vendor screenrecord am monkey input
ls /vendor/bin/ | grep -E 'afbc_|nv15_'
```

- **AND** 判定：六类素材齐全且校验和写入记录；工具均可用；若某工具缺失记为阻塞并说明

#### Scenario: TC-CAM-01 相机枚举、拓扑与日志基线

- **WHEN** 执行相机枚举与内核链路检查
- **THEN** 执行以下命令：

```bash
dumpsys media.camera | grep -E 'Number of camera devices|Camera [0-9]|Facing|Device [0-9]' | head -60
media-ctl -p | grep -E 'ov5647|rockchip-csi2-dphy|rkisp|ENABLED' | head -80
dmesg | grep -iE 'ov5647|rkisp|rkisp_mmu|iommu|fault addr|MIPI error' | tail -60
logcat -d | grep -iE '6xyun-camera|rkaiq|avc denied|permission denied|IQ' | tail -100
```

- **AND** 判定：`dumpsys media.camera` 仅显示 1 个相机设备、camera 0 facing 为 `BACK`；`media-ctl -p` 拓扑包含 `ov5647`、`rockchip-csi2-dphy`、`rkisp` 且链路为 `ENABLED`；`dmesg`/`logcat` 无 ov5647 探测失败、IQ 缺失、provider 失败、`avc denied` 或 `permission denied`
- **AND** 辅助确认：相机应用打开后可见完整 FOV 预览

#### Scenario: TC-CAM-02 内核 V4L2 1080p30 与 5MP 出流

- **WHEN** 使用 `media-ctl -p` 确认的 ISP capture 节点（示例 `/dev/video1`）抓帧，且必须显式设置 OV5647 sensor 子设备格式（直接 `v4l2-ctl` 只改 ISP 输出、不会切换 sensor 模式，sensor 若停在 5MP@15 模式则 1080p 仅约 15fps）
- **THEN** 执行以下命令并记录帧率、文件大小与切换日志（调试版实际命令名带 `_static` 后缀）：

```bash
mkdir -p /data/local/tmp/bench
media-ctl -d /dev/media0 --set-v4l2 '"m00_b_ov5647 1-0036":0[fmt:SBGGR10_1X10/1920x1080]'
v4l2-ctl -d /dev/video1 --set-fmt-video=width=1920,height=1080,pixelformat=NV12 --stream-mmap=3 --stream-count=300
media-ctl -d /dev/media0 --set-v4l2 '"m00_b_ov5647 1-0036":0[fmt:SBGGR10_1X10/2592x1944]'
v4l2-ctl -d /dev/video1 --set-fmt-video=width=2592,height=1944,pixelformat=NV12 --stream-mmap=3 --stream-count=30 --stream-to=/data/local/tmp/bench/5mp.nv12
ls -l /data/local/tmp/bench/5mp.nv12
od -An -tx1 -N64 -j 7558656 /data/local/tmp/bench/5mp.nv12
for i in 1 2 3; do
  media-ctl -d /dev/media0 --set-v4l2 '"m00_b_ov5647 1-0036":0[fmt:SBGGR10_1X10/1920x1080]'
  v4l2-ctl -d /dev/video1 --set-fmt-video=width=1920,height=1080,pixelformat=NV12 --stream-mmap=3 --stream-count=30
  media-ctl -d /dev/media0 --set-v4l2 '"m00_b_ov5647 1-0036":0[fmt:SBGGR10_1X10/2592x1944]'
  v4l2-ctl -d /dev/video1 --set-fmt-video=width=2592,height=1944,pixelformat=NV12 --stream-mmap=3 --stream-count=10
done
dmesg | grep -iE 'fault addr|iommu|MIPI error|timeout' | tail -40
```

- **AND** 判定：`media-ctl_static -p` 显示 sensor 子设备格式已切换到 1080p，`dmesg` 出现 `ov5647_set_pad_fmt res wxh:1920x1080`；1080p 300 帧稳定窗口平均帧率 ≥29fps 且无超时；5MP 文件大小 ≥ `2 × 2592 × 1944 × 3 / 2`（第 2 帧补齐）、`od` 抽样非全 `00`；反复切换后无 `fault addr`、IOMMU 页错误、MIPI error 或 vb2 卡死
- **AND** 辅助确认：将 5MP NV12 转成图像后无半帧、错行、花屏

#### Scenario: TC-CAM-03 HAL 会话帧率与 RGA 路径

- **WHEN** 分别运行 5MP ZSL 会话与仅 1080p/录像会话，并采集相机 HAL 日志
- **THEN** 每次开始前执行 `logcat -c`，操作结束后执行：

```bash
logcat -d -s 6xyun-camera-device:* 6xyun-camera-session:* 6xyun-camera-rkisp:* 6xyun-camera-rga:* | tail -300
```

- **AND** 判定：5MP ZSL 日志出现 `capture=2592x1944` 与 `fps=15`（5MP 模式上限约 15fps），且无 `RGA scale failed`、`no dmabuf fd` 等 RGA 回退日志；仅 1080p/录像日志出现 `capture=1920x1080` 与 `fps=30`，实测 ≥29fps
- **AND** 判定：会话日志同时确认流配置尺寸（`request id=... WxH`）与采集尺寸匹配
- **AND** 辅助确认：预览完整 FOV、无花屏/错行，3A 在场景亮度/色温变化后 2 秒内收敛

#### Scenario: TC-CAM-04 Aperture CameraX 预览与 5MP JPEG 拍照

- **WHEN** 启动 `org.lineageos.aperture` 打开预览并执行一次拍照
- **THEN** 执行以下命令检查 CameraX 小预览尺寸、无输出尺寸错误与拍照产物：

```bash
logcat -c
monkey -p org.lineageos.aperture -c android.intent.category.LAUNCHER 1
# 在应用内等待预览出现并拍照后：
logcat -d | grep -E '6xyun-camera|CXCP|SupportedOutputSizesCollector|CameraUseCase|CameraController|No available output size' | tail -200
ls -lt /sdcard/DCIM/Camera/ | head -10
```

- **AND** 判定：`logcat` 无 `No available output size is found for PreviewConfig` 与 CameraX 崩溃；HAL 日志显示 CameraX 选择了不超过显示上限的预览输出（`640x480` 或 `640x360` 之一）并成功启动；`/sdcard/DCIM/Camera/` 生成新 JPEG 文件，将其拉取到主机后用 `ffprobe`/`identify` 判定为可解码的 `2592x1944` JPEG
- **AND** 辅助确认：预览与拍照画面无绿线、偏色、花屏，拍照后预览恢复

#### Scenario: TC-CAM-05 相机连续开关与异常退出恢复

- **WHEN** 连续 20 次打开/关闭相机，并强制停止使用相机的应用后重新打开
- **THEN** 执行以下命令：

```bash
for i in $(seq 1 20); do
  monkey -p org.lineageos.aperture -c android.intent.category.LAUNCHER 1 >/dev/null 2>&1
  sleep 2
  am force-stop org.lineageos.aperture
  sleep 1
done
dumpsys media.camera | grep -E 'Number of camera devices|Camera 0' | head
logcat -d | grep -iE '6xyun-camera|CameraService|camera.*(died|crash)|avc denied' | tail -120
```

- **AND** 判定：`dumpsys media.camera` 仍显示 camera 0 且可重新打开；日志无 camera provider 崩溃、相机永久占用或 `avc denied`
- **AND** 辅助确认：第 20 次重新打开后预览与拍照仍正常

#### Scenario: TC-ENC-01 编码器枚举与能力清单

- **WHEN** 查询编码器组件与能力声明
- **THEN** 执行以下命令：

```bash
dumpsys media.player | grep -E 'Encoder|Decoder|c2\.(v4l2|rkvdec|android)' | head -120
dumpsys media.codec | grep -E 'c2\.(v4l2|rkvdec|android)' | head -60
cat /vendor/etc/media_codecs_c2.xml
v4l2-ctl -d /dev/video12 --list-formats-out
v4l2-ctl -d /dev/video12 --list-formats
```

- **AND** 判定：编码器列表包含 `c2.v4l2.avc.encoder` 与 `c2.v4l2.hevc.encoder`；HEVC 仅声明 `PROFILE_HEVC_MAIN`、level ≤ `5.2`、无 10bit 与 Main Still Picture；`4096x2304` 对应的 `blocks-per-second` 为 H.264 `1105920`、HEVC `69120`（按实测可持续 30fps 声明）；`v4l2-ctl` 在 venc 节点 `--list-formats-out`（OUTPUT 队列）含 `AR24`（ABGR32）/`NV12`/`NM12`（NV12M）/AFBC 格式，`--list-formats`（CAPTURE 队列）含 `H.264`/`HEVC`；软件编码器仍存在（注明：v4l2-ctl 没有 `--list-formats-in` 选项）
- **AND** 判定：设备节点按 TC-ENV-01 的 `/sys/class/video4linux/video*/name` 确认；示例 `/dev/video12` 为 rkvenc 节点，其他设备以 `/sys/class/video4linux/video*/name` 的 `rkvenc` 实际编号为准

#### Scenario: TC-ENC-02 H.264/HEVC 1080p 与 4K 组件选择及帧率

- **WHEN** 使用 `screenrecord` 显式选择硬件组件执行 1080p 与 4K 编码，且录制全程屏幕保持动态刷新；MUST NOT 在静态界面测量帧率（静态屏下 `screenrecord` 输出 VFR 短片，仅录制变化帧），也 MUST NOT 以“录屏同时播放视频”的并发负载作为 4K 编码能力上限（并发播放会与 4K 录屏分享 GPU 合成与内存带宽，降至约 17–18fps，只作为资源竞争降级记录）
- **THEN** 先播放动态素材（如 `test-main10-1080p60-30s.mp4` 全屏播放）令画面持续变化，再执行以下命令并记录组件选择、产物与资源占用：

```bash
mkdir -p /sdcard/bench
logcat -c
# 保持动态界面（不播放视频）期间执行以下录制
screenrecord --verbose --codec-name c2.v4l2.avc.encoder --size 1920x1080 --bit-rate 8000000 --time-limit 10 /sdcard/bench/enc_avc_1080p.mp4
screenrecord --verbose --codec-name c2.v4l2.hevc.encoder --size 1920x1080 --bit-rate 8000000 --time-limit 10 /sdcard/bench/enc_hevc_1080p.mp4
screenrecord --verbose --codec-name c2.v4l2.avc.encoder --size 3840x2160 --bit-rate 40000000 --time-limit 10 /sdcard/bench/enc_avc_4k.mp4
screenrecord --verbose --codec-name c2.v4l2.hevc.encoder --size 3840x2160 --bit-rate 40000000 --time-limit 10 /sdcard/bench/enc_hevc_4k.mp4
logcat -d | grep -E 'CCodec.*(Created component|c2\.)|c2\.v4l2\.(avc|hevc)\.encoder|c2\.android\.(avc|hevc)' | tail -120
ls -l /sdcard/bench/enc_*.mp4
dumpsys cpuinfo | grep -E 'media|codec|screenrecord'
```

- **AND** 判定：四个产物均非空；`logcat` 显示实际选中 `c2.v4l2.avc.encoder`/`c2.v4l2.hevc.encoder`，不出现视频 `c2.android.*` 编码器（`c2.android.aac.encoder` 音频软编允许）；主机 `ffprobe` 确认编码格式、分辨率（1920×1080 或 3840×2160）、`duration` 接近 10s 与 `avg_frame_rate`（用 `nb_frames / duration` 核对）
- **AND** 判定：1080p 动态录制 `avg_frame_rate` 达到声明帧率（≥30fps 或清单声明值）；4K 不并发播放视频时按清单声明的 30fps 判定（实测 HEVC 20s 约 29.8fps、10s 约 30.4fps，H.264 10s 约 29.95fps），记录实测帧率与硬件单帧耗时；并发播放视频时约 17–18fps 记作共享资源降级说明，不据此降低 4K 声明；静态屏录制结果 MUST 视为无效并重测
- **AND** 辅助确认：画面完整、颜色正确；vendor codec2 服务 CPU 占比明显低于同规格软件编码对照

#### Scenario: TC-ENC-03 RGBA、线性与 AFBC 编码输入路径

- **WHEN** 分别以录屏 RGBA、线性 NV12 与解码 AFBC 输入执行编码、转码
- **THEN** 执行以下命令（素材按实际文件名替换；注意 `EncodeComponent` 的 `Input frame format` 为 ALOGV，在 `-DNDEBUG` 构建中会被编译剔除，此时以 `RkvdecC2Decoder` 的 INFO 日志、`V4L2EncodeInterface` 日志、无错误日志及输出码流校验为准）：

```bash
# 1) 默认 AFBC 输出 -> 硬件编码零拷贝转码
logcat -c
/vendor/bin/afbc_transcode_test /sdcard/bench/enc_hevc_1080p_dyn.mp4 /sdcard/bench/transcode_afbc_out.h265 h265
logcat -d -s RkvdecC2Decoder:I V4L2EncodeInterface:D EncodeComponent:V V4L2Encoder:V | tail -120
ls -l /sdcard/bench/transcode_afbc_out.h265

# 2) 线性 NV12 对照（关闭解码 AFBC 输出，仍为硬件解码/编码；测完恢复）
setprop debug.rkvdec.c2.afbc 0
logcat -c
/vendor/bin/afbc_transcode_test /sdcard/bench/enc_hevc_1080p_dyn.mp4 /sdcard/bench/transcode_linear_out.h265 h265
logcat -d -s RkvdecC2Decoder:I V4L2EncodeInterface:D EncodeComponent:V V4L2Encoder:V | tail -120
setprop debug.rkvdec.c2.afbc 1

# 3) RGBA 输入（录屏 Surface）
logcat -c
screenrecord --verbose --codec-name c2.v4l2.avc.encoder --size 1920x1080 --bit-rate 8000000 --time-limit 3 /sdcard/bench/rgba_check.mp4
logcat -d -s RkvdecC2Decoder:I V4L2EncodeInterface:D EncodeComponent:V V4L2Encoder:V | tail -120

# 可选低层探针（按需）
# /vendor/bin/afbc_rgb_encode_test h264 /sdcard/bench/rgb_out.h264 1920 1080
# /vendor/bin/afbc_encode_test h264 /data/local/tmp/bench/frame.annexb /sdcard/bench/afbc_out.h264
```

- **AND** 判定：AFBC 输入路径出现 `RkvdecC2Decoder: afbc direct frame ... fourcc=0x38305559`（或 `0x30315559`）与编码成功；输出码流可用主机 `ffprobe` 识别为 1920×1080 HEVC/H.264，帧数与输入一致且可完整解码
- **AND** 判定：RGBA 路径走硬件 CSC/ABGR32 零拷贝或明确记录回退原因，不出现 `FormatConverter` 失败、`Failed to set input format` 或 `AFBC input format change requested too late`；线性 NV12 对照转码成功且输出可解码
- **AND** 判定：4:2:2、10bit、RGB AFBC 等未验证输入回退线性路径并在日志给出原因；未出现 `rkvenc` 超时
- **AND** 辅助确认：转码/编码输出与源画面颜色一致，无花屏

#### Scenario: TC-DEC-01 解码器枚举与能力清单

- **WHEN** 查询解码器组件与内核对齐能力
- **THEN** 执行以下命令：

```bash
dumpsys media.player | grep -E 'Decoder|c2\.rkvdec|c2\.android\.(avc|hevc|vp9|av1)' | head -120
dumpsys media.codec | grep -E 'c2\.rkvdec' | head -60
cat /vendor/etc/media_codecs_c2.xml
v4l2-ctl -d /dev/video11 --list-formats-out
v4l2-ctl -d /dev/video11 --set-fmt-video-out=pixelformat=S265
v4l2-ctl -d /dev/video11 --list-formats
```

- **AND** 判定：列表包含 `c2.rkvdec.avc.decoder`、`c2.rkvdec.hevc.decoder`、`c2.rkvdec.hevc.decoder.main10`；清单不得出现 VP9、AV1、secure 或未验证 10bit 规格；软件解码器仍存在
- **AND** 判定：`--list-formats-out` 返回 `S264`/`S265`；HEVC 配置后 `--list-formats` 返回 `NV12`/`NV15`，支持 AFBC 时同时出现 `YU08`/`YU10`；示例 `/dev/video11` 为 rkvdec 节点，其他设备以 `/sys/class/video4linux/video*/name` 的 `rkvdec` 实际编号为准

#### Scenario: TC-DEC-02 H.264/HEVC 1080p 与 4K 播放及 profile 指标

- **WHEN** 使用系统播放器打开 `/sdcard/bench/` 下 H.264/HEVC 1080p30 与 4K30 素材，开启 `debug.rkvdec.c2.profile=1` 并播放至少 60 秒
- **THEN** 执行以下命令并保存 `logcat`：

```bash
setprop debug.rkvdec.c2.profile 1
logcat -c
am start -a android.intent.action.VIEW -t video/mp4 -d file:///sdcard/bench/hevc_1080p30.mp4
# 播放完成后：
logcat -d | grep -E 'c2\.rkvdec|profile direct|CCodec.*(Created component|c2\.)|rkvdec.*(error|fail|timeout)' > /data/local/tmp/bench/dec.log
grep -E 'profile direct|Created component|c2\.rkvdec' /data/local/tmp/bench/dec.log | tail -100
grep fdf80100.video-codec /proc/interrupts
```

- **AND** 判定：`logcat` 出现被选中的 `c2.rkvdec.avc.decoder`/`c2.rkvdec.hevc.decoder`（或 Main10 组件），无视频 `c2.android.*` 解码器选择记录；`profile direct` 每 60 帧输出一行且包含 `fps=`、`submit=`、`pump=`、`next=`、`wait=`、`latency=平均/最大`；直出路径该行不得出现 RGA 字段
- **AND** 判定：1080p30 与 4K 8bit 的 `fps` ≥30；播放期间无 CCodec/rkvdec 错误或服务重启；`/proc/interrupts` 中 `fdf80100.video-codec` 中断增量与解码帧数一致
- **AND** 辅助确认：画面无黑屏、花屏、错位、灰线或冻结，音画同步正常

#### Scenario: TC-DEC-03 HEVC Main10 1080p/4K 与回退边界

- **WHEN** 播放 `hevc_main10_1080p30.mp4` 与 `hevc_main10_4k30.mp4`，并分别运行默认路径与 `setprop debug.rkvdec.c2.rga 0` 强制 CPU 拷贝对照
- **THEN** 执行命令同 TC-DEC-02，并补充：

```bash
setprop debug.rkvdec.c2.rga 0
logcat -c
am start -a android.intent.action.VIEW -t video/mp4 -d file:///sdcard/bench/hevc_main10_4k30.mp4
logcat -d | grep -E 'profile direct|copy backend|RGA|CPU|NV15|Main10' | tail -120
setprop debug.rkvdec.c2.rga 1
```

- **AND** 判定：播放 Main10 时选中 `c2.rkvdec.hevc.decoder.main10`；1080p Main10 `fps` ≥30 且走 RGA2 硬件解包（日志有 RGA 路径）；4K Main10 平均约 30fps，记录 `latency` 最大值尖峰（约 45–50ms 或更大），不得判定为平滑实时但有降级说明
- **AND** 判定：`debug.rkvdec.c2.rga=0` 时走 CPU 路径且 4K 约 25–29fps，仍能完成播放；超出已验证范围或 HWC 不支持时不以黑屏结束
- **AND** 辅助确认：Main10 画面无发灰、花屏或错误色深

#### Scenario: TC-DEC-04 直出、AFBC 与线性/CPU 对照

- **WHEN** 对同一 HEVC/HEVC Main10 素材分别执行默认、`setprop debug.rkvdec.c2.afbc 0`、`setprop debug.rkvdec.c2.direct 0` 与 `setprop debug.rkvdec.c2.rga 0` 播放对照
- **THEN** 每次切换开关后重新启动播放并执行：

```bash
dumpsys SurfaceFlinger --hwclayers | head -80
cat /sys/kernel/debug/dri/0/vop2/summary | grep -E 'Cluster|AFBC|YU08|YU10|NV12|NV15'
logcat -d | grep -E 'profile direct|afbc|AFBC|RGA|NV12|NV15' | tail -120
grep fdf80100.video-codec /proc/interrupts
setprop debug.rkvdec.c2.afbc 1; setprop debug.rkvdec.c2.direct 1; setprop debug.rkvdec.c2.rga 1
```

- **AND** 判定：默认路径 `profile direct` 不含 RGA 字段；`vop2/summary` 中 Cluster 平面显示 `YU08`/`YU10` 且带 `[AFBC]`；`dumpsys SurfaceFlinger --hwclayers` 或 HWC 日志显示视频层为 `DEVICE`
- **AND** 判定：`afbc=0` 时输出为线性 `NV12`/`NV15`；`direct=0`/`rga=0` 时分别走回退路径且仍由 `fdf80100.video-codec` 硬件解码（中断计数随帧数增长），播放不中断
- **AND** 辅助确认：AFBC 与线性对照画面一致，顶部无灰线，UI 叠加无错位

#### Scenario: TC-DEC-05 编解码并发、长稳与挂起恢复

- **WHEN** 同时录制 1080p 硬件编码视频并播放 4K 素材，持续至少 10 分钟；期间执行一次熄屏/唤醒或系统挂起恢复
- **THEN** 执行或记录以下命令：

```bash
screenrecord --verbose --codec-name c2.v4l2.avc.encoder --size 1920x1080 --bit-rate 8000000 --time-limit 600 /sdcard/bench/concurrent.mp4 &
# 同时通过播放器打开并循环播放 4K 素材
logcat -d | grep -iE 'CCodec|rkvdec|v4l2|VIDIOC_QBUF failed|timeout|fatal|crash' | tail -150
dumpsys meminfo | grep -iE 'media|codec|camera'
dmesg | grep -iE 'oops|panic|fault addr|iommu' | tail -40
grep -E 'video-codec|rkvenc|vcodec' /proc/interrupts
input keyevent 26   # 熄屏/唤醒挂起恢复验证
```

- **AND** 判定：录制文件与播放均完成，`logcat` 无编解码超时、`VIDIOC_QBUF failed`、组件崩溃或服务重启；编码与解码硬件中断计数均持续增长；`dmesg` 无 oops/panic/IOMMU fault，`dumpsys meminfo` 中相关进程无持续增长
- **AND** 判定：挂起/恢复后解码会话按播放器预期恢复或给出明确失败日志，系统服务不崩溃
- **AND** 辅助确认：播放画面无冻结/花屏，录制内容完整

#### Scenario: TC-DEC-06 AFBC 探针与显示平面归属

- **WHEN** 在用户态执行 AFBC 准入矩阵与 VOP2 扫描/解码探针
- **THEN** 执行以下命令（需要独占 DRM 时按测试 README 临时停止并恢复显示服务）：

```bash
/vendor/bin/afbc_scanout_test --policy
stop surfaceflinger
stop vendor.hwcomposer-3
/vendor/bin/afbc_scanout_test
/vendor/bin/afbc_yuv_decode_scanout_test hevc /data/local/tmp/bench/hevc_1080p.annexb yu08
/vendor/bin/afbc_yuv_decode_scanout_test hevc /data/local/tmp/bench/hevc_main10_1080p.annexb yu10
cat /sys/kernel/debug/dri/0/vop2/summary | grep -E 'Cluster|AFBC|YU08|YU10'
start vendor.hwcomposer-3
start surfaceflinger
```

- **AND** 判定：`--policy` 全部通过（0x25/0x24 用途为 AFBC，0x224/linear/15px/2600px 回退线性）；探针输出 `RESULT ... pass` 且 `vop2/summary` 出现预期 `[AFBC]` / `YU08` / `YU10`；线性层不落 Cluster
- **AND** 判定：视频播放场景下 `Cluster0` 由视频 AFBC 层占用，UI 与视频叠加时合成类型与仲裁日志符合 `device/framebuffer-compression`；`screencap`/截图内容与屏幕一致
- **AND** 辅助确认：探针棋盘格与播放画面颜色、几何正确，无缺列/错位

#### Scenario: TC-FB-01 多媒体失败回退与恢复

- **WHEN** 停止硬件 Codec2 服务模拟组件不可用，并重启相机 provider 模拟相机服务故障
- **THEN** 执行以下命令并逐项记录：

```bash
stop vendor.media.c2-6xyun
dumpsys media.player | grep -E 'c2\.(android|v4l2|rkvdec)' | head -80
screenrecord --verbose --time-limit 5 /sdcard/bench/fallback_soft.mp4
logcat -d | grep -iE 'Codec2|CCodec|c2\.android|c2\.v4l2|error|fail' | tail -120
start vendor.media.c2-6xyun
stop vendor.camera-provider-6xyun
start vendor.camera-provider-6xyun
dumpsys media.camera | grep -E 'Number of camera devices|Camera 0' | head
logcat -d | grep -iE 'camera|6xyun-camera|avc denied|crash' | tail -120
```

- **AND** 判定：硬件组件不可用时软件编解码器仍可枚举，录屏/播放能回退软件编解码完成；日志给出明确错误信息；恢复服务后 `c2.v4l2.*` 与 `c2.rkvdec.*` 组件重新出现
- **AND** 判定：相机 provider 停止/恢复后不崩溃且 `dumpsys media.camera` 重新显示 camera 0；其它编解码与系统服务不受影响
- **AND** 辅助确认：回退后的录像/播放文件可正常播放，恢复后相机可重新预览
