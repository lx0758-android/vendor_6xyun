# rockchip-drm 补丁：GEM 页限制到 ZONE_DMA32

对应变更：`openspec/changes/orangepi-3b-decode-bringup`（RGA 硬件搬运阶段）。

本目录保存 `drivers/gpu/drm/rockchip/` 的本地增量补丁，不参与 Android 构建，
由维护者在板级内核仓库（`kernel-6.18/common`）执行 `git apply`。

## 背景

RK356x 的 RGA2 内部 MMU 只能寻址 **32 位物理地址**（Rockchip RGA FAQ Q1.9）。
板子带 4GB 以上内存时，minigbm / gralloc 通过 `DRM_ROCKCHIP_GEM_CREATE` 分配的
GEM buffer 会落在 4GB 以上；导入 RGA 时 DMA 层只能走 **swiotlb 弹跳**。

读方向没问题（`dma_map_sg` 会把内容拷进弹跳区），但写方向依赖每帧的
`dma_sync_sgtable_for_cpu` 把弹跳区拷回真实页，而 videobuf2 对
`VB2_MEMORY_DMABUF` 关掉了每帧 DMA sync：

```c
/* drivers/media/common/videobuf2/videobuf2-core.c */
if (q->memory == VB2_MEMORY_DMABUF) {
	vb->skip_cache_sync_on_finish = 1;
	vb->skip_cache_sync_on_prepare = 1;
	return;
}
```

结果是 RGA 照常完成整帧（耗时不变、无报错），但目标 buffer 一个字节都没变。
实测数据（Orange Pi 3B，7.6GB 内存）：

```text
RGA_DST_HEAP=drm rga_m2m_test 1920 1080 300 dmabuf
  q1 pagemap: pages=759 present=759 above4g=759 phys=0x10f004000~0x1a47a5000
  dst untouched (0x5a) ...

# 运行中采样 swiotlb 占用（dst=DRM dumb vs dst=CMA）
dst=DRM : 64 -> 3104   （3040 槽 × 2KB ≈ 6.08MB = 2 个 3.11MB 目标 buffer）
dst=CMA : 64 -> 64
```

CMA 目标一直正常，是因为 CMA 区在 4GB 以下，根本不会弹跳。所谓“页离散导致
RGA 写不进去”是误判：早期观测到的 `0xc9253000~0xc954d000` 是 swiotlb 弹跳槽，
不是真实页。

## 改动

在 `rockchip_gem_get_pages()` 里给 GEM 的 shmem mapping 加上 `__GFP_DMA32`：

```c
struct address_space *mapping = rk_obj->base.filp->f_mapping;

mapping_set_gfp_mask(mapping, mapping_gfp_mask(mapping) | __GFP_DMA32);
rk_obj->pages = drm_gem_get_pages(&rk_obj->base);
```

`drm_gem_get_pages()` 本身就用 `mapping_gfp_mask(mapping)` 分配 shmem 页，并对
`__GFP_DMA32` 有显式检查：

```c
/* Make sure shmem keeps __GFP_DMA32 allocated pages in the
 * correct region during swapin. Note that this requires
 * __GFP_DMA32 to be set in mapping_gfp_mask(inode->i_mapping)
 * ...
 */
BUG_ON(mapping_gfp_constraint(mapping, __GFP_DMA32) &&
	(folio_pfn(folio) >= 0x00100000UL));
```

所以这是 DRM 核心明确支持的用法，不需要绕开 shmem 自己分配页。

## 影响范围

- 只作用于 rockchipdrm 的 GEM 对象（每个对象有独立的 shmem mapping），
  不影响 CMA heap、rkvdec 的 CAPTURE buffer、slab 等。
- GEM 页仍然离散（IOMMU 后端不变），只是全部落在 4GB 以下的 ZONE_DMA32。
- 内存不超过 4GB 的板子上 DMA32 就是全部内存，行为不变。
- 代价：8GB 板上图形 buffer 只能在低 4GB 内分配；UI/视频这类用量（百 MB 级）
  远低于该区域容量。

## 验证

1. 改前（`rga_m2m_test`，目标用 DRM dumb）：

   ```text
   q1 pagemap: ... above4g=759 phys=0x10f004000~0x1a47a5000
   dst untouched (0x5a) ... -> MISMATCH
   ```

2. 改后：

   ```bash
   rga_m2m_test 1920 1080 300 dmabuf                 # CMA→CMA 基线仍 OK
   RGA_DST_HEAP=drm rga_m2m_test 1920 1080 300 dmabuf
   ```

   预期 `above4g=0`、`phys` 全部低于 `0x100000000`，并且 `first-frame content: OK`。

3. Codec2 端：`libRkvdecC2.so` 日志应出现 `copy backend: RGA`；
   4K 播放画面正常，`dumpsys media.codec` 无回退。

## 上游状态

- 该改动是板级/SoC 侧的取舍（为了 32 位 RGA），不是通用修复；
- 更"正确"的长期方向是让 RGA 支持外部 IOMMU（RGA3 才支持），或让 vb2 在
  swiotlb 弹跳时恢复每帧 sync；两者都不适合当前主线 RGA2 路径；
- 若上游后续统一在 vb2 处理 DMABUF 的 swiotlb 场景，本补丁可以撤掉，
  但那样每帧会多一次 3MB/24MB 的弹跳回拷。

---

# 0002：恢复 Rockchip GEM create/map-offset ioctl

对应变更：`orangepi-3b-nv15-direct-scanout`（NV15 零拷贝直出 Phase 1）。

## 背景

minigbm 的 **真实 rockchip 后端**（`DRV_ROCKCHIP`）不是用 `dumb_create`，而是用
Rockchip 下游的 `DRM_IOCTL_ROCKCHIP_GEM_CREATE` 按任意 size 创建 GEM。NV15 的
CAPTURE 缓冲必须使用 rkvdec 的 `bytesperline = 5/4 × width`，并在 YUV 数据后
预留 colmv，无法用 dumb 的 64 字节 pitch 对齐表达。

AOSP 6.18 内核只有 `rockchip_gem_dumb_create()`，因此
`gbm_bo_create(DRM_FORMAT_NV15)` 在 `GEM_CREATE` 阶段返回 `EINVAL`。

该接口是 Rockchip 早期下游 ABI，2020 年曾提交上游但未合入；本补丁只恢复
用户空间需要的最小部分，不改变 GEM 分配语义（仍受 0001 的 DMA32 约束）。

## 改动

- 新增 `include/uapi/drm/rockchip_drm.h`；
- `rockchip_drm_gem.c`：`rockchip_gem_create_ioctl()`、
  `rockchip_gem_map_offset_ioctl()`；
- `rockchip_drm_drv.c`：注册两个 ioctl，flags 为
  `DRM_AUTH | DRM_RENDER_ALLOW`。

## 验证

```bash
# 内核编译并刷入后
/vendor/bin/nv15_scanout_test /dev/dma_heap/default_cma_region /dev/dri/card0 1 gbm
```

预期 `gbm_bo_create(NV15)` 成功，打印 `stride=4800 y_off=0 uv_off=...`。
