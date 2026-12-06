# VOP2 NV15 直出探针

验证 RK3566 的 VOP2 Esmart 平面能否直接扫描 **NV15（packed 10bit）** 并缩放到
当前显示模式。这是“4K Main10 零拷贝直出”的前置条件，不涉及 Android 图形栈。

## 依据

- `rockchip_vop2_reg.c` 的 `formats_rk356x_esmart[]` 包含 `DRM_FORMAT_NV15`；
- `rockchip_drm_vop2.c` 把 `DRM_FORMAT_NV15` 映射为 `VOP2_FMT_YUV420SP_10`；
- Esmart 平面的 `max_downscale_factor = 8`，4K → 800×480 在范围内。

## 构建与运行

```bash
m nv15_scanout_test
adb push out/target/product/orangepi_3b/vendor/bin/nv15_scanout_test /data/local/tmp/
```

> **必须从 `/vendor/bin` 运行**（或把二进制放到 `/vendor/bin` 后执行）。
> 直接运行 `/data/local/tmp/nv15_scanout_test` 时，动态链接器会用默认命名空间，
> 加载的是旧的 `/system/lib64/libgbm.so`，其中没有 NV15 注册；探针会打印
> `libgbm 实际加载：/system/lib64/libgbm.so`。
>
> 推荐直接刷入包含本模块的 vendor 镜像，然后执行
> `/vendor/bin/nv15_scanout_test`。临时验证也可以：
>
> ```bash
> adb root && adb remount
> adb push out/target/product/orangepi_3b/vendor/bin/nv15_scanout_test /vendor/bin/
> adb shell /vendor/bin/nv15_scanout_test
> ```
>
> 修改过 minigbm 后，还需确保 `/vendor/lib64/libgbm.so` 也是新版本
> （刷 vendor 镜像，或推送到 `/vendor/lib64/`）。

两种源帧分配方式：

- 默认：`/dev/dma_heap/default_cma_region` 直接分配，只验证 VOP2 扫描；
- `gbm`（第 5 个参数）：用 minigbm 分配 NV15 GEM，验证 gralloc 的
  stride / Y-UV 偏移 / 平面布局，这是 Phase 1 的布局校验入口。

```bash
# 默认 dma-heap
/vendor/bin/nv15_scanout_test
# 强制 VP1，并用 minigbm 分配 NV15
/vendor/bin/nv15_scanout_test /dev/dma_heap/default_cma_region /dev/dri/card0 1 gbm
```

运行前释放 DRM master（否则打开 card 后 SetCrtc/SetPlane 会失败）：

```bash
stop surfaceflinger
stop vendor.hwcomposer-3      # 以设备上实际的 composer 服务名为准
/vendor/bin/nv15_scanout_test
start vendor.hwcomposer-3
start surfaceflinger
```

如果面板背光被关掉，可临时把亮度拉到最大（路径以板级配置为准）：

```bash
echo 255 > /sys/class/backlight/*/brightness
```

## 预期输出与画面

```text
connector=... crtc=... mode=... 800x480
plane=... 支持 NV15
源帧 3840x2160 stride=4800 size=15552000
NV15 已上屏（3840x2160 -> 800x480），保持 10 秒...
```

gbm 模式会多一行：

```text
gbm NV15: stride=4800 y_off=0 uv_off=10368000（minigbm 分配）
```

其中 4K 的 `uv_off` 应等于 `stride × height`（4800×2160 = 10368000）；
不得出现 64 字节 stride/高度对齐导致的 pitch 或 UV 偏移漂移
（stride 必须是 4800，高度必须是驱动报告的 2160）。

画面应为 **128×128 棋盘格**，左半/上半区域灰阶交替，色度区域有轻微彩条；
整屏应铺满、无偏移、无行错位。

## 判读

| 现象 | 含义 |
|---|---|
| 棋盘格正常铺满 | VOP2 NV15 扫描 + 缩放成立，可以继续做 gralloc/HWC 接线 |
| 花屏/斜纹 | 平面 stride/offset 或格式打包与 VOP2 期望不一致 |
| `drmModeAddFB2(NV15) failed` | 内核/平面不接受该格式，检查 VOP2 变体与 fourcc |
| `drmModeSetPlane failed: EINVAL` | 缩放比/尺寸超出该平面限制 |
| 黑屏但日志成功 | 背光未开，或该平面被主平面遮挡（需要检查 z-order） |

## 注意

- 本程序只做硬件可行性验证，不是产品代码；
- NV15 数据按 **4 个 10bit 分量顺序位流打包进 5 字节** 生成（与 rkvdec 输出一致）；
- 探针通过后，零拷贝仍有平台接线工作：minigbm 注册 NV15、C2 用 Surface 块作为解码
  CAPTURE、HWC 允许 NV15 overlay。范围见 OpenSpec change
  `orangepi-3b-nv15-direct-scanout`。
- 后续实测确认：vdec 在 IOMMU 后面，`vb2_dma_contig` 检查 `sg_dma_address`，**非连续
  GEM 也能直接作为 CAPTURE**，不需要 `capture_sg` 或 CMA gralloc。
