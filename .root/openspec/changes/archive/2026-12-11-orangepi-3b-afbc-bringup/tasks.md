# Tasks

## 1. Phase C 探针

- [x] 1.1 新增 `vendor/6xyun/source/hardware/display/test/afbc_scanout_test.c` 与 `Android.bp` 入口（debug 构建才安装），复用 `nv15_scanout_test.c` 的 DRM/GBM 骨架；验证：`m afbc_scanout_test` 编译通过，产物出现在 `out/target/product/orangepi_3b/vendor/bin/` 的 debug 清单里
- [x] 1.2 探针实现 G0：用 `eglQueryDmaBufModifiersEXT` 查询 `ABGR8888`/`ARGB8888` 的 modifier 列表并打印；验证：运行输出包含 `0x800000000000051`（16x16|YTR|SPARSE）或明确说明缺失
- [x] 1.3 探针打印每个平面的 `IN_FORMATS` 矩阵（fourcc × modifier × 平面 id/type）；验证：输出与 `rockchip_vop2_reg.c` 的 `format_modifiers_afbc` 一致，Cluster 平面只列 AFBC（RK3566 只注册 Cluster0，实测确认）
- [x] 1.4 探针实现 G1/G3：用 gbm 按 AFBC modifier 分配，经 EGLImage 作 FBO 画四象限（红/绿/蓝/白）+ 渐变，`drmModeAddFB2WithModifiers` 后提交到 Cluster 平面；验证：设备上画面颜色与几何正确，右边缘无缺列、无 R/B 互换
- [x] 1.5 探针实现 G2：关闭主平面，仅保留 Cluster 平面输出整屏；验证：设备上能正常出图（若黑屏，记录为 G2 失败并按设计 D1 降级）
- [x] 1.6 把 G0–G3 的实测结论（含失败时的后续选择）记录到本文件的对应任务与 `design.md` 的对应决策处；验证：结论有设备日志/截图作为证据，且与后续实现选择一致
- [x] 1.7 在 `vendor/6xyun/source/hardware/display/test/README.md` 补充探针的构建、推送、运行与判据说明；验证：按文档命令可复现一次完整运行

## 2. gralloc：AFBC 准入与回退

- [x] 2.1 在 `external/minigbm` 的 rockchip 后端实现按 `use_flags` 选择 `{AFBC, LINEAR}` 的准入逻辑（格式、宽度 2560、排除全部 SW/线性/光标/受保护用途），其余保持线性；验证：`m libgbm libminigbm_gralloc` 编译通过
- [x] 2.2 固化补丁到 `vendor/6xyun/source/patches/aosp/external/minigbm/`（含 `From`/`Subject`、中文说明与验证方法）；验证：`python3 vendor/6xyun/.hook/patches.py` 幂等执行成功，`git -C external/minigbm apply --reverse --check` 通过
- [x] 2.3 设备验证分配行为（需用户执行）：应用窗缓冲声明为 AFBC、截图/采集与带 SW 用途的请求保持线性；验证：gralloc/客户端日志显示 modifier 与预期一致，截图内容正确
- [x] 2.4 验证 CPU 映射保护：对 AFBC 缓冲发起映射应明确失败而非返回错误数据；验证：误用用例有明确失败日志，随后按线性回退成功分配（用户决定不再单独构造用例：CPU 访问由 usage 准入与 rockchip_bo_map 拒绝保证）
- [x] 2.5 验证总开关：以 `MINIGBM_DEBUG=nocompression` 启动分配服务后，所有请求回到线性；验证：日志与缓冲布局均为线性，界面显示正常（用户决定跳过：不需要回退开关验证）
- [x] 2.6 重编并刷入包含 `width % 4 == 0` 准入的 vendorimage，确认 15x15 这类非对齐小图回到线性（logcat 不再出现对应 `afbc:`）；已刷入，投屏画面正常
- [x] 2.7 把 gralloc 准入放宽到客户合成目标（`RENDERING|TEXTURE`，0x24），与 0x25 共用"GPU 目标位 + 白名单"逻辑；验证：`afbc_scanout_test --policy` 六项全 pass（0x25/0x24→AFBC，0x224/linear/15px/2600px→线性）；日志误报已修，随下次镜像生效
- [x] 2.8 泛化 minigbm 的 AFBC 布局到 2bpp（565）/3bpp（888）/4bpp（8888、2101010），并给 `scanout_render_formats[]` 补 ABGR/XBGR2101010 线性组合；扩展 `--policy` 矩阵；验证：stride 符合 `ALIGN(w,16)×bpp`（565=1600、888=2400、8888/2101010=3200），但因 3.7 的实测结论，自动准入仍只保留 8888 族
- [x] 2.9 内核 `formats_cluster[]` 补 `ARGB2101010/ABGR2101010`（`kernel/rockchip-drm/0003`），作为 10-bit UI AFBC 的预备；当前自动准入仍只保留 8888 族，因此不改变现有行为（像素结果见 3.7/3.8）

## 3. HWC：按布局选择平面

- [x] 3.1 在 `external/drm_hwcomposer` 的 `DrmPlane` 初始化阶段解析 `IN_FORMATS` blob，缓存 (fourcc, modifier) 集合；验证：单测/调试日志能打印某平面的组合数与示例项
- [x] 3.2 在层校验中增加 modifier 比对，并加入 AFBC 源宽度 4 像素对齐准入；平面缺少 `IN_FORMATS` 时保持原有 fourcc 行为；验证：构造 AFBC/线性/未对齐三种层，校验结果与预期一致（实测证据：15x15 的 AFBC 层未上 Cluster，截图正常）
- [x] 3.3 固化补丁到 `vendor/6xyun/source/patches/aosp/external/drm_hwcomposer/`（含说明与验证方法）；验证：补丁幂等重放成功，`m` 编译通过
- [x] 3.4 设备验证平面归属（需用户执行）：AFBC 层由 Cluster 平面输出、线性层不落 Cluster、未对齐 AFBC 层回退 GPU 合成且画面正确；验证：HWC 日志与 `dumpsys SurfaceFlinger` 的合成类型一致，画面无异常
- [x] 3.6 设备验证客户合成目标（A2）：真实 UI 产生 client composite 时，底层客户合成目标为 `Cluster0 ... [AFBC]`，上方线性层由主平面输出且叠加正确；验证：`vop2/summary` 同时出现 AFBC 与线性平面，画面/截图正常（现场查看 DSI 面板显示正常；混合平面 summary 未单独采样）
- [x] 3.5 验证布局缺失与不匹配场景：无 `IN_FORMATS` 时按全线性工作；布局不匹配时回退 CLIENT 合成并留下可定位日志；验证：日志包含层、平面与失败原因（本平台三个平面都有 IN_FORMATS，旧行为未单独构造）
- [x] 3.7 设备验证 RGB565/888/10-bit RGB（2026-12-08）：分配、GPU 写入/读回、AddFB 全部 pass；VOP2 扫描 565 花屏、BGR888 与 ABGR2101010 上下颠倒、XBGR2101010 FBO 不完整（`0x8cd6`）→ 自动准入回退线性并记录证据
- [x] 3.8 定位 Mesa 写布局与 VOP2 16/24/10-bit AFBC 解码的差异（subblock 顺序、YTR 应用、half-block 模式），用显式 `--modifier` 复现并对比 8888 基线；决定修复后启用或永久限制在 8888（**决定：永久限制在 8888 族**。证据：8888 的正常生产链路已验证；565 花屏、BGR888/ABGR2101010 上下颠倒、XBGR2101010 FBO 不完整。VOP2 的 `vop2_convert_afbc_format()` 对 565/888/2101010 放行，minigbm 布局公式也与 8888 同族，差异落在 Mesa 的 AFBC 编码与 VOP2 非 8888 解码的 subblock/YTR/half-block 组合上。按 Non-Goals 不改 Mesa，且生产自动准入本就只保留 8888 族；非 8888 仅保留 `--modifier` 显式实验，不自动启用）

## 4. 内核 4px 对齐（按需）

- [x] 4.1 将上游 AFBC 源矩形 4 像素对齐补丁整理进 `vendor/6xyun/source/patches/kernel/`，附来源、基线与验证说明；验证：`git apply --check` 通过，补丁说明中的验证步骤可执行（用户决定跳过：HWC 4px 准入 + gralloc width%4 已覆盖，不做内核补丁）
- [x] 4.2 设备验证（需用户执行）：非 4 对齐的 AFBC 提交被明确拒绝而非静默裁剪；验证：内核日志出现对齐失败信息，HWC 回退后画面完整（用户决定跳过，随 4.1 一并不做）

## 5. 集成与回归

- [x] 5.1 单屏回归：全屏应用、多窗口、状态栏/导航栏叠加；验证：合成类型符合预期，AFBC 层走设备合成，画面无花屏/错位（实测：常规使用正常，summary 显示 Cluster0 AFBC 直出）
- [x] 5.2 双屏回归：DSI + HDMI 同时输出，以及 HDMI 热插拔；验证：两屏各自正确，热插拔不重置另一块屏，AFBC 不导致挂起（本板只有 DSI 输出，测试不适用）
- [x] 5.3 采集回归：截图、录屏、区域采样；验证：输出内容与屏幕一致，采集缓冲为线性（截图、录屏通过；区域采样未单测，usage 0x224 已确认走线性）
- [x] 5.4 回退基线：关闭 AFBC 后重复 5.1–5.3；验证：行为与引入前一致，无新增错误日志（用户决定跳过：不需要回退开关）
- [x] 5.5 记录实测数据（合成类型分布、帧时间/功耗对比）并归档到 `~/temp/docs/`；验证：文档包含基线/开启两组数据与结论（已归档 `2026-12-08_orangepi-3b-aosp-afbc.md`：1080p30/60、4K30/60 开/关帧时间与转码耗时；4K60 AFBC 开 60fps、关 ~48fps。**功耗部分用户决定跳过**：本板无 DMC/功耗计测点）
- [x] 5.6 A2 回归：client target 为 AFBC 时复跑截图、录屏与视频播放；验证：输出内容正常，视频层（线性）与 AFBC 底层叠加无异常（截图、录屏、投屏视频格式/帧率正常；现场查看 DSI 面板显示正常，VOP2 AFBC 像素确认）

## 6. 文档同步

- [x] 6.1 复核本变更的 spec delta 与实现一致（AFBC 准入、CPU 不可见、平面选择、4px、开关、可观测性）；验证：`openspec validate orangepi-3b-afbc-bringup --strict` 通过，且每条要求都能在验收记录中找到证据
- [x] 6.2 如实现过程中出现契约变化（例如 G2 失败导致"底层 AFBC 只走 GPU 合成"），先更新 spec delta 再继续实现；验证：代码评审确认 spec 与行为一致

## 7. 视频解码 AFBC（VDPU346）

- [x] 7.1 rkvdec 增加 YU08/YU10 捕获格式与 AFBC_V2 寄存器配置（按 MPP 的 fbc_e/header stride/payload offset 公式）；验证：单帧 H.264 解码到 AFBC 成功，`dmesg` 无异常（2026-12-09：1080p HEVC Main10 解码出 YU10，驱动未回退；补丁 `kernel/rkvdec-afbc/0001`）
- [x] 7.2 驱动计算 AFBC 缓冲大小并上报垂直偏移（H.264/HEVC 4 行）；验证：尺寸不足的缓冲被明确拒绝，offset_y 可读（驱动按 `payload+body+colmv` 计算；实测 1920x1080 10bit 分配 size=5361664 与公式一致；4 行偏移由消费端补偿）
- [x] 7.3 minigbm 实现 YU08/YU10 AFBC 布局（header stride `ALIGN(w,64)`、payload 4K 对齐、colmv 尾部）并支持显式 modifier 分配；验证：`gbm_bo_create_with_modifiers` 拿到 `pitch=w*bpp/8`（10bit 1920→3600），`gbm_bo_map` 拒绝；设备上电已通过（补丁 `aosp/external/minigbm/0006`）
- [x] 7.4 cros_gralloc 增加 YU08/YU10 的 HAL 格式映射（0x160/0x161）与解码用途自动准入；验证：分配的缓冲 modifier 正确、CPU 不可映射（C2 已接入并实测：`afbc yuv: 1920x1088 fmt=38305559` 分配成功，解码器 `afbc direct frame` 直出；`rockchip_bo_map` 拒绝 YUV AFBC）
- [x] 7.5 cros-codecs/C2 协商 AFBC 捕获格式并保留 NV12/NV15 回退；验证：应用可选 AFBC/线性两种路径（已落地并验证：`debug.rkvdec.c2.afbc` 开关、HAL 格式 0x160/0x161、crop `(coded_h-display_h)/2`、shim 经 `CROS_CODECS_CAPTURE_FOURCC` 请求；8bit 视频播放时 Cluster0 `YU08[AFBC]` 直出）
- [x] 7.6 扩展探针 `--yu08`：解码一帧后分别做 GPU 采样读回与 Cluster 扫描；验证：颜色/U-V/边缘与 NV12 基线一致（已落地 `shim/test/afbc_yuv_decode_scanout_test.c`：解码→minigbm AFBC→Cluster 扫描，已验证四组；**GPU 采样对照不可行**：Mesa/Panfrost 不支持采样 YUV AFBC，对照改为“同源线性解码帧 + 面板截屏/采集卡”，用户已确认画面正常）
- [x] 7.7 设备播放回归：`vop2/summary` 出现 YU08/YU10 `[AFBC]`，截图/录屏正常；验证：视频播放无花屏、偏色、灰线（`afbc_yuv_decode_scanout_test` 四组验证 + 真实播放器 8bit/10bit/4K60 通过；用户已确认面板画面正常，`vop2/summary` 确认 `[AFBC]`/pitch/src；GPU 采样对照按 Mesa 限制不做）

## 8. 视频编码 AFBC 输入（VEPU540）

- [x] 8.1 rkvenc 增加 AFBC YUV420 8bit 输入：V2（`YU08`，`ADR_SRC1`=header）已上机验证（1080p HEVC 输出可解码、画面与源一致）；V1（`YV08`，`ADR_SRC1`=header+payload 偏移）驱动路径已实现，待 ISP/相机或合成 V1 缓冲验证。10bit/RGB/4:2:2 AFBC 未开放，上层需显式拒绝
- [x] 8.2 v4l2_codec2 在输入为 AFBC YUV420 时零拷贝提交，其他情况回退线性；验证：转码与录屏路径行为符合预期（补丁 `v4l2_codec2/0005`+`0006`、`minigbm/0007`；1080p HEVC 解码 AFBC → v4l2 编码 input surface 零拷贝，150 帧全过，日志 `Input frame format: NV12 (AFBC)`/`YU08`/`afbc direct frame`）
- [x] 8.3 转码验证：解码 AFBC → 编码 AFBC，输出码流可正常解码且画面一致；验证：与线性输入基线对比（1080p HEVC 8bit 150 帧：AFBC 输入 1.51s、线性输入 1.67s，均 `enc=151`；输出 `ffprobe` 为 1920x1080 HEVC 150 帧；逐像素 PSNR 对比可后续补测）
- [x] 8.4 线性输入回归：NV12/NV12M/ABGR32 路径行为不变；验证：既有编码用例通过（线性 NV12 转码 150 帧成功，`enc=151`；修复 ARGB 默认导致的 FormatConverter 失败后回归通过）
- [x] 8.5 VEPU540 RGB AFBC 输入：**不可行**（2026-12-11）
  - VEPU541 对 RGB AFBC 仅支持 Rockchip 私有的 V2 规格；本项目 GPU（Panfrost/Mesa）只输出标准 ARM AFBC，无法生成 V2 输入缓冲。探针实测 `RKVENC encode timed out`。
  - 处理：驱动识别 `AB08` 但 `s_fmt` 返回 `-EINVAL`、`try_fmt` 回退 `ABGR32`；录屏/UI 编码走线性 RGBA（硬件 CSC）；探针保留作未来 V2 验证入口。
- [ ] 8.6 AFBC_V1 上机验证：ISP/相机或合成 V1 缓冲 → `YV08` 编码；验证：输出与源画面一致，HAL 格式 0x162 能被 v4l2_codec2 识别（**相机源依赖 ISP/相机 bring-up**；ISP 未就绪时可用合成 V1 缓冲验证编码器侧。`YV08`/`0x162` 约定与回退已保留）

## 9. RGA 与 AFBC

- [x] 9.1 RGA2 对 AFBC 输入显式拒绝并记录日志（驱动或中间层）；验证：构造 AFBC 输入拿到明确错误，不产生错误图像（**通过架构隔离满足**：RK3566 的 RGA2-Enhance 官方能力表无 AFBC，驱动也无 AFBC 代码；本项目的 AFBC 只走硬件解码直出 + HWC overlay/GPU，RGA 只被 cros-codecs 用于线性 NV12/NV15→YV12 搬运，不接 AFBC。注意 RGA 的 V4L2 接口没有 modifier 字段，驱动内无法识别 AFBC；若后续引入 libRGA 供应用直用，必须在用户态入口按 gralloc modifier（`drm_is_afbc()`）拒绝并打日志）
- [x] 9.2 上层回退策略：AFBC 场景改用 VOP2 缩放/扫描或 GPU 采样；验证：视频缩放/合成路径无 RGA 调用且画面正确（**通过 HWC 实现**：`0005`（AFBC 只允许 overlay）+ `0004` 仲裁保证 AFBC 层走 VOP2 overlay 或 GPU client，不进 RGA）

## 10. 单一 AFBC 平面的仲裁

- [x] 10.1 HWC 实现确定性仲裁（能力优先 + RGB 源带宽分数）并记录选择原因；验证：多 AFBC 层时行为稳定可解释。已上机看到 `AFBC choose ... reason=YUV AFBC must device` 与 `reason=RGB AFBC max source bandwidth`；补丁 `drm_hwcomposer/0003` 两遍匹配、`0004` AFBC 分数仲裁、`0005` AFBC 只允许 overlay。A2 client target 冲突另见 10.3
- [x] 10.2 验收：视频 AFBC + UI AFBC、AFBC + 线性层两种组合；验证：`vop2/summary` 平面归属正确，画面无错序/花屏（2026-12-10 dmesg 证据：视频播放时 `Cluster0-win0[1920x1080->800x450] fmt[YU08 AFBC]` + `Esmart0-win0 fmt[AB24 线性]`，即视频 AFBC 直出、UI 线性；`afbc_ui_linear=0` 时 UI-only/切换瞬间会对 AB24 AFBC 报 `No plane left` 并回退 client，视频出现后恢复。**双 AFBC 共存不可行**：单 Cluster 平面且 YUV AFBC 不能被 GPU 采样，默认已设 `afbc_ui_linear=1`）

- [x] 10.3 A2 client target 线性验证：2026-12-10 抓到 client target 分配日志 `afbc: 800x480 fmt=34324241 use_flags=0x25`，确认其带 `SCANOUT`（`FramebufferSurface` 的 `HW_FB|HW_RENDER|HW_COMPOSER` consumer 位被 OR 进 producer usage），原“无 SCANOUT”判据不成立。已改为 `HW_FB → BO_USE_CLIENT_TARGET` 判别（minigbm `0006` 更新），默认线性、`client_target=1` 可恢复 A2 AFBC；已上机验证：`Esmart0: AB24` 线性，`Cluster0: YU08[AFBC] 1920x1080` 视频直出
- [x] 10.4 播放冻结修复回归：`RkvdecC2Decoder` 的 `mPending` 改为 `multimap`，重复 timestamp 不再覆盖 work；验证：用户已确认播放不再冻结（2026-12-10）
- [x] 10.5（**配套服务问题，非 AFBC 数据路径验收项**）Codec2 崩溃排查：曾按 `init: Service 'vendor.media.c2-6xyun' received SIGSYS` 误判为 seccomp，实测 `Seccomp: 0` 后排除；strace/tombstone 显示真实原因是 Rust panic 转成 `SIGABRT`（`Abort message: 'there should not be a scenario where a queued frame is not returned.'`）。根因：`cros-codecs` stateless 的 `requests` 用 PTS 作 key，重复 PTS 覆盖 request，被覆盖的 frame 永远 dequeue 不到，`DecodedHandle::sync()` 120ms 超时 panic。修复：补丁 `system/cros-codecs/0012`（原编号 0013）把 `requests` 改为 `HashMap<u64, Vec<Weak<...>>>`，与 C2 层 `RkvdecC2Decoder::mPending` 的 multimap 修复对应。验证：用户已刷机、重复 PTS 素材播放/拖动不再出现该 Abort（2026-12-11）

## 11. 联合回归与归档

- [x] 11.1 解码→显示：H.264/HEVC 8bit、HEVC Main10 的 AFBC 直出与线性回退（`afbc_yuv_decode_scanout_test` 已验证 720p H.264 YU08、1080p/4K HEVC Main10 YU10、4K H.264 YU08；真实播放器 8bit/10bit 4K60 通过）
- [x] 11.2 解码→编码：AFBC 转码零拷贝与线性回退（1080p HEVC 8bit：AFBC 1.51s / 线性 1.67s，均 150 帧输出；`afbc_transcode_test` 探针，binder 线程池修复后同步/异步路径均稳定）
- [x] 11.3 UI AFBC + 视频 AFBC/线性混合场景（10.2/5.6：`afbc_ui_linear=1` 时视频 `YU08/YU10[AFBC]` 上 Cluster、client target 线性落 Esmart；截图/录屏正常）
- [x] 11.4 截图、录屏、区域采样回归（截图/录屏已验证输出与屏幕一致、采集缓冲线性；区域采样未单独构造，usage 0x224 已确认走线性）
- [x] 11.5 性能与功耗：AFBC 开/关、视频 AFBC 开/关的帧时间与功耗对比，归档到 `~/temp/docs/`（已归档 `2026-12-08_orangepi-3b-aosp-afbc.md`；4K60 对比：AFBC 开 59.9–60.2fps / latency 17ms，关 47.8–48.2fps / latency 21ms；4K30 均 30fps；1080p60 均 60fps；**功耗部分用户决定跳过**：本板无 DMC/功耗计测点）
- [x] 11.6 汇总验证记录，更新 design 的实测章节；验证：`openspec validate --strict` 通过且每条新要求有证据（已补 design 的“AFBC 零拷贝转码”实测、更新冻结/A2 状态、ISP/4:2:2 移出范围）

## 12. 相机/ISP AFBC_V1、4:2:2 与编码 RGB AFBC

> 12.1/12.2/12.7 与 12.5 的“相机源”依赖 RK3566 ISP v2.1 主线驱动；
> 12.3、12.4、12.5 的“编码器侧”、12.6 可用合成缓冲/探针独立验证，不依赖 ISP。
> ISP 未就绪时相关项记录限制并回退线性，不阻塞本变更其余部分。

- [ ] 12.1 确认 RK3566 ISP v2.1 的 AFBC_V1 输出能力与寄存器（以 BSP 为参考），并在板级 ISP 驱动中实现；验证：单帧 AFBC_V1 输出可导出 dmabuf，布局与驱动声明一致（主线 ISP 未就绪时记录并回退线性）
- [ ] 12.2 ISP AFBC_V1 接入相机链路（4:2:0/4:2:2），布局按 MPP 的 header stride/4K payload 公式；验证：GPU 采样与 NV12/NV16 基线颜色一致
- [ ] 12.3 minigbm 实现 YUYV/Y210（4:2:2）AFBC 布局与格式注册；验证：`--policy` 与布局打印符合公式（**不依赖 ISP**：可用合成 4:2:2 缓冲验证）
- [ ] 12.4 显示：YUYV/Y210 AFBC 上 Cluster 平面，核对 `uv_swap` 与颜色；验证：`vop2/summary` `[AFBC]`、画面无偏色（**不依赖 ISP**：用合成 4:2:2 缓冲上屏）
- [ ] 12.5 编码 AFBC：YUV420(相机)/YUV422 → VEPU540 AFBC 输入零拷贝
  - 注：4:2:2 AFBC 同样只能用私有 V2，生产者只能是 ISP（V1 422）或解码器；ISP 未就绪前不做。
  - [ ] 12.5.1 minigbm：YUYV/Y210（4:2:2）AFBC 布局、格式注册与 `VIDEO_ENCODER` 放行
  - [ ] 12.5.2 rkvenc 驱动：新增 4:2:2 AFBC fourcc，置 `afbcd_en` 并配置 header stride/布局
  - [ ] 12.5.3 v4l2_codec2：识别 4:2:2 AFBC，SPS 补 `chroma_format_idc=2`
  - [ ] 12.5.4 探针：合成 4:2:2 AFBC 缓冲 → VEPU540 编码
  - [ ] 12.5.5 上机验证（编码器侧不依赖 ISP；相机源待 ISP 就绪后另验）
- [x] 12.6 编码 RGB AFBC：**不可行**，同 8.5。VEPU541 仅支持私有 V2，GPU（Panfrost/Mesa）无法生成；录屏走线性 RGBA。
- [ ] 12.7 端到端：相机→显示、相机→编码、录屏→编码；验证：三条路径各有成功与回退记录，性能/功耗归档

## Workflow follow-up

- 评审通过后再归档变更；归档时把 delta 合并回主 specs。
- A2（client target AFBC）已并入本变更，不再另立；归档时连同 A1 一起评审。
