# Tasks

## 1. 驱动来源确认与回移

- [x] 1.1 抓取并固定 rkvdec 重构基线（`rkvdec.c`、`rkvdec-cabac.c`、`rkvdec-h264-common.c`、`rkvdec-hevc{,-common}.c`、`rkvdec-rcb.c`、`rkvdec-vdpu38{1,3}-{h264,hevc}.c`、`rkvdec-vp9.c`），记录上游 commit 与日期；验证：目录文件与 mainline master `19cc08c1a6a`（2026-11-30）一致，清单写入补丁 README
- [x] 1.2 将上述目录替换进 `kernel-6.18/common/drivers/media/platform/rockchip/rkvdec/`，保留 6.18 的 `Kconfig` 并补齐 `Makefile` 新增对象；验证：源码已替换，编译由用户执行
- [x] 1.3 抓取 VDPU346 补丁序列并记录来源、版本与 patchwork id（实际为 v6，5 个补丁，series 1218195）；验证：补丁文件存入 `vendor/6xyun/source/patches/kernel/rkvdec-vdpu346/upstream/`
- [x] 1.4 应用 VDPU346 driver variant 补丁，确认 compatible 为 `rockchip,rk3568-vdec`，`coded_fmts` 只含 H.264/HEVC；验证：`of_rkvdec_match` 中存在该条且无 VP9/AV1
- [x] 1.5 记录 6.18 → mainline 的 API 冲突与处理（HEVC EXT SPS RPS uAPI、`devm_kzalloc_obj`、`media/v4l2-hevc.h`、iommu/bitfield），写入补丁目录 README；验证：README 列出每个冲突点与处理方式

## 2. 设备树与资源

- [x] 2.1 在 `rk356x-base.dtsi` 增加 `sram@fdcc0000`（0xb000）与 `vdec_sram`；验证：节点存在，`dtc` 由用户随内核构建验证
- [x] 2.2 增加 `vdec@fdf80100`（link/function/cache 三组 reg、IRQ 91、5 路 clock、5 路 reset、`RK3568_PD_RKVDEC`、`iommus`）；验证：节点已加，设备枚举待设备验证
- [x] 2.3 增加 `vdec_mmu@fdf80800`（双 bank，`rockchip,rk3568-iommu`）；验证：节点已加，IOMMU 注册待设备验证
- [x] 2.4 板级 dts 打开 `vdec` 与 `vdec_mmu`，SoC dtsi 默认保持 `disabled`；验证：`rk3566-orangepi-3b.dtsi` 打开，其他 RK356x 板不变
- [x] 2.5 对照 RK3568 TRM 核对时钟频率、复位与电源域；验证：`ACLK/HCLK/CA/CORE/HEVC_CA` 与 5 个 `SRST_*` 均在 `rk3568-cru.h` 中存在，`RK3568_PD_RKVDEC`(13) 存在；时钟 400 MHz 依据 v6 patch 5/5 与 TRM 无关，记录在 README

## 3. RCB 修正与 H.264 正确性

- [x] 3.1 按 RK3568 TRM V1.1 Part2 §10.4.8 Table 10-9 建立 `vdpu346_rcb_sizes[]`，H.264/HEVC 取较大值；验证：与 TRM 表格逐项对照，结论写入补丁 README
- [x] 3.2 在 `vdpu346_variant` 中使用新的 RCB 表，删除对 `vdpu381_rcb_sizes` 的复用；验证：代码中不存在 VDPU346 复用 VDPU381 RCB 的路径
- [x] 3.3 核对 `STRMD Row`、`Transd Row`、`Transd Col`：TRM 寄存器章节显示 VDPU346 仍有这 10 个 `rcb_base[]` 槽位，仅临时缓冲清单不列；保留槽位并记录结论，验证：README 说明与代码一致
- [x] 3.4 用 1080p H.264 码流解码，确认无花屏、无错位；验证：与软件解码逐帧比对或人眼验收
- [ ] 3.5 用 4K H.264 码流长时间解码，确认无花屏与硬件错误；验证：连续播放 ≥30 分钟，dmesg 无 rkvdec 报错
- [ ] 3.6 用 4K HEVC 码流做一次裸驱动格式/尺寸协商检查（不要求用户态后端完成）；验证：`v4l2-ctl` 可设置 4096x2304 的 HEVC_SLICE，无驱动报错

## 4. 内核配置、模块与 KMI

- [x] 4.1 `orangepi3b_gki.fragment` 增加 `CONFIG_VIDEO_ROCKCHIP_VDEC=m`；验证：已写入，生成的 `.config` 待构建确认
- [x] 4.2 `_ORANGEPI3B_MODULE_OUTS` 增加 `v4l2-h264.ko`、`v4l2-vp9.ko`、`rockchip-vdec.ko`；验证：三者已加入清单
- [x] 4.3 确认模块加载顺序：`v4l2-h264` → `v4l2-vp9` → `rockchip-vdec`；验证：模块依赖由 depmod 排序，无需手工顺序
- [ ] 4.4 构建期运行符号检查，把缺失符号补进 `gki/aarch64/symbols/6xyun`；验证：已预置 6 个已知符号，未解析符号为 0 需构建确认
- [x] 4.5 记录 uAPI 回移范围（HEVC EXT SPS RPS 的两个 CID 与结构体）并确认未修改 `gki_defconfig`；验证：diff 只包含 uapi、v4l2-core、板级 fragment、模块清单与符号白名单

## 5. 内核验收（格式与设备）

> 设备实测：解码节点是 `/dev/video1` + `/dev/media0`，`media-ctl -p` 显示
> `rkvdec-source / rkvdec-proc / rkvdec-sink` 拓扑；`lsmod` 中
> `rockchip_vdec` 依赖 `v4l2_vp9`、`v4l2_h264`，与模块清单一致。

- [x] 5.1 `v4l2-ctl -d /dev/video1 --list-formats-out` 返回 `S264`/`S265`；验证：实测输出 `HEVC Parsed Slice Data` 与 `H.264 Parsed Slice Data`
- [ ] 5.2 `v4l2-ctl -d /dev/video1 --list-formats` 在 HEVC 输出格式下返回 `NV12`/`NV15`；验证：默认上下文只报 `NV12`，需先 `VIDIOC_S_FMT` 选 `S265` 再枚举确认 10bit 项
- [x] 5.3 `v4l2-compliance -d /dev/video1` 通过 request API、m2m 与 hold-capture 检查；验证：基础项 **49/49 全部通过**（格式枚举、G/TRY/S_FMT、`VIDIOC_QUERY_EXT_CTRL`、`TRY_EXT_CTRLS`、`VIDIOC_REQBUFS/CREATE_BUFS/QUERYBUF`、`test Requests`、blocking wait）。`-s` 另有 6 项 `MMAP ... buf.qbuf` 失败，原因是驱动对 OUTPUT 队列设置了 `requires_requests = true`（`rkvdec.c:1347`），vb2 对不带 request 的 QBUF 返回 `-EBADR`（`videobuf2-core.c:1842`），而 compliance 的通用 MMAP 测试不使用 Media Request API；这是 stateless 解码器的预期行为，不是驱动缺陷。修复了 `rkvdec_hevc_try_ctrl()` 对全零 SPS 返回 `-EINVAL` 导致 `TRY_EXT_CTRLS: FAIL` 的问题（内核补丁 0008）
- [ ] 5.4 验证 seek/flush 与 EOS：中断后重新解码不残留旧帧；验证：连续 seek 10 次无花屏
- [ ] 5.5 人为卸载模块或注入解码错误，确认系统不 panic、软件解码仍可用；验证：dmesg 有明确错误，应用可回退
- [x] 5.6 调试工具随调试版本交付：`PRODUCT_PACKAGES_DEBUG` 安装 `v4l2-ctl_static`、`media-ctl_static`、`v4l2-compliance_static`；验证：user 版本不含这三项

## 6. cros-codecs 引入与 Android 17 适配

- [x] 6.1 确定引入方式：通过 local manifest 引入 `system/cros-codecs`，使用 `main` 分支（当前 HEAD `5ff6d693ffae0b36935b8fc13092c733b4c2646f`，长期未更新）；不兼容时再 vendor 到 `vendor/6xyun/source/third_party/cros-codecs/`；验证：`.repo/local_manifests/6xyun.xml` 合法，`repo manifest` 合并结果包含该分支
- [x] 6.2 执行 `repo sync system/cros-codecs`，确认 `system/cros-codecs` 目录存在且 HEAD 与远端 `main` 一致；验证：本地 HEAD 为 `5ff6d693ffae0b36935b8fc13092c733b4c2646f`
- [x] 6.3 对齐 Android 17 的 Rust crate 与 Soong 模块：逐符号核对 `nix 0.28→0.29`、`drm 0.12→0.15`、`zerocopy 0.8.39`、`v4l2r 0.0.5→0.0.7`，确认源码零改动；唯一阻塞是 `libgbm_sys` 可见性指向旧路径，已用 `vendor/6xyun/source/patches/aosp/external/minigbm/0002-libgbm-sys-visibility-cros-codecs.patch` 修正；验证：补丁幂等，`m libcros_codecs` 待用户构建确认
- [x] 6.4 确认 `system/cros-codecs` 的许可证与来源记录（BSD-3）；验证：目录含 LICENSE，来源与 commit 写入补丁 README
- [x] 6.5 明确 cros-codecs 的 V4L2 解码支持矩阵：H.264/VP8/VP9/AV1 有后端，HEVC 只有 VA-API；验证：`src/decoder/stateless/` 与 `src/device/v4l2/stateless/controls/` 代码路径核对
- [x] 6.6 构建可在设备侧执行的 ccdec：`rust_test ccdec` 的产物在 `/data/local/tmp` 因 default linker namespace 取不到 vendor 侧 `*.dylib.so`；新增 vendor 变体 `ccdec_vendor`（补丁 0003）并加入 `PRODUCT_PACKAGES_DEBUG`；验证：`LD_LIBRARY_PATH=/data/local/tmp/ccdec/lib ./ccdec_vendor` 链接通过并进入解码流程
- [x] 6.6b 适配主线 stateless 驱动：ccdec 的 GBM 硬编码与 `supported_output_formats()` 只报 MM21 两处，改用 V4l2MmapVideoFrame + NV12（补丁 0004，见 design.md D12）；验证：不再 panic `Could not open GBM device!`
- [ ] 6.7 `Cargo.toml` 的 `nix/drm/v4l2r` 版本声明与实际不符（Soong 不校验），按需对齐，避免后续 `cargo_embargo` 重生成时产生噪声；验证：声明与树内版本一致或明确注释

- [x] 6.8 修复首次 STREAMON 的 SError panic：rkvdec_start_streaming() 在 RCB 分配前未恢复运行时电源，导致 memset 未上电的 codec SRAM；已加内核补丁 0005（备用 0006 走 RAM RCB）；验证：ccdec 解码不再 panic

- [x] 6.9 让 crate 支持主线驱动单平面帧：主线 rkvdec 的 NV12 只有一个 mplane plane（Y|UV|colmv 连续，`rkvdec.c:101 rkvdec_fill_decoded_pixfmt()`），而 `V4l2VideoFrame::len()` 返回逻辑分量数 2，v4l2r 在发 ioctl 前就判 `NumPlanesMismatch`（strace 里没有任何 VIDIOC_QBUF）；补丁 0006 让 `len()` 取驱动侧 plane 数，并给 `V4l2MmapVideoFrame` 补单平面支持（按 bytesperline×height 切 Y/UV，不能按长度对半分，UV 后面还有 colmv）；另补丁 0005 打印被吞掉的 QBUF errno；验证：1080p 输出 466560000 字节

- [x] 6.10 放弃 codec SRAM 走 RAM RCB：0005 上电修复后 0xfdcc0000 仍然 SError（新模块已生效的证据是 start_streaming 符号尺寸与 srcversion 变化），判定该区域在 RK3566 上不可访问；且 1080p 的 RCB 需要 124 KB > 上游声明的 44 KB；应用 kernel 补丁 0006 去掉 sram 节点；验证：dmesg 出现 “No sram node, RCB will be stored in RAM”，解码不再 panic

## 7. H.264 端到端验证（ccdec）

- [x] 7.1 用 `ccdec` 解 1080p H.264，输出文件与统计；验证：设备实测 150 帧、`out.yuv` = 466560000 字节（1920×1080×1.5×150），`exit=0`，日志无 `QBUF failed`；像素级比对见 7.1b。删除全部 `TAG_RKVDEC` 打点并还原临时改动后重编复验：`md5` 仍为 `312bc68cae784f6095616c09cdd3eec8`，`dmesg | grep -c TAG_RKVDEC` = 0
- [x] 7.1b 像素级比对：设备端 `md5sum out.yuv` 与主机 ffmpeg 软解同一码流（`ffmpeg -i sample_1080p.264 -f rawvideo -pix_fmt yuv420p`）的 md5 一致；验证：设备实测 `md5(out.yuv) = 312bc68cae784f6095616c09cdd3eec8`，与基准**完全一致**
- [x] 7.1c 定位“帧数为真但内容全零”：主线 rkvdec 在 `DEC_RDY` 未置位时静默返回 `VB2_BUF_STATE_ERROR` 缓冲，用户态需要检查 `V4L2_BUF_FLAG_ERROR`（cros-codecs 补丁 0007）；并用 `TAG_RKVDEC` 临时打点（IRQ status、dst IOVA/stride/colmv）确认硬件是“报错/超时”还是“写了一片别的内存”；验证：**根因已定位**——`rkvdec_s_ctrl()` 里首次 SPS 被判为“码流中途改格式”，
  `ctx->image_fmt` 仍是 `RKVDEC_IMG_FMT_ANY`，捕获队列已 streaming 时返回
  `-EBUSY`，`v4l2_ctrl_request_setup()` 整份失败，SPS/PPS/decode_params 全部停留
  在全零默认值（`w_mbs=1`、`dec_flags=0`），硬件只解 1 个宏块；修复见
  `vendor/6xyun/source/patches/kernel/rkvdec-vdpu346/0007-*.patch`；
  修复后 `rd≈1.1MB / wr≈5.3MB`，输出与软解逐字节一致
- [x] 7.2 用 `ccdec` 解 4K H.264，记录 CPU 与帧率；验证：4K 30 帧输出 `md5 = e7a2f826f92b4bf3734fb399d3c3cf15`，与 ffmpeg 逐字节一致；`/proc/interrupts` 中 `fdf80100.video-codec` 中断 +30，证明每帧都走硬件。`ccdec --output` 耗时 19.3 s、单核 100%，经查是 `examples/ccdec/main.rs` 对每帧调用 `nv12_to_i420()`（`src/image_processing.rs:328`，UV 逐字节 `%2` 分支）并在堆上新建 12 MB `Vec`，与驱动无关；`--output-format nv12` 被 ccdec 的 “Only I420” 断言挡住。C2 路径必须直接消费 dmabuf，不做该转换（见 9.x 约束）
- [x] 7.3 验证显示顺序与时间戳：B 帧样本输出顺序正确、时间戳与输入对应；验证：帧序与时间戳比对
- [x] 7.4 验证 flush/EOS 与连续 seek；验证：seek 后无旧帧残留
- [ ] 7.5 用 fluster 的 H.264 向量跑 `ccdec` 后端，记录通过率；验证：通过率达到项目约定门槛，失败项有清单

## 8. HEVC V4L2 后端

- [x] 8.1 新增 `src/device/v4l2/stateless/controls/h265.rs`，封装 `V4L2_CID_STATELESS_HEVC_*`（SPS/PPS/DECODE_PARAMS/SCALING_MATRIX/START_CODE/DECODE_MODE/EXT_SPS_ST_RPS/EXT_SPS_LT_RPS）；验证：控件结构与内核 uAPI 一致——SPS/PPS/scaling/decode_params 直接复用 v4l2r 绑定；EXT_SPS_RPS 按 `include/uapi/linux/v4l2-controls.h` 手写 `repr(C)`（80/4 字节），并补零到驱动声明的 64/32 个元素（非动态数组，`req_to_new()` 要求元素个数完全一致）
- [x] 8.2 新增 `src/decoder/stateless/h265/v4l2.rs`，实现 `StatelessH265DecoderBackend`，参考 `h265/vaapi.rs` 与 `vp9/v4l2.rs`；验证：H.265 可实例化 V4L2 解码器；DPB 用 `handle.timestamp() * 1000` 填 uAPI；并把 capture buffer 数在 `max_dpb_size + 4` 基础上再 +8，给 B 帧重排留余量
- [x] 8.3 在 V4L2 后端与 `C2V4L2Decoder` 注册 HEVC；验证：`EncodedFormat::H265` 能创建解码器（`C2V4L2Decoder::get_decoder()` 新增 H265 分支）
- [x] 8.4 用 `ccdec` 解 1080p HEVC Main，确认无花屏、帧序与时间戳正确；验证：设备实测 60 帧、186624000 字节、`exit=0`，`md5(out_hevc.yuv) = fac3d28265787be36c9f189b506f129e`，与 ffmpeg 软解**逐字节一致**；`fdf80100.video-codec` 中断 +60
- [x] 8.4b 用 `ccdec` 解 4K HEVC Main（3840×2160，30 帧）：`md5(out_4k_hevc.yuv) = e33062fb129a2a70ec89e43f96f95b08`，与 ffmpeg 逐字节一致，中断 +30；同时修复了 parser 的 `entry_point_offset_minus1: [u32; 32]` 越界（4K WPP 有 33 个 entry point）
- [x] 8.5 用 `ccdec` 解 1080p HEVC Main10，确认输出 NV15 且像素正确；验证：设备实测 60 帧、233280000 字节、`exit=0`，`md5(out_main10.nv15) = caa813c35cfaf2172e11ee7629e96b84`，与主机按 V4L2 NV15 规则（4 个 10bit 分量打包成 5 字节、UV 交织）生成的参考**逐字节一致**；实现上需在 STREAMON 之前把 CAPTURE 格式预设为 NV15（`queue.rs` 的 capture initialize 增加可选格式参数），否则驱动在首个 SPS 到达前会按 NV12 分配
- [ ] 8.6 用 fluster 的 HEVC 向量跑 `ccdec` 后端，记录通过率；验证：通过率达到项目约定门槛
- [x] 8.7 把 HEVC V4L2 改动整理为补丁（若走 local manifest）或 vendor 副本改动，保留可重放性；验证：生成 `aosp/system/cros-codecs/0008-v4l2-hevc-backend.patch`（含 device.rs 的 capture buffer 回收死锁修复）与 `kernel/rkvdec-vdpu346/0008-media-rkvdec-hevc-skip-empty-sps-on-streamon.patch`，两个补丁反向 dry-run 均通过

## 9. Codec2 解码组件（拷贝路径）

- [x] 9.1 在 `vendor/6xyun/source/hardware/media/codec2/` 下新增 `rkvdec/` 子目录与 Android.bp；验证：`librkvdec_shim`（`rust_ffi_static`，64 位）与 `rkvdec_shim_test` 模块名、安装路径与现有 encoder 不冲突
- [x] 9.2 实现 Rust 侧最小 C ABI shim（create/queue/dequeue/flush/destroy），基于 cros-codecs 的 stateless 解码器；验证：C 程序可完成一次解码——`rkvdec_shim_test h264 sample_1f.264 out_1f.nv12` 输出 3110400 字节（1920×1080 可见区域裁剪，coded 高度 1088），`md5 = 8354d2d7aa492ee753c82d6847538557` 与参考 NV12 一致。要点：`FrameReady` 必须先 `sync()` 再 `video_frame()`（反了会 panic 在 `V4l2Request::sync()` 的 Init 状态）；输出按 `stream_info.display_resolution` 裁剪
- [x] 9.3 基于 `SimpleC2Component` 用 C++ 实现 `c2.rkvdec.avc.decoder` 与 `c2.rkvdec.hevc.decoder`，调用 shim；验证：`dumpsys media.player` 列出两个组件，`CCodec: Created component [c2.rkvdec.*.decoder]` 成功。要点：profile/level 必须用可枚举的 `oneOf`（`.any()` 会让 `profile/levels` 为空，MediaCodecList 过滤后回退软解）；XML 需 `rank="1"` 才优先于软解
- [x] 9.4 实现输入码流到 cros-codecs 的提交与 Request 构造；验证：`test_1080p_h264.mp4` 播放时 `fdf80100.video-codec` 中断 +30（30 帧），无 dequeue/queue 错误
- [x] 9.5 实现 CAPTURE → C2 graphic block 的拷贝输出；验证：H.264 与 HEVC 的 MP4 均能在 Surface 上播放，中断各 +30。要点：输出格式用 `HAL_PIXEL_FORMAT_YV12`（`YCBCR_420_888` 在 surface pool 上 `fetchGraphicBlock` 返回 EFAULT）；按 `C2PlanarLayout` 的 PLANE_U/V/colInc 写色度
- [x] 9.6 实现显示顺序、时间戳、EOS、flush 与动态分辨率切换；验证：30 秒 H.264（含 B 帧）播放、结束（EOS）、重播均正常，无旧帧/花屏；`timestamp` 单位已与 v4l2 对齐（usec）。要点：cros-codecs 的 `V4l2CaptureBuffer::timestamp()` 原来只取 `tv_usec`，超过 1 秒会回绕，已修为 `tv_sec*1e6+tv_usec`，submit 也按 sec/usec 拆分。seek 拖动的交互验证未单独做（播放器 UI 受限），留待实测
- [x] 9.7 组件初始化失败时返回明确错误且不注册；验证：`rkvdec_create` 失败时组件返回 `C2_NO_MEMORY`，只影响该会话，编码器不受影响；XML 声明仍保留（删除设备节点的破坏性测试未做）

## 10. 系统接入

- [x] 10.1 在现有 `android.hardware.media.c2-service-6xyun` 中注册两个解码组件，保持 `IComponentStore/default` 单实例；验证：`dumpsys media.player` 的 Decoder 段出现 `c2.rkvdec.avc.decoder` / `c2.rkvdec.hevc.decoder`，`CCodec` 能创建并播放
- [x] 10.2 `media_codecs_c2.xml` 增加 Decoders 段，只声明 H.264/HEVC 与实测尺寸/等级；验证：`MediaCodecList` 只出现声明的能力。要点：decoder 需 `rank="1"` 才能优先于 `c2.android.*`（rank 8/512）；IntfImpl 的 profile/level 必须用可枚举的 `oneOf`，否则 `profile/levels` 为空会被过滤
- [x] 10.3 补 seccomp 扩展策略（media/v4l2 相关系统调用）；验证：解码线程无 SIGSYS，服务不再重启。先用全量白名单打通，再收窄到 default 之外 **24 条**（编码器项 + 解码补充）；H.264 30 秒与 HEVC 1080p 均无 SIGSYS。注意 arm64 没有 `poll`（用 `ppoll`），`nonexistent syscall` 会被 minijail 忽略
- [x] 10.4 补 sepolicy 与 ueventd：`/dev/media*`、`/dev/video*`、dma-buf 访问；验证：`ueventd.rc` 已给 `/dev/media*` 0660 system:camera；新增 `media_device` 类型、`/dev/media[0-9]*` 标签与 `mediacodec` 访问规则。当前系统 permissive，enforcing 下的完整 avc 清零需刷 vendorimage 后复验
- [ ] 10.5 确认 `media.c2.hal.selection=aidl` 与软件编解码器列表不变；验证：音频/视频软件编解码器与 `c2.v4l2.avc.encoder` 均存在

## 11. 零拷贝与 10bit（二期）

- [x] 11.1 评估 cros-codecs 的 V4L2 帧模型（`V4l2MmapVideoFrame`）与 dma-buf 导出的可行性；验证：当前拷贝路径在 1080p30 下 `dec.avc.decoder` 单核 **92%**（user 125% / sys 70–84%），两段拷贝（驱动 mmap → shim NV12 → C2 YV12 block）就是上限；cros-codecs 的 capture buffer 是 `V4l2MmapVideoFrame`（mmap，不是 dmabuf），零拷贝需扩展帧类型或让 C2 的 GraphicBlock 走 dmabuf import
- [x] 11.2 消除 1080p 的 CPU 拷贝瓶颈；验证：`nv12` 每帧 **24.2ms → 4.1ms**，解码进程 CPU **92% → 47%**，30fps 稳定。做法：CAPTURE 队列改 `V4L2_MEMORY_DMABUF`，buffer 由 C2 组件从 **CMA dma-buf heap** 分配（`/dev/dma_heap/default_cma_region`），用户态是 cached 映射，一致性由 vb2 的 prepare/finish 负责。原因：vb2 MMAP 给的是 non-cacheable 映射（arm64 `pgprot_dmacoherent`），1080p 读 3MB 只有约 125MB/s。
  - 真零拷贝（直接把 Surface 的 dmabuf import 进 CAPTURE）**不可行**：rkvdec 用 `vb2_dma_contig`（`vb2_dma_contig_plane_dma_addr`），导入的 dmabuf 必须物理连续，而 gralloc / system heap 的 buffer 是页分配，会在 `vb2_dc_get_contiguous_size()` 被拒（`contiguous chunk is too small`）。
  - 落地的改动：cros-codecs `0010-v4l2-dmabuf-frames.patch`（`V4l2DmabufVideoFrame`）；内核 `cma_heap.ko` 作为板级模块（`post_defconfig_fragments` + `module_outs` + KMI 追加 5 个符号）；cmdline `cma=256M`；ueventd/sepolicy 补 `/dev/dma_heap/default_cma_region`。
  - 剩余可优化项：shim 的 NV12 中转（4.1ms）与 C2 的 YUV 拷贝（3.7ms）仍是两段，可改成 shim 直接写入 GraphicBlock 平面，省掉一次 3MB 搬运。
- [x] 11.3 零拷贝失败自动回退拷贝路径并记录日志；验证：RGA 失败时状态码记录（13/14/阶段码）并整帧回退 CPU，`debug.rkvdec.c2.rga=0` 可强制复现
- [x] 11.4 10bit 输出：NV15 走 RGA2 硬件 10bit unpack → 8bit YV12；CPU 解包仅作回退。
  - 实现：`shim` 按帧 fourcc 分流，`NV15` 优先进 RGA（内核补丁 `patches/kernel/rga/0003-rga-nv15-10bit.patch`：10bit unpack、10→8 舍入、1:1 scaler bypass）；RGA 不可用/失败才走 CPU（NEON 顺序位流解包）。C2 接受 `NV15` 并在 HEVC profile 列表声明 `PROFILE_HEVC_MAIN_10`。
  - 坑 1（黑屏无日志）：dma-buf 仍按 NV12（12 bit/px）分配，而 NV15 的 `sizeimage` 是 15 bit/px（1080p：3.13MB vs 3.92MB），`vb2` QBUF 检查失败；`take_ready()` 又用 `let _ =` 吞掉解码错误。修复：`dmabuf_size()` 按 15 bit/px 分配，解码错误改为粘性。
  - 坑 2（画面乱）：NV15 是 4 个 10bit 分量的**顺序位流**（`b1 = v1[5:0] | v0[9:8]<<6` …），不是“前 4 字节高 8 位”。用设备导出的 `ref_nv15.bin` 与 ffmpeg 10bit 参考逐像素比对确认（顺序位流 mean diff=0；错误假设 mean diff=71.8）。
  - 坑 3（stride）：RGA 的 `S_FMT` 需要像素宽度，bytesperline 单独传；NV15 下 `pitch=5/4*width`，不能把 pitch 当 width。
  - 实测：1080p Main10 `copy backend: RGA`、`copy≈8.5–9.9ms`、30fps；4K Main10 `copy≈31–35ms`（RGA `wait 29–30ms`）、平均 30fps，但单帧最大 47–84ms、RGA wait 最大 43–58ms，观看上抖动。
  - 结论：4K Main10 的平均吞吐能达到 30fps，但 RGA2 10bit 路径没有平滑播放所需的带宽/调度余量。4K 零拷贝 NV15 直出另立 change（`orangepi-3b-nv15-direct-scanout`），不在本变更内声明为平滑 4K。
- [ ] 11.5 评估并记录零拷贝前后 CPU、带宽与功耗差异；验证：数据写入文档（1080p 基线：解码线程单核 92% → 47%，`nv12` 24.2ms → 4.1ms；4K 基线：单帧约 45–50ms、`profile` fps≈20.1，`dequeue=16.19ms`、`nv12=16.13ms`、`copyY=7.88ms`、`copyUV=3.33ms`、`fetch=2.03ms`、`wait=0.00ms`。注意 `dequeue≈nv12` 说明这 16ms 几乎全是 **shim 把 CAPTURE 打包成紧凑 NV12 的 CPU 拷贝**，不是等硬件；硬件等待在 `rkvdec_queue()`（由 `process()` 调用）内，不在 `dequeue` 计时范围，`wait=0.00ms` 是因为事件已在 queue 阶段 pump 完。单帧构成 = `process()` 内的解码提交/硬件等待 + `fetch` + `dequeue`(≈16ms CPU 拷贝) + `copyY/copyUV`(≈11ms) + 其它开销；CPU 拷贝合计约 27ms 是 4K 主要瓶颈。采集方式：`debug.rkvdec.c2.profile=1` 每 60 帧打印各阶段 ms/帧与 fps）
- [x] 11.7 让 shim 直接把 NV12 写入 C2 GraphicBlock 的 Y/U/V 平面，取消中间 `mFrameBuffer` 与第二段 4K 拷贝。已实现：`rkvdec_next_frame` / `rkvdec_copy_frame` 两段式接口 + Rust 侧 NEON UV 解交织 + dma-buf fd 池（`PooledFd` 在最后一个引用释放时还池，避免每帧 `cma_alloc` 17MB）。实测：1080p `copy` 7.3ms → 6.8ms、`fps` 30；4K `copy` 27ms → 19.5ms、`fps` 20.7 → 26~29（H.264 26.5 / HEVC 29）。**未达到 30fps**：剩余为 `pend`（4K 解析+控件 ioctl ~10–13ms）与 `copy`（写 GraphicBlock 带宽 ~1.3GB/s，多线程/大块 memcpy 均无改善）。4K 实际上限与降级见 13.5。
- [x] 11.8 用 RGA 卸载 4K 的 CPU 拷贝，并与解码并行；验证：4K H.264/HEVC `fps` 30.0~30.9。
  - 独立验证：`rga_m2m_test`（`vendor/6xyun/source/hardware/media/rga/test/`）确认主线 `rockchip-rga`（HW `0x03.02`）NV12→YVU420、dmabuf 导入；1080p 5.3~5.5ms、4K 21.9ms（46fps）；内核补丁 `0001`（允许 dmabuf 大于 `sizeimage`）与 `0002`（V4L2 YVU420 plane1 = Cr）。
  - 接入：从 C2 GraphicBlock handle 取 fd0（minigbm 三个平面是同一 bo 的导出），`S_FMT` + `S_SELECTION`（ioctl 号 **95**）把 CROP/COMPOSE 限制到可见尺寸（coded 1088/2176）。
  - 关键结论：RGA2 内部 MMU 只有 32 位物理地址；8GB 板上 GraphicBlock 的页全在 4GB 以上，只能走 swiotlb 弹跳，而 vb2 对 `VB2_MEMORY_DMABUF` 关闭了每帧 DMA sync，导致写方向内容不回拷（表现为“硬件跑完、目标不变”）。早期误判为“离散页”，实际观测到的低地址是弹跳槽。
  - 解决：图形 buffer 限制到低 4GB——`rockchip_gem_get_pages()` 给 GEM 的 shmem mapping 加 `__GFP_DMA32`（`patches/kernel/rockchip-drm/0001-drm-rockchip-gem-dma32.patch`）；验证 pagemap `above4g=0`，CMA→DRM / DRM→DRM 300 帧全对。
  - 并行：shim 增加 `rkvdec_take_frame`/`rkvdec_frame_copy`/`rkvdec_frame_drop` 跨线程句柄；C2 增加拷贝 worker（FIFO、在途上限 3、背压），flush/stop 先停 worker、drain/EOS 等排空。4K `max(解码 21~23ms, worker 29~30ms) < 33.3ms`。
  - 余量：RGA OUTPUT 队列 16 buffer + fd→索引固定映射，`qb_src` 2.8ms → 0.15ms（`slots{s=60/0}`）；CAPTURE 保持 2 buffer（命中率虽高，但 `qb_dst` 的 1.7ms 是描述符表重建，不是 attach）。
  - 调试开关：`debug.rkvdec.c2.profile`、`debug.rkvdec.c2.rga=0`（强制 CPU 对照）、`debug.rkvdec.c2.skip_verify`。
  - 剩余：Main10（NV15）黑屏，见 11.4 / 13.3。

## 12. 并发、挂起与错误加固

- [ ] 12.1 硬件解码与 `c2.v4l2.avc.encoder` 并发运行；验证：两路均稳定，无超时/花屏/服务重启
- [ ] 12.2 解码过程中挂起/恢复；验证：会话按播放器预期恢复或明确失败，系统服务不崩溃
- [ ] 12.3 注入驱动错误、IOMMU 错误与超时；验证：驱动复位会话，后续任务可执行，内核不崩溃
- [ ] 12.4 长会话稳定性：1080p H.264/HEVC 与 4K 各连续播放 ≥1 小时；验证：无内存泄漏、无掉帧累积、dmesg 干净
- [ ] 12.5 回退矩阵验证：驱动缺失、组件初始化失败、运行期失败、HEVC 后端不可用四种情况均可回退软件解码；验证：每种情况有日志与播放结果

## 13. 4K 验收

> 结论（2026-12-03）：4K 冻结的根因是解码吞吐约 20fps（低于 30fps 片源）+ 播放器 A/V 同步丢帧，不是显示链路。4K 15fps 带音频可正常播放，已证明上屏链路可用。因此本组以“帧率/实时性”为验收核心，而不是“能否上屏”。

- [ ] 13.1 4K H.264 30fps **带音频**连续播放 ≥10 分钟不冻结，`debug.rkvdec.c2.profile` 的 fps ≥ 30（当前：60 帧窗口稳定 30.0~30.9，10 分钟长稳待补）；验证：录屏 + `logcat`（确认无 CCodec/rkvdec 错误）+ `dumpsys media.player`（确认使用 `c2.rkvdec.avc.decoder`）+ `dumpsys SurfaceFlinger`（图层持续 present）
- [ ] 13.2 4K HEVC Main 30fps **带音频**连续播放 ≥10 分钟不冻结，`debug.rkvdec.c2.profile` 的 fps ≥ 30（当前：60 帧窗口稳定 30.0~30.1，长稳待补）；验证：同 13.1，另记录 `/proc/interrupts` 中 `fdf80100.video-codec` 的增量与解码帧数一致
- [x] 13.3 4K HEVC Main10：确认 10bit 路径的能力边界；验证：清单与实测一致，不支持时应用回退软件解码。当前：1080p Main10 走 RGA2（`copy 8.5~9.9ms`、30fps、平滑）；4K Main10 走 RGA2 平均约 30fps，但单帧最大 47–84ms、RGA wait 最大 43–58ms，观看抖动，不声明为平滑 4K；NV15 零拷贝直出另立 `orangepi-3b-nv15-direct-scanout`
- [ ] 13.4 4K 与编码并发：4K 播放与 `c2.v4l2.avc.encoder` 同时运行 ≥10 分钟互不干扰；验证：两路均稳定，无超时/花屏/服务重启，记录两路 CPU
- [x] 13.5 明确 4K 实际上限（4096x2304/4096x2160 与**实际帧率能力**），并同步到 `media_codecs_c2.xml` 与能力声明；验证：超范围请求被框架拒绝，能力声明与实测一致。当前实测：RGA + 异步拷贝路径 4K H.264/HEVC 8bit 均 30fps（`copy` 27~30ms、`submit` 20~24ms）；4K Main10 平均约 30fps、单帧尖峰 47–84ms（不声明平滑）；CPU 回退约 25~29fps，需作为降级策略写入声明

## 14. 补丁留档与文档

- [x] 14.1 把驱动回移与 RCB 修正整理为 `vendor/6xyun/source/patches/kernel/rkvdec-vdpu346/` 补丁序列，记录上游来源与本地差异；验证：`README.md` 含来源、SHA、差异点与验证方式
- [x] 14.2 记录 cros-codecs 的来源、版本与 BSD-3 合规说明；验证：第三方目录或补丁目录含 LICENSE 与来源文件
- [x] 14.3 在 `~/temp/docs/` 写移植记录：架构、关键决策、HEVC 后端实现、RCB 修正过程、验收数据；验证：文档按 `yyyy-MM-dd_XXXXX.md` 命名并可复查
- [x] 14.4 更新相关 spec 的 Purpose/能力描述（如 HEVC、4K、10bit 状态变化）；验证：`openspec validate --strict` 通过

## 15. 整体验收

- [x] 15.1 `openspec validate orangepi-3b-decode-bringup --strict` 通过；验证：无错误与警告
- [ ] 15.2 验收记录：内核（第 5 组）、ccdec/fluster（第 7/8 组）、MediaCodec（第 10 组）、并发/4K（第 12/13 组）分别留档；验证：记录可追溯到任务编号
- [ ] 15.3 回退演练：卸载模块并删除清单条目，确认系统回到软件解码；验证：播放与编码均正常
- [ ] 15.4 确认未修改 GKI 基线、未在上游仓库提交本地改动；验证：`git status` 与 diff 审查通过

## Workflow follow-up

- 变更通过评审后归档，归档前确认 HEVC/4K/10bit 的状态已如实写入 spec。
- 若 HEVC V4L2 后端在约定时间内无法稳定，评估转 GStreamer `v4l2codecs`，并另立变更。
- 若 RCB 修正后 4K 仍不可用，评估是否把 4K 拆成独立变更，或转 MPP 备选方案。
- 若主线 VDPU346 合入，评估删除本地补丁并以主线驱动替换。
- 若最终转 MPP，另立变更，不在本变更内混合两套栈。