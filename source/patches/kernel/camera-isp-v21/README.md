# 相机 ISP v2.1 内核补丁（RK3566 / OV5647）

本目录保存 Orange Pi 3B（RK3566）接入板载 OV5647 MIPI 摄像头所需的内核侧补丁，
对应变更 `openspec/changes/orangepi-3b-camera-isp-bringup`。

目标是让板级 6.18 内核具备 `ov5647 -> rockchip-csi2-dphy1 -> rkisp(v2.1)` 的完整
media 链路，由硬件 ISP 输出 NV12，供 Android camera HAL / rkaiq 使用。

## 来源与基线

- 仓库：`armbian/linux-rockchip`
- 分支：`rk-6.12-rkr1.1`
- 分支提交：`996d72489207eaf9807bab6cc0d4e205b5fac5b9`（2026-11-11）
- 相机 DTS 对照提交：`9b8d2a3c5d0a39303cca5c99ad7fd9545fcd8752`（2024-09-10）
- 对照/回退基线：`orangepi-xunlong/linux-orangepi` 的 `orange-pi-6.1-rk35xx`

选择 6.12 BSP 而不是 6.1 BSP 的原因：

- 6.12 与 6.18 的 V4L2 / media / dma-buf API 差距更小。
- 6.12 分支自带 Orange Pi 3B v1.1/v2.1 的相机 DTS，两版相机节点一致，已核对：
  `ov5647@36`、`csi2_dphy1`、`rkisp`、`rkisp_vir0` 的连线与属性除缩进外相同。
- `rkisp` V21、`videobuf2-cma-sg`、`phy-rockchip-csi2-dphy`、`ov5647` 都在同一分支内，
  版本互相配套。

## 文件清单

### 1. `videobuf2-cma-sg`

| 来源（6.12） | 目标（6.18） | 说明 |
| --- | --- | --- |
| `drivers/media/common/videobuf2/videobuf2-cma-sg.c` | 同名 | ISP 的 dma-buf 后端 |
| `include/media/videobuf2-cma-sg.h` | 同名 | 对应头文件 |
| `drivers/media/common/videobuf2/Kconfig` | 同名 | 增加 `VIDEOBUF2_CMA_SG` |
| `drivers/media/common/videobuf2/Makefile` | 同名 | 增加 `videobuf2-cma-sg.o` |

6.18 的 videobuf2 没有 `VIDEOBUF2_CMA_SG`，只有 `DMA_CONTIG` / `DMA_SG` / `VMALLOC`；
不能直接用 `VIDEOBUF2_DMA_CONTIG` 替换，ISP 驱动按 cma-sg 的 `vb2_mem_ops` 使用。

### 2. `rkisp` v2.1

| 来源（6.12） | 目标（6.18） | 说明 |
| --- | --- | --- |
| `drivers/media/platform/rockchip/isp/`（94 个文件） | 同名目录 | 整体回移；只启用 V21 编译分支 |
| `drivers/media/platform/rockchip/Kconfig` | 同名 | 增加 `source ".../isp/Kconfig"` |
| `drivers/media/platform/rockchip/Makefile` | 同名 | 增加 `obj-y += isp/` |

目录内自带 `version.h`、`vpsl_reg.h`、`isp_vicap.h`，不需要额外生成。

V21 实际参与编译的对象（`isp/Makefile`）：

```text
video_rkisp-objs += hw.o dev.o rkisp.o regs.o common.o isp_stats.o isp_params.o \
                    capture.o dmarx.o csi.o procfs.o
video_rkisp-$(CONFIG_VIDEO_ROCKCHIP_ISP_VERSION_V21) += \
                    isp_stats_v21.o isp_params_v21.o capture_v21.o
```

其余 `v1x/v20/v30/v32/v33/v35/v39` 源文件随目录保留，但不会编译；公共文件会
无条件包含各版本的 `isp_params_v*.h` / `isp_stats_v*.h`，因此头文件不能删。

### 3. `phy-rockchip-csi2-dphy`

| 来源（6.12） | 目标（6.18） |
| --- | --- |
| `drivers/phy/rockchip/phy-rockchip-csi2-dphy.c` | 同名 |
| `drivers/phy/rockchip/phy-rockchip-csi2-dphy-hw.c` | 同名 |
| `drivers/phy/rockchip/phy-rockchip-csi2-dphy-common.h` | 同名 |
| `drivers/phy/rockchip/Kconfig` | 增加 `PHY_ROCKCHIP_CSI2_DPHY` |
| `drivers/phy/rockchip/Makefile` | 增加 `phy-rockchip-csi2-dphy*.o` |

6.18 现有的 `phy-rockchip-inno-csidphy.c`（`rockchip,rk3568-csi-dphy`）是给 mainline
`rkisp1` 用的，与 vendor `rkisp` 的 split mode 不兼容，不能复用。

### 4. OV5647 传感器驱动

| 来源 | 目标（6.18） |
| --- | --- |
| `orangepi-xunlong/linux-orangepi` 的 `orange-pi-6.1-rk35xx`：`drivers/media/i2c/ov5647.c` | 整体替换同名文件 |

注意：6.12 分支的 `ov5647.c` 缺少 `V4L2_CID_LINK_FREQ` 控制，导致 DPHY `csi2_dphy_get_sensor_data_rate()` 返回 `-EPIPE`，`STREAMON` 直接失败。因此 sensor 驱动取 6.1 分支版本，它带完整的 link-freq 菜单、模式表与 `RKMODULE_GET_MODULE_INFO`。

6.18 的 `ov5647.c` 是 mainline 精简驱动，不实现 `RKMODULE_GET_MODULE_INFO`，
rkaiq / camera HAL 读不到 module/lens/facing。vendor 驱动与 Rockchip ISP 栈配套，
因此整体替换；mainline 只作为寄存器/模式表对照，不再保留。

### 5. 必要的 UAPI / SoC 头文件

| 来源（6.12） | 目标（6.18） | 被谁使用 |
| --- | --- | --- |
| `include/uapi/linux/rk-camera-module.h` | 同名 | `ov5647.c`、ISP `dev.c` |
| `include/uapi/linux/rk-preisp.h` | 同名 | `isp_params_v21.c` |
| `include/uapi/linux/rk-isp21-config.h` | 同名 | `isp/version.h`、`capture_v21.c` |
| `include/soc/rockchip/rockchip_iommu.h` | 同名（0002 新增，0009 配套实现） | `hw.c` |
| `include/soc/rockchip/rockchip-system-status.h` | 同名 | `dev.c` |
| `include/dt-bindings/soc/rockchip-system-status.h` | 同名 | 上一行的 `SYS_STATUS_ISP` |

6.18 已有 `include/uapi/linux/rkisp1-config.h`，那是 mainline `rkisp1` 的 UAPI，
与 vendor `rkisp` 不冲突，保留不动。

### 6. 设备树

| 文件 | 改动 |
| --- | --- |
| `arch/arm64/boot/dts/rockchip/rk356x-base.dtsi` | 新增 `rkisp@fdff0000`、`rkisp_mmu@fdff1a00`、`rkisp_vir0`；新增 `csi2_dphy_hw`、`csi2_dphy0/1/2`；mainline `csi_dphy@fe870000` 保持 `disabled` |
| `arch/arm64/boot/dts/rockchip/rk3566-orangepi-3b.dtsi` | 新增 `ext_cam_ov5647_clk`、`ov5647@36`、`csi2_dphy1`/`rkisp`/`rkisp_vir0` 的 endpoint 连线与 `okay` 状态 |

两版原理图（v1.1 / v2.1）的 CAM1 完全一致，因此只改共享 dtsi，不按版本拆分。

### 7. 构建开关

| 文件 | 改动 |
| --- | --- |
| `arch/arm64/configs/orangepi3b_pre_defconfig.fragment` | 增加 `CONFIG_VIDEO_ROCKCHIP_ISP=m`、`CONFIG_VIDEO_ROCKCHIP_ISP_VERSION_V21=y`、`CONFIG_PHY_ROCKCHIP_CSI2_DPHY=m`、`CONFIG_VIDEO_OV5647=m` |
| `BUILD.bazel` | `_ORANGEPI3B_MODULE_OUTS` 增加 `video_rkisp.ko`、`ov5647.ko`、`videobuf2-cma-sg.ko`、`phy-rockchip-csi2-dphy.ko`、`phy-rockchip-csi2-dphy-hw.ko` |
| `gki/aarch64/symbols/6xyun` | 按编译后的 `modpost` 报告补充白名单符号 |

## 补丁文件

| 文件 | 内容 |
| --- | --- |
| `0001-media-videobuf2-add-cma-sg.patch` | 新增 `videobuf2-cma-sg` 实现、头文件、Kconfig/Makefile |
| `0002-media-add-rockchip-camera-uapi.patch` | 新增 `rk-camera-module`、`rk-preisp`、各版本 ISP UAPI、`rk-video-format`、`rk_sdmmc`、iommu/system-status 兼容头 |
| `0003-media-rockchip-add-rkisp-v21.patch` | 整体回移 `drivers/media/platform/rockchip/isp/`，并挂到 media platform 的 Kconfig/Makefile |
| `0004-phy-rockchip-add-csi2-dphy.patch` | 新增 vendor CSI2 D-PHY 驱动与 Kconfig/Makefile |
| `0005-media-i2c-ov5647-rockchip.patch` | 用 vendor 驱动整体替换 mainline `ov5647.c` |
| `0006-arm64-dts-rockchip-camera.patch` | SoC DTS 增加 rkisp/DPHY 节点，板级共享 dtsi 增加 OV5647 与链路 |
| `0007-build-enable-camera.patch` | 内核 fragment、模块清单 |
| `0008-media-enable-hantro-jpeg.patch` | 启用 RK3566 独立 Hantro JPEG 编码器（`CONFIG_VIDEO_HANTRO*` + `hantro.ko` 模块清单），供自研 HAL 走 V4L2 硬件 JPEG |
| `0009-media-iommu-add-rockchip-vendor-extensions.patch` | 在 6.18 `rockchip-iommu.c` 补齐 `rockchip_iommu_*` 导出扩展，供 rkisp 启用 IOMMU |
| `0010-videobuf2-cma-sg-use-pages-when-iommu.patch` | IOMMU 模式下 `vb2_cma_sg` 改走散页 + IOMMU 映射，不再占用 CMA |
| `0011-media-rkisp-refresh-pipeline-on-sensor-mode-change.patch` | 传感器模式切换（5MP↔1080p）时在 start_streaming / MP S_FMT 前刷新 ISP 输入/裁剪/path 默认格式，避免尺寸被 clamp 或不出流 |
| `0012-media-rga-honor-dmabuf-data-offset.patch` | RGA 在 NV12 单平面 DMABUF 上使用 `data_offset` 作为 UV 平面偏移，支持 gralloc 带高度对齐/UV 偏移的布局 |
| `0013-media-videobuf2-honor-capture-dmabuf-data-offset.patch` | vb2 多平面 CAPTURE 类型 DMABUF 也透传用户态 `data_offset`，使 rkisp/RGA 能按 gralloc 对齐后的 UV 偏移直写（1080 对齐到 1088） |

`0003` 约 4 MB，因为整体包含 vendor ISP 目录；只编译 V21 分支。

## 6.12 → 6.18 差异与适配

### 已确认兼容

| 接口 | 结论 |
| --- | --- |
| `dma_buf_attach(dmabuf, dev)` | 6.18 仍为 2 参数 |
| `dma_buf_map_attachment_unlocked()` / `dma_buf_unmap_attachment_unlocked()` | 6.18 存在 |
| `dma_buf_vmap_unlocked()` / `dma_buf_vunmap_unlocked()` | 6.18 存在 |
| `of_graph_get_remote_node()` | 6.18 存在 |
| `v4l2_subdev` state API | vendor 驱动未使用，无需适配 |
| `devm_kzalloc_obj()` | vendor 驱动未使用 |
| `vb2_dma_sg_memops` / `vb2_dma_contig_memops` | 6.18 存在 |

### 必须修改

1. **`CONFIG_CPU_RK3568` 不存在**
   6.18 只有 `ARCH_ROCKCHIP`，没有 vendor 的 `CPU_RK3568`。`isp/Kconfig` 的
   `VIDEO_ROCKCHIP_ISP_VERSION_V21` 改为 `depends on ARCH_ROCKCHIP`，由产品
   fragment 显式 `=y`，避免在其它 Rockchip 平台误开。

2. **`VIDEOBUF2_CMA_SG` 不存在**
   新增配置项与实现，见文件清单第 1 节。

3. **`rockchip_iommu_*` 辅助函数不存在**
   6.18 的 `rockchip-iommu.c` 没有 vendor 的 `rockchip_iommu_enable/disable/
   mask_irq/unmask_irq/is_enabled/force_reset/pagefault_done/get_iommu_base`。
   0009 在 6.18 主线 `rockchip-iommu.c` 上补齐这些导出函数（复用现有的 stall/
   reset/disable 内部实现，并跟踪 `iommu_enabled` 状态），0002 的
   `include/soc/rockchip/rockchip_iommu.h` 恢复真实声明（不再走 inline fallback）。
   打开 `rkisp_mmu` 后 `is_dma_contig=false`：0010 让 `vb2_cma_sg` 的
   `alloc_compacted` 走散页分配 + `dma_map_sgtable`，由 IOMMU 映射成连续 IOVA，
   不再占用 CMA。

4. **`rockchip_set_system_status()` / `clear` 不存在**
   `include/soc/rockchip/rockchip-system-status.h` 依赖
   `CONFIG_ROCKCHIP_SYSTEM_MONITOR`，6.18 没有该驱动，走 inline fallback（空操作）。
   需同时补 `include/dt-bindings/soc/rockchip-system-status.h` 提供 `SYS_STATUS_ISP`。

5. **`csi_dphy@fe870000` 地址冲突**
   6.18 的 mainline `csi_dphy` 与 vendor `csi2_dphy_hw` 都映射 `0xfe870000`。
   mainline 节点保持 `disabled`，由 vendor 节点接管；不要同时启用。

6. **`rkisp` / `rkisp_mmu` / `rkisp_vir0` 节点缺失**
   6.18 的 `rk356x-base.dtsi` 没有这些节点，需按 6.12 `rk356x.dtsi` 新增，
   包括 `power-domains = <&power RK3568_PD_VI>`、`interrupt-names`、`iommus`、
   `rockchip,iq-feature`。`RK3568_PD_VI` 在 6.18 已存在。

7. **KMI 符号白名单**
   6.18 已导出但不在板级 KMI 白名单、模块链接时被隐藏的符号，首轮已补入
   `gki/aarch64/symbols/6xyun`：
   `fwnode_get_parent`、`fwnode_graph_get_remote_port_parent`、`v4l2_querymenu`、
   `video_device_pipeline_start`。后续若 `modpost` 继续报 undefined，按同样方式追加。

8. **`rk_dma_heap` 不存在**
   6.12 的 `videobuf2-cma-sg` 优先使用 Rockchip 私有 `rk_dma_heap`
   （`rk-system-heap` / `rk-dma-heap-cma`），6.18 没有这套实现。ISP 每帧只编程一个
   DMA 起始地址，要求整帧连续，因此回移时 `alloc_compacted` 也改为 `cma_alloc()`，
   不使用逐页 `alloc_pages()`；否则采集缓冲会是全零。

9. **`devm_reset_control_array_get()` 参数变化**
   6.18 改为 `(dev, enum reset_control_flags)`，调用处由 `(dev, false, false)`
   改为 `(dev, RESET_CONTROL_EXCLUSIVE)`。

10. **`MODULE_IMPORT_NS` 参数改为字符串**
    6.18 要求 `MODULE_IMPORT_NS("DMA_BUF")`，token 形式会展开成未声明标识符。

11. **`v4l2_async_notifier_clr_unready_dev()` 已删除**
    6.18 没有对应实现，vendor 的 `clr_unready_dev` 模块参数改为空操作，保留参数名
    以免用户态工具写参数时报错。

12. **6.12 的 `ov5647.c` 缺 `V4L2_CID_LINK_FREQ`**
    `csi2_dphy_get_sensor_data_rate()` 找不到该控制时返回 `-EPIPE`，表现为
    `STREAMON returned -1 (Broken pipe)`。sensor 驱动改用 6.1 分支版本，该版本
    带 link-freq 菜单并会在切换模式时更新。

13. **6.1 `ov5647.c` 的 6.18 API 适配**
    - `i2c_driver.probe` 改为单参数 `(struct i2c_client *)`；
    - `v4l2_subdev_get_try_format/crop()` 改为 `v4l2_subdev_state_get_format/crop()`；
    - `g_frame_interval` 从 `video_ops` 移到 `pad_ops`，并增加 `sd_state` 参数。

## 应用顺序

```bash
cd kernel-6.18
git am /path/to/0001-*.patch
git am /path/to/0002-*.patch
...
```

或按 `vendor/6xyun/source/patches/README.md` 的约定用 `git apply`。
补丁不参与 Android 构建，`repo sync` 后的钩子不会自动重放内核补丁。

## 验证

1. 内核配置：
   ```bash
   grep -E "VIDEO_ROCKCHIP_ISP|PHY_ROCKCHIP_CSI2_DPHY|VIDEO_OV5647|VIDEOBUF2_CMA_SG" \
       out/orangepi3b/dist/.config
   ```
2. 模块产物：`video_rkisp.ko`、`phy-rockchip-csi2-dphy.ko`、`ov5647.ko`、
   `videobuf2-cma-sg.ko`。
3. 加载后拓扑：
   ```bash
   media-ctl -p
   # 期望：ov5647 -> rockchip-csi2-dphy1 -> rkisp，链路 ENABLED
   ```
4. 出流：
   ```bash
   v4l2-ctl -d /dev/video0 --set-fmt-video=width=1920,height=1080,pixelformat=NV12 \
       --stream-mmap=3 --stream-count=1 --stream-to=/tmp/frame.nv12
   ```

## 回退方法

```bash
cd kernel-6.18
git checkout -- .
git clean -fd -- drivers/media/platform/rockchip/isp \
    drivers/media/common/videobuf2/videobuf2-cma-sg.c \
    drivers/phy/rockchip/phy-rockchip-csi2-dphy.c \
    drivers/phy/rockchip/phy-rockchip-csi2-dphy-hw.c \
    drivers/phy/rockchip/phy-rockchip-csi2-dphy-common.h \
    drivers/phy/rockchip/phy-rockchip-samsung-dcphy.h \
    include/media/videobuf2-cma-sg.h include/uapi/linux/rk-*.h \
    include/uapi/linux/rkcif-config.h include/linux/soc/rockchip/rk_sdmmc.h \
    include/soc/rockchip/rockchip_iommu.h \
    include/soc/rockchip/rockchip-system-status.h \
    include/dt-bindings/soc/rockchip-system-status.h
```

或直接 `repo sync -c -d --force-checkout` 丢弃未提交修改。回退后重新构建 boot/vendor。

## 验证状态（内核阶段）

| 项目 | 结果 |
| --- | --- |
| 模块加载 | `video_rkisp`、`phy-rockchip-csi2-dphy`、`phy-rockchip-csi2-dphy-hw`、`ov5647`、`videobuf2-cma-sg` 均加载 |
| 拓扑 | `ov5647 -> rockchip-csi2-dphy1 -> rkisp-csi-subdev -> rkisp_mainpath`，链路 ENABLED |
| 1080p30 | 1800 帧 / 59.5 s，实测 30.62 fps |
| 5MP | 2592x1944 NV12，`Size Image 7558272`，帧内有真实图像 |
| 边界 | `8192x8192` 协商为 `2592x1944`，无 PIC_SIZE_ERROR、无停流超时 |
| 反复启停 | 10 轮 1080p/5MP 切换，无 oops/panic/IOMMU 错误 |
| HDR | sensor 控制无 HDR 项，链路为 linear only |
| 硬件 JPEG | Hantro `/dev/video14`（rockchip,rk3568-vepu-enc），capture `JPEG`、output `YM12/NM12` |
| 首帧 | 第 0 帧为 dummy 平场，第 1 帧起为真实图像 |
| 画面亮度 | 无 3A 时 Y 均值约 11，偏暗；AE/AWB/AGC 待 rkaiq_3A_server |

## 已知限制

- 首轮以“能编译、能 probe、能抓帧”为退出标准，不追求全部画质调优。
- `rkisp_mmu` 已启用、`rkisp` 带 `iommus`，ISP 走 IOMMU 映射（散页 buffer 经 IOMMU 成连续 IOVA，不占 CMA）。
- `iommu_data_ops_v2` 的页表分配使用 `GFP_DMA32`：8GB 板上 `GFP_KERNEL` 可能把 DTE/PTE 分配到 4GB 以上，导致 IOMMU DTE fetch BUS_ERROR。
- 传感器模式切换由 HAL 通过 `/dev/v4l-subdev*`（ov5647）S_FMT 完成；rkisp 在 start_streaming / MP S_FMT 前按 sensor 当前格式刷新 pipeline（0011），rkaiq server 在 STREAM_START 后读取实际 sensor 分辨率重新 prepare，并按 1080p=30fps / 5MP=15fps 固定 AE 帧率。
- 回退：`&rkisp_mmu { status = "disabled"; }` 并移除 `&rkisp { iommus = <&rkisp_mmu>; }` 即回到 CMA 连续路径（`is_dma_contig=true`）。
- `rkisp_mmu` 与 `rkisp` 同在 `0xfdff0000` 窗口：iommu 先 probe 占用 `0xfdff1a00`，rkisp 的 `devm_ioremap_resource` 返回 `-EBUSY` 后走驱动内 `devm_ioremap` 回退，属预期行为。
- `rkisp` 首帧写入 dummy buffer，抓单帧可能得到平场，验收至少抓 2 帧。
- 只启用 ISP V21；其它 ISP 版本的源码随目录保留但不编译。
- 720p60、HDR、4K、双摄不在本补丁范围内。
