# RKVENC 以外的解码：VDPU346（RK3566/RK3568）驱动补丁

本目录保存 Orange Pi 3B（RK3566）硬件解码所需的 mainline stateless V4L2 解码驱动补丁。
对应变更：`openspec/changes/orangepi-3b-decode-bringup`。

文件名遵循 `vendor/6xyun/source/patches/README.md` 的约定。`0001~0004` 是本地汇总补丁，
可直接 `git apply` 到板级内核；`upstream/` 只保存上游原始补丁作对照，不直接应用。

## 来源

### 驱动基线

- 仓库：`torvalds/linux`（mainline）
- 基线提交：`19cc08c1a6a650f8e54c0461ff198be6448f425d`（2026-11-30）
- 目录：`drivers/media/platform/rockchip/rkvdec/`
- 说明：VDPU381/VDPU383 重构、HEVC 后端、RCB/SRAM 支持在 **v6.19 之后**才进入 mainline
  （相关提交日期 2026-01-09），v6.19 tag 里的 rkvdec 仍是 rk3399 + 旧 HEVC 实现。
  因此基线不能取 v6.19 tag，只能取 mainline master。

### VDPU346 补丁序列

- 邮件列表：linux-media（patchwork 项目 `linux-media`）
- 系列：`media: rockchip: rkvdec: add support for the VDPU346 variant`，**v6**
- 系列地址：`https://patchwork.kernel.org/project/linux-media/list/?series=1218195`
- 提交日期：2026-11-21
- 作者：Christian Hewitt，维护者：Daniel Golle

| upstream 文件 | patchwork id | 内容 |
| --- | --- | --- |
| `0001-dt-bindings-rk3568-vdec.diff` | 15008817 | 新增 `rockchip,rk3568-vdec` 绑定 |
| `0002-rkvdec-vdpu346-variant.diff` | 15008836 | VDPU346 variant、H.264/HEVC 格式与能力 |
| `0003-rkvdec-vdpu381-read-caches.diff` | 15008837 | H.264/HEVC 每帧配置并清空 3 个读缓存 |
| `0004-dts-rk356x-vdpu346.diff` | 15008838 | rk356x SRAM、`vdec`、`vdec_mmu` 节点 |
| `0005-dts-rk356x-vdec-400mhz.diff` | 15008839 | 解码时钟 297 MHz → 400 MHz |

> 早期设计文档记录的是 v3（2026-01）。实际到 2026-11 已有 v6，新增了读缓存配置
> （修复 RK3568 上部分 H.264/HEVC 码流输出错误）和 400 MHz 时钟；本目录采用 v6。

## 本地汇总补丁

按序号顺序 `git apply`。全部基于板级内核 `android17-6.18` 的 `orangepi-3b` 分支。

| 文件 | 内容 |
| --- | --- |
| `0001-media-rkvdec-sync-linux-master.patch` | 用 mainline master 的 rkvdec 目录整体替换 6.18 的旧目录；包含 v6 的 `0002`、`0003` 两个驱动补丁；并附加本地 `vdpu346_rcb_sizes` |
| `0002-media-v4l2-hevc-ext-sps-rps.patch` | 回移 HEVC EXT SPS RPS uAPI 与 v4l2-ctrls 支持（6.18 没有） |
| `0003-arm64-dts-rockchip-rk3568-vdec.patch` | 绑定、`rk356x-base.dtsi` 的 SRAM/vdec/vdec_mmu 节点、板级打开节点 |
| `0004-build-enable-rockchip-vdec.patch` | 内核 fragment、模块清单、KMI 符号白名单 |
| `0005-media-rkvdec-rcb-runtime-pm.patch` | `rkvdec_start_streaming()` 分配 RCB 之前恢复运行时电源（否则写未上电 SRAM → SError） |
| `0006-arm64-dts-rk356x-codec-sram-ram-fallback.patch` | 去掉 `sram@fdcc0000`，RCB 走 RAM（0xfdcc0000 在 RK3566 上不可访问） |
| `0007-media-rkvdec-fix-initial-image-fmt.patch` | 首个 SPS 不再被判为"码流中途改格式"，修复 stateless 控制整体丢失（本次 bring-up 的关键修复） |
| `0008-media-rkvdec-hevc-skip-empty-sps-on-streamon.patch` | STREAMON 时跳过尚未设置的 HEVC SPS（stateless 流程里首个 request 之前 SPS 还是全零，`validate_sps()` 的 `chroma_format_idc != 1` 会让整个 STREAMON 返回 `-EINVAL`） |

### 6.18 → mainline 的适配点

1. `devm_kzalloc_obj()` 在 6.18 不存在，改为 `devm_kzalloc(dev, sizeof(*p), GFP_KERNEL)`
   （`rkvdec.c` 的 probe、`rkvdec-rcb.c` 的 RCB 上下文）。
2. `include/media/v4l2-hevc.h` 在 6.18 不存在，整文件回移。
3. `V4L2_CID_STATELESS_HEVC_EXT_SPS_ST_RPS/LT_RPS`（6.18 只有到 `_ENTRY_POINT_OFFSETS`）：
   回移 uAPI 的两个 CID、两个 `V4L2_CTRL_TYPE_*` 枚举、两个结构体，以及
   `v4l2-ctrls-core.c`/`v4l2-ctrls-defs.c` 中的类型、名称、校验与 `elem_size`。
4. 其余 API（`hw_bitfield.h`、6 参数 `iommu_map()`、`gen_pool_dma_zalloc_align()`、
   `v4l2_m2m_ioctl_stateless_*`）6.18 已具备，无需改动。

### 编译期发现的 6.18 差异（首轮构建）

5. `kzalloc_obj()` 在 6.18 是 `kzalloc_obj(P, GFP)` 两参数，mainline 改成单参数（自动推导
   type）。全部 8 处 `kzalloc_obj(*x)` 改为 `kzalloc(sizeof(*x), GFP_KERNEL)`：
   `rkvdec.c`、`rkvdec-h264.c`、`rkvdec-hevc.c`、`rkvdec-vp9.c`、
   `rkvdec-vdpu381-{h264,hevc}.c`、`rkvdec-vdpu383-{h264,hevc}.c`。
6. `v4l2_m2m_buf_copy_metadata()` 在 6.18 需要第三个参数 `copy_frame_flags`，mainline 删掉了。
   `rkvdec.c` 的调用补 `true`，与 6.18 旧驱动一致（需要把 KEY/B/PFRAME 标志传下去）。

## RCB 修正（本地增量）

`0001` 中新增 `vdpu346_rcb_sizes[]`，替换上游 v6 直接复用 `vdpu381_rcb_sizes[]` 的做法。
依据 RK3568 TRM V1.1 Part2 §10.4.8 Table 10-9（p474–475）：

| RCB | 条件 | 尺寸 |
| --- | --- | --- |
| Inter Row | H.265/H.264/VP9 | 6 × pic_width |
| Recon Row | H.265/H.264 非 MBAFF/VP9 | 3 × pic_width |
| Dblk Row | H.265 / H.264 / VP9 | 9 / 12 / 22 × pic_width |
| Sao Row | H.265 | 4 × pic_width |
| Fbc Row | H.264 / VP9 | 3 / 10 × pic_width |
| Inter Col | H.265/VP9 且有 col tile | 3 × pic_height |
| Filtered Col | H.265 / VP9 有 col tile | 36 / 31 × pic_height |

需要说明两点，避免后续误读：

- TRM 的寄存器章节（p617–p619）里，VDPU346 的 `rcb_base[]` **仍然是 VDPU381 的 10 个槽位**
  （intrar、transdr、transdc、strmdr、interr、interc、dblkr、saor、fbcr、filtc）。
  所谓“没有 STRMD/Transd”指的是 **Table 10-9 的临时缓冲清单不列它们**，不是寄存器不存在。
  因此表中未使用的 `intrar`、`transdc`、`strmdr` 仍按 VDPU381 尺寸分配，硬件不会读。
- H.264 与 HEVC 共用一张 variant 级表，尺寸按两者较大值取：`dblkr` 取 H.264 的 12 × width，
  `filtc col` 取 HEVC 的 36 × height。相比直接复用 VDPU381（22 × width、67 × height）更省 SRAM。

4K 花屏的主因更可能是 v6 `0003` 的读缓存配置（未配置时 RK3568 上部分码流输出错误）
以及 `0005` 的时钟（本树 GPLL 1200 MHz，297 MHz 取整后只有 240 MHz）。RCB 表是正确性对齐，
不是 4K 的唯一前置条件。

## 运行期修正（本地增量）

设备上第一次 STREAMON 直接 Kernel panic（`ccdec_vendor` 触发）：

```text
SError Interrupt on CPU0, code 0x00000000be000011 -- SError
pc : __pi_memset_generic+0x170/0x188
lr : gen_pool_dma_zalloc_algo+0xa0/0xbc
rkvdec_allocate_rcb+0x158/0x238 [rockchip_vdec]
rkvdec_start_streaming+0x60/0xd0 [rockchip_vdec]
vb2_core_streamon -> v4l2_m2m_ioctl_streamon
```

`x22 = 0xfdcc0000` 正是 `0004-dts-rk356x-vdpu346.diff` 里新增的 codec SRAM 基址，
`x19 = 0x3000` 是本次 RCB 分配长度（1080p 的 inter row：6 × 1920 按 4K 对齐）。
即：**STREAMON 时驱动 memset 了一块还没上电的片内 SRAM**。

调用顺序是根因：

| 位置 | 行为 |
| --- | --- |
| `rkvdec.c:1082`（改动前） | `rkvdec_start_streaming()` 直接 `rkvdec_allocate_rcb()`，此前没有任何运行时 PM 调用 |
| `rkvdec.c:1276` | 唯一的 `pm_runtime_resume_and_get()` 在作业路径（`rkvdec_run`），STREAMON 阶段还没走到 |
| `lib/genalloc.c:440` | `gen_pool_dma_zalloc_algo()` 分配成功后对整块做 `memset` |
| arm64 | 对未上电电源域内的 device memory 写入 → 异步外部中止 → `arm64_serror_panic`，不可恢复 |

- `0005-media-rkvdec-rcb-runtime-pm.patch`（已应用）：start/stop_streaming 成对做
  runtime PM 引用，把 RCB 分配挪到域上电之后。上游同样存在此问题，值得单独回馈。
- `0006-arm64-dts-rk356x-codec-sram-ram-fallback.patch`（**已应用**）：0005 之后仍然
  SError，且 `rkvdec_start_streaming` 的符号尺寸变化（`+0x60/0xd0` → `+0x7c/0x168`）
  与 `srcversion` 变化都证明新模块在跑、`pm_runtime_resume_and_get()` 成功返回，
  于是可以判定 **0xfdcc0000 这块区域在 RK3566 上本身不可访问**（不是上电顺序问题）。
  去掉
  `sram@fdcc0000` 与 vdec 的 `sram` 引用，让驱动走自带的 RAM 回退
  （`rkvdec.c:1977` 的 “No sram node, RCB will be stored in RAM” →
  `rkvdec-rcb.c` 的 `dma_alloc_coherent`）。只有 0005 之后仍然 SError 才需要打，
  那说明 0xfdcc0000 在 RK3566 上不可访问，需要另找地址。

## 定位记录（临时打点已全部删除，仅留档）

bring-up 期间在驱动里加过整套 `TAG_RKVDEC` 打点，**现已全部移除**，
源码只剩 0001–0007 的正式改动。以下结论与手段留档，便于以后排查同类问题。

### 已排除的项（证据留档）

| 结论 | 证据 |
| --- | --- |
| 码流确实到达硬件侧缓冲，且是合法 Annex-B | 内核里读到 `src=[00 00 01 65]`（IDR）/`[00 00 01 41]`（非 IDR slice） |
| 不是 IOMMU 翻译问题 | `vdec_mmu` 回读 `DTE_ADDR` 非 0、`STATUS=0x19`（`PAGING_ENABLED|IDLE|REPLAY_EMPTY`），`iommu` 中断计数 0 且无 `Page fault` |
| 不是参数表 / RCB 地址为 0 | 回读 `rlc/decout/errref/rcb0..N` 与写入值一致 |
| 不是解码模式/格式 | `mode=1` = `VDPU381_MODE_H264`，`stride=1920 h=1088` |
| 不是 PM / RCB SRAM | 0005 的 runtime-PM 配对修复 + 0006 的 RAM RCB 已生效 |
| **不是硬件、时钟或厂商寄存器** | 参数修正后 `rd≈1.1MB / wr≈5.3MB`、`work≈1M` 周期，输出 md5 与 ffmpeg 完全一致 |

### 有效手段（值得复用）

1. **AXI 性能计数器**：TRM 的 `Swreg256_debug_perf_latency_ctrl0`(0x0400) bit0
   `sw_axi_perf_work_e` 必须置 1 才会计数，否则 `0x0414/0x0418/0x041c` 恒为 0，
   会误判成"硬件没访问内存"。
2. **`sta_err` / `sta_cabac_error_status`（0x384/0x388）**：只有使能
   `reg024/reg025` 的 `cabac_err_en_*` 后才有意义；Rockchip MPP 对
   RK3588 与非 RK3588 是**分开配置**的（见 `hal_h264d_vdpu34x.c:init_common_regs()`）。
3. **请求控制是否生效**：直接看 `v4l2_ctrl_request_setup()` 的返回值，以及
   `v4l2_ctrl_find()` 拿到的 `p_cur`；`-EBUSY` 时说明整份 stateless 控制
   都没应用（s_ctrl 的返回值会被 `try_or_set_cluster()` 原样带回）。
4. **不要用 `v4l2_ctrl_request_hdl_find()` 做临时诊断**：它不在已编译内核的
   ksymtab 里，只重编模块会导致 `insmod` 报 `ENOENT`（符号未解析）。

## bring-up 修正：首个 SPS 被误判为"输出格式变化"

`rkvdec_s_ctrl()`（`rkvdec.c`）在检测到输出 image_fmt 变化时会调
`vb2_is_busy(capture_vq)`，捕获队列已在 streaming 时返回 `-EBUSY`：

```c
	image_fmt = desc->ops->get_image_fmt(ctx, ctrl);
	if (rkvdec_image_fmt_changed(ctx, image_fmt)) {
		vq = v4l2_m2m_get_vq(ctx->fh.m2m_ctx, V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE);
		if (vb2_is_busy(vq))
			return -EBUSY;
```

而 `ctx->image_fmt` 初值是 `RKVDEC_IMG_FMT_ANY`(0)，且只在该分支内赋值，于是
**第一帧的 SPS 永远被判为"格式变了"** → `v4l2_ctrl_request_setup()` 整份失败
（`try_or_set_cluster()` 把 `s_ctrl` 的返回值原样返回）→ 所有 stateless 控制
（SPS/PPS/decode_params）都停留在全零默认值。

实测症状：`TAG_RKVDEC param w_mbs=1 h_mbs=1 pps_flags=0x0 dec_flags=0x0`，
`req ... st=2 inc=2 setup=-16`，硬件只解 1 个宏块（`rd/wr` 极小、`slcdec=1`、
Y/UV 全空），且 `sta_err/cabac` 全零是因为错误检测未使能。

修正：`rkvdec_image_fmt_changed()` 在 `ctx->image_fmt == RKVDEC_IMG_FMT_ANY`
时返回 false，并在 `rkvdec_s_ctrl()` 里把首次得到的 image_fmt 记录下来
（不触发 `rkvdec_reset_decoded_fmt()`）。真正的码流中途格式切换行为不变。

对应补丁：`0007-media-rkvdec-fix-initial-image-fmt.patch`。

验证：1080p H.264 150 帧，输出与 ffmpeg 参考逐字节一致
（`md5 = 312bc68cae784f6095616c09cdd3eec8`），
`rd≈1.1MB / wr≈5.3MB / work≈1M` 周期。

## 复现

```bash
cd kernel-6.18/common
P=vendor/6xyun/source/patches/kernel/rkvdec-vdpu346
git apply "$P/0001-media-rkvdec-sync-linux-master.patch"
git apply "$P/0002-media-v4l2-hevc-ext-sps-rps.patch"
git apply "$P/0003-arm64-dts-rockchip-rk3568-vdec.patch"
git apply "$P/0004-build-enable-rockchip-vdec.patch"
git apply "$P/0005-media-rkvdec-rcb-runtime-pm.patch"
git apply "$P/0006-arm64-dts-rk356x-codec-sram-ram-fallback.patch"
git apply "$P/0007-media-rkvdec-fix-initial-image-fmt.patch"
git apply "$P/0008-media-rkvdec-hevc-skip-empty-sps-on-streamon.patch"
```

回退：`git checkout -- .` 后删除未跟踪的新文件，或直接在提交前 `git restore`。

## 验证状态

- [x] 七个补丁按顺序 `git apply` 到 `orangepi-3b` 分支成功（0007 本地反向校验通过）
- [x] `openspec validate orangepi-3b-decode-bringup --strict` 通过
- [x] 编译通过（KMI 白名单已按报错补齐，无临时符号）
- [x] 设备加载模块，1080p H.264 150 帧解码完成
- [x] **输出与 ffmpeg 参考逐字节一致**：`md5 = 312bc68cae784f6095616c09cdd3eec8`
- [x] HEVC 1080p Main（60 帧、含 B 帧）：输出与 ffmpeg 逐字节一致，`md5 = fac3d28265787be36c9f189b506f129e`
- [x] HEVC 4K Main（30 帧）：输出与 ffmpeg 逐字节一致，`md5 = e33062fb129a2a70ec89e43f96f95b08`
- [x] HEVC 1080p Main10（60 帧，NV15）：输出与参考 NV15 逐字节一致，`md5 = caa813c35cfaf2172e11ee7629e96b84`
- [x] `v4l2-compliance -d /dev/video1`：基础项 49/49 通过；`-s` 的 MMAP 项因 `requires_requests = true`（vb2 对无 request 的 QBUF 返回 `-EBADR`）不适用于通用 streaming 测试
- [ ] 4K / B 帧 / EOS flush 验证（由维护者执行）
- [ ] HEVC Main10（NV15）验证（由维护者执行）