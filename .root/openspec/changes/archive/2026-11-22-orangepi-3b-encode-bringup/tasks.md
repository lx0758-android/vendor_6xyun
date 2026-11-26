# Tasks

## 1. 硬件与驱动来源确认

- [x] 1.1 确认 RK3566 存在 RKVENC/VEPU540：核对 TRM、`ACLK_RKVENC`/`HCLK_RKVENC`/`CLK_RKVENC_CORE` 与 `RK3568_PD_RKVENC`，必要时在板级 dts 打开节点后观察探测日志
- [x] 1.2 抓取并固定 RKVENC v1 补丁序列（binding、驱动、OPP、调频），记录来源、日期与版本，跳过 RV1126 专用补丁
- [x] 1.3 检查补丁与 6.18.33 的冲突点：`v4l2_m2m`、`rockchip-iommu`、clk/reset API、`dma_buf` 接口，逐项记录处理方式

## 2. 内核驱动回移

- [x] 2.1 新增 `Documentation/devicetree/bindings/media/rockchip,rv1126-rkvenc.yaml`（`rockchip,rk3568-rkvenc` 与 `rockchip,rv1126-rkvenc`），并合入 183-05 的 operating-points 扩展
- [x] 2.2 新增 `drivers/media/platform/rockchip/rkvenc/` 驱动，保持 stateful M2M：NV12/NV12M/ABGR32 → H.264/HEVC，支持 `BITRATE`、`BITRATE_MODE`、`GOP_SIZE`、`FORCE_KEY_FRAME` 与编码器停止命令
- [x] 2.3 回移 OPP 与频率调节，确认编码器可在空闲与负载间变频
- [x] 2.4 接入 `Kconfig`/`Makefile`，模块名为 `rockchip-rkvenc`
- [x] 2.5 编译验证（由用户执行）：板级内核构建通过，无新增编译告警；若 modpost 报未解析符号，按结果向 `gki/aarch64/symbols/6xyun` 增补并重建 GKI

## 3. 设备树

- [x] 3.1 在 `rk356x-base.dtsi` 增加 `rkvenc: video-codec@fdf40000`，三路时钟 `axi`/`ahb`/`core`、三路复位、`RK3568_PD_RKVENC`、`iommus = <&rkvenc_mmu>`
- [x] 3.2 增加 `rkvenc_mmu: iommu@fdf40f00`，覆盖双 bank，使用主线 `rockchip,rk3568-iommu`
- [x] 3.3 板级 dts 打开 `rkvenc` 与 `rkvenc_mmu`，默认在 SoC dtsi 中保持 `disabled`
- [x] 3.4 核对 `assigned-clocks`/`assigned-clock-rates` 与 RK3566 的时钟树一致，避免影响其他外设

## 4. 内核配置与模块交付

- [x] 4.1 `orangepi3b_gki.fragment` 增加 `CONFIG_VIDEO_ROCKCHIP_RKVENC=m`
- [x] 4.2 `common/BUILD.bazel` 的 `_ORANGEPI3B_MODULE_OUTS` 登记 `rockchip-rkvenc.ko`
- [x] 4.3 确认 `rockchip-rkvenc.ko` 出现在内核 dist 与厂商启动镜像模块清单中
- [x] 4.4 确认未新增 uAPI 符号，KMI 白名单不需要变更

## 5. 无框架验证

- [x] 5.1 模块加载后存在 `/dev/video*`，`v4l2-ctl --list-formats-out` 返回 NV12/NV12M/ABGR32，`--list-formats-in` 返回 H.264
- [x] 5.2 编码单帧 I 帧，输出的 H.264 码流可被 `ffmpeg` 或系统解码器接受
- [x] 5.3 编码 I/P 序列，帧数、分辨率与时间戳正确，参考帧链无花屏
- [x] 5.4 设置码率、GOP 与强制关键帧，确认输出码流的关键帧间隔与码率随之变化
- [ ] 5.5 编码与硬件解码并发运行，两者均无超时或内核错误
- [ ] 5.6 人为触发一次编码错误或卸载模块，确认系统不 panic，`dmesg` 有明确错误，软件编码仍可用

## 6. Codec2 接入

- [x] 6.1 以 AOSP `frameworks/av/media/codec2/hal/services` 的 AIDL 模板为基线，实现 vendor 侧 AIDL `IComponentStore`
- [x] 6.2 复用 `external/v4l2_codec2` 的编码实现，注册组件 `c2.v4l2.avc.encoder`
- [x] 6.3 增加 vendor 库的 `Android.bp`，按产品需要提供 arm64（32 位按需）
- [x] 6.4 提供服务 rc、seccomp 策略与 VINTF 声明，服务名与 `android.hardware.media.c2` 一致
- [x] 6.5 新增 `media_codecs_c2.xml`，只声明驱动实际支持的 H.264 与 HEVC 规格
- [x] 6.6 补 sepolicy：`/dev/video*` 标签、`mediacodec` 域访问、`hal_media_codec2` 相关规则
- [x] 6.7 补 ueventd 规则，确保视频设备节点权限正确

## 7. 验收

- [x] 7.1 `dumpsys media.player` 的 Encoder 段能枚举到 `c2.v4l2.avc.encoder`
- [x] 7.2 `scrcpy --video-encoder=c2.v4l2.avc.encoder` 正常出画面，无花屏、无持续丢帧
- [x] 7.2.1 色彩正确性：纯白、纯红、纯蓝三张全屏画面分别录制，输出颜色与源一致
- [x] 7.3 与 `c2.android.avc.encoder` 对比：1080p 与 720p 下的 CPU 占用与帧率分别记录
- [x] 7.4 编码失败回退：禁用硬件编码器后，应用仍可使用软件编码完成投屏
- [x] 7.5 软件编解码器完整性：接入后音频、视频软件编解码器列表不缺失
- [x] 7.6 参数调整：分辨率、帧率、码率改变后输出符合预期

## 8. 整体验证

- [x] 8.1 `openspec validate orangepi-3b-encode-bringup --strict` 通过
- [ ] 8.2 验收记录：无框架验证（5.1–5.6）、Codec2 枚举（7.1）、scrcpy（7.2–7.3）分别记录
- [x] 8.3 记录回退矩阵：驱动不可用 → 软件编码；rkvenc 无法出流 → 另立变更转 MPP
- [ ] 8.4 变更通过后归档

## 9. 颜色稳定性

- [x] 9.1 解码码流确认 U/V 首行为 128、后续不随宏块行漂移
- [x] 9.2 H.264 寄存器镜像补齐 `reg023.sli_crs_en`（`local-02`）
- [x] 9.3 长会话投屏无偏色、无 IDR 包损坏

## 10. CPU 优化

- [x] 10.1 `top -H` 确认 `EncodeComponent` 线程是格式转换瓶颈
- [x] 10.2 驱动声明 `V4L2_PIX_FMT_ABGR32`，配置硬件 CSC（`local-03`）
- [x] 10.3 Codec2 请求 ARGB 输入，`FormatConverter` 不再创建
- [x] 10.4 默认分辨率下 HAL 编码线程 CPU 从接近 100% 降到接近 0

## 11. 上游清洁

- [x] 11.1 内核改动只落在板级提交与 `vendor/6xyun/source/patches/kernel/rkvenc-v1/` 补丁序列
- [x] 11.2 `external/v4l2_codec2` 的改动以本地补丁交付，上游不提交修改
- [x] 11.3 补丁保留为对照，板级适配改动合入单个提交；`README.md` 记录差异

## 12. HEVC 编码接入

- [x] 12.1 确认驱动已具备 `V4L2_PIX_FMT_HEVC`、HEVC 控制项与 VPS/SPS/PPS 生成，本变更不新增内核改动
- [x] 12.2 在 `V4L2ComponentCommon` 增加 `c2.v4l2.hevc.encoder`，并加入 `isValid`/`isEncoder`/`getCodec`；在 `V4L2ComponentStore` 同步注册
- [x] 12.3 `EncodeInterface` 增加 HEVC 分支：输出 `video/hevc`，profile 只上报 `PROFILE_HEVC_MAIN`，level 到 `LEVEL_HEVC_MAIN_5_2`，并实现对应的 profile/level setter
- [x] 12.4 `V4L2Encoder` 增加 `configureH265()`：profile/level/tier、QP 范围、去块滤波、`PREPEND_SPSPPS_TO_IDR=1`、`HEADER_MODE=JOINED_WITH_1ST_FRAME`
- [x] 12.5 新增 HEVC CSD 提取（VPS=32/SPS=33/PPS=34，带 4 字节起始码），并在 `V4L2EncodeComponent` 置位 `mExtractCSD`、在 `EncodeComponent` 按 profile 分派
- [x] 12.6 `media_codecs_c2.xml` 增加 `video/hevc` 条目（Main、1920x1080、`64x96` 下限、64x64 block），vendor `service.cpp` 注册 HEVC 编码器
- [x] 12.7 把上述上游改动并入 `vendor/6xyun/source/patches/aosp/external/v4l2_codec2/`，保持 `apply-patches.sh` 幂等
- [x] 12.8 验证：`dumpsys media.player` 的 Encoder 段枚举到 HEVC 编码器；软件解码器接受输出码流；scrcpy `--video-codec=h265` 颜色正确、长会话稳定、CPU 接近 H.264 路径
- [x] 12.9 验证回退：删除 HEVC 清单条目后，H.264 硬件编码与软件编解码器均不受影响

## Workflow follow-up

- 补丁来源、版本、与 6.18.33 的冲突处理写入 `~/temp/docs/` 的移植记录。
- RK3566 与 RK3568 在 RKVENC 上的差异（时钟、双 bank IOMMU、SRAM/RCB）单独记录。
- 若最终转 MPP，另立变更，不在本变更内混合两套栈。
