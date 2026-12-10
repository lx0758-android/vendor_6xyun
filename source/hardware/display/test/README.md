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

---

# AFBC 直出探针（afbc_scanout_test）

验证"GPU 写 AFBC → VOP2 直接扫描"这条通路，对应 OpenSpec change
`orangepi-3b-afbc-bringup` 的 Phase C。

## 依据

- 内核：`rockchip_vop2_reg.c` 里 RK3566 的 Cluster0/1 声明 `format_modifiers_afbc`
  （`16x16 | SPARSE | YTR`），且 RK3568 的 Cluster 窗口只接受 AFBC、不接受线性
  （`rockchip_drm_vop2.c` 的 `vop2_mod_supported`）；
- GPU：Mesa Panfrost 的 `pan_format.h` 广告同一组 modifier，且 RGB AFBC 不是
  `external_only`，可以作为渲染目标；
- 分配：minigbm rockchip 后端的 `afbc_bo_from_format()` 已经实现单平面 AFBC 布局，
  宽度上限 2560。

探针只依赖这些既有能力，不改任何系统组件。

## 构建与运行

探针在 `PRODUCT_PACKAGES_DEBUG` 中，只有 debug 变体才会安装；`m vendorimage`
会把它带进 vendor 镜像的 `/vendor/bin`。

```bash
m afbc_scanout_test     # 只编二进制
m vendorimage           # 带进 vendor 镜像（debug 变体）
```

临时验证也可以推送到 `/vendor/bin`（必须落在 vendor 分区）：

```bash
adb root && adb remount
adb push out/target/product/orangepi_3b/vendor/bin/afbc_scanout_test /vendor/bin/
```

> 必须从 `/vendor/bin` 运行：程序链接 LLNDK 的 `libEGL`/`libGLESv2` 与 vendor 的
> `libgbm`，从 `/data/local/tmp` 启动会落到 system 命名空间、加载不到
> `/vendor/lib64/egl/libEGL_mesa.so`。

> 分区归属：本探针以 `vendor: true` 只编进 vendor 镜像（落 `/vendor/bin`）。
> 后续 A1 阶段改动同样只影响 vendor 分区：`libgbm`/`gralloc.minigbm` 是 vendor
> 模块，`drm_hwcomposer` 以 vendor APEX 交付；system 分区保持不变。

运行前释放 DRM master 并点亮背光（`--no-scanout` 不需要停服务）：

```bash
stop surfaceflinger
stop vendor.hwcomposer-3        # 以设备实际服务名为准
echo 255 > /sys/class/backlight/*/brightness
/vendor/bin/afbc_scanout_test
start vendor.hwcomposer-3
start surfaceflinger
```

常用参数：

```bash
/vendor/bin/afbc_scanout_test                    # 1280x720 AFBC，线性主平面 + AFBC overlay
/vendor/bin/afbc_scanout_test --cluster-only     # 原子提交，只开 AFBC 平面（验证无主平面路径）
/vendor/bin/afbc_scanout_test --no-scanout       # 不停 SF，只验证 G0/G1/G3（远程快速自查）
/vendor/bin/afbc_scanout_test --policy           # 只跑 gralloc 准入矩阵（不需要停 SF）
/vendor/bin/afbc_scanout_test --width 1276       # 4 对齐、非 16 对齐（看边缘块）
/vendor/bin/afbc_scanout_test --width 1278       # 非 4 对齐（当前内核会静默裁剪，预期右边缘异常）
/vendor/bin/afbc_scanout_test --linear           # 线性基线对照
/vendor/bin/afbc_scanout_test --format argb8888  # 换 fourcc 看 R/B 通道
/vendor/bin/afbc_scanout_test --format rgb565    # 非 8888 自动 AFBC 已关闭，仅作显式 --modifier 实验
```

`--no-scanout` 不打开显示提交，只做"分配 → GPU 写入/读回 → AddFB + 读回内核
modifier"，所以**不需要停 SurfaceFlinger**，适合远程先跑一轮拿到 G0/G1/G3 结论。

`--policy` 走 minigbm 的 `gbm_bo_create()`（也就是 Android gralloc 实际使用的
backend 入口），按 usage 断言 modifier，输出形如：

```text
RESULT POLICY app-window 0x25   fmt=AB24 stride=3200 modifier=0x0800000000000051 expect=afbc   -> pass
RESULT POLICY client-target 0x24 fmt=AB24 stride=3200 modifier=0x0800000000000051 expect=afbc   -> pass
RESULT POLICY sw-read 0x224     fmt=AB24 stride=3200 modifier=0x0000000000000000 expect=linear -> pass
RESULT POLICY narrow 15px       fmt=AB24 stride=64   modifier=0x0000000000000000 expect=linear -> pass
RESULT POLICY wide 2600px       fmt=AB24 stride=10432 modifier=0x0000000000000000 expect=linear -> pass
RESULT POLICY rgb565 auto-off   fmt=RG16 stride=1600 modifier=0x0000000000000000 expect=linear -> pass
RESULT POLICY rgb888 auto-off   fmt=BG24 stride=2400 modifier=0x0000000000000000 expect=linear -> pass
RESULT POLICY abgr2101010 auto-off  fmt=AB30 stride=3200 modifier=0x0000000000000000 expect=linear -> pass
RESULT POLICY xbgr2101010 auto-off  fmt=XB30 stride=3200 modifier=0x0000000000000000 expect=linear -> pass
RESULT POLICY rgb565 sw-read    fmt=RG16 stride=1600 modifier=0x0000000000000000 expect=linear -> pass
RESULT POLICY SUMMARY=pass（0 项失败）
```

### 已知限制：非 8888 的 RGB AFBC

minigbm 的 `afbc_bo_from_format()` 已按 bpp 泛化（2/3/4bpp），但 2026-12-08 在
RK3566 + Panfrost + VOP2 上实测：

| 格式 | GPU 写入/自检 | VOP2 扫描 |
| --- | --- | --- |
| ABGR/XRGB8888 | pass | 正常（已验证） |
| RGB565 | pass | 花屏 |
| BGR888 | pass | 上下颠倒 |
| ABGR2101010 | pass | 上下颠倒 |
| XBGR2101010 | FBO 不完整（`0x8cd6`） | 无法提交 |

结论：Mesa 的写入布局与 VOP2 的 16/24/10-bit AFBC 解码尚未对齐，自动准入只保留
8888 族；探针仍可用 `--modifier 0x0800000000000051 --format rgb565` 做硬件实验。

这是 A1/A2 准入的自动判据，不需要屏幕、不需要停 SF，也不会改动显示状态。

## 输出与判读

程序把结论打成可 grep 的行：

```text
RESULT G0 AFBC_MODIFIER=yes|no
RESULT G1 ALLOC_AFBC=pass|linear
RESULT G1 GPU_IMPORT_AFBC=pass|fail
RESULT G1 ADDFB=pass|fail
RESULT G3 GPU_WRITE_AFBC=pass|fail（N 处不匹配）
RESULT G2 SCANOUT=pass|fail        # 或 CLUSTER_ONLY=pass|fail
```

| 结果 | 含义与下一步 |
|---|---|
| `G0=no` 但 `G1 ADDFB=pass` | 驱动能扫描但 GPU 未 advertise，接入要以 G1/G3 实测为准，HWC 侧不能只信 `IN_FORMATS` |
| `G1 ALLOC_AFBC=linear` | libgbm 没启用 rockchip 后端或宽度超限，先刷包含 AFBC 代码的 vendor 镜像 |
| `G1 GPU_IMPORT_AFBC=fail` | Panfrost 不接受该 modifier/布局，检查 `/vendor/lib64/egl` 是否为 Mesa Panfrost |
| `G3` 有 MISMATCH 且颜色整体互换 | R/B 通道问题，检查 fourcc 与驱动的 RB_SWAP 处理 |
| `G3` 仅右边缘错 | 源宽非 16 对齐时的边缘块/尺寸计算问题 |
| `G2 SCANOUT=fail` | 平面不接受该提交，结合 `select_plane` 打印的 `IN_FORMATS` 判断 |
| `G2 CLUSTER_ONLY=fail` | 硬件/驱动不支持"无主平面"出图，接入时底层 AFBC 需回退 GPU 合成 |

画面自检：左下=红、右下=绿、左上=蓝、右上=白，左下角有 16×16 品红小方块；
右边缘不得缺列或串色。

## 远程判读（看不到屏幕时）

先给结论：**日志能证明到"缓冲内容正确 + 显示通路已按 AFBC 配置"，但无法证明面板像素**
——VOP2 如果真的解错了 AFBC（例如 body 偏移规则不一致），只会在屏幕上体现，任何
KMS/GPU 侧的状态都是"配置正确"。

探针为此补了三类可自动判定项：

| 输出 | 证明了什么 |
|---|---|
| `G3 GPU_WRITE_AFBC=pass` | Panfrost 能按该 modifier 写入，且 GPU 自己读回的内容与预期图案逐点一致（四象限 + 方向标记 + 最右列） |
| `G1 KERNEL_FB_MODIFIER=pass` | 内核存的 framebuffer modifier 与请求一致，AHB/FB 没有被静默降级成线性 |
| `G2 KERNEL_AFBC_STATE / KERNEL_SRC / KERNEL_PITCH` | VOP2 平面状态里确实带 `[AFBC]`，源矩形与 pitch 和分配结果一致（驱动把 AFBC 编解码路径真正打开了） |
| `G2 SCANOUT=pass` / `CLUSTER_ONLY=pass` | 提交被内核接受（含"无主平面"路径），没有 EINVAL/挂起 |

配套的人工命令（都能远程执行）：

```bash
adb shell cat /sys/kernel/debug/dri/*/vop2/summary      # 平面状态，format 行应带 [AFBC]
adb shell cat /sys/kernel/debug/dri/*/vop2/active_regs  # 寄存器快照（含 CLUSTER 段）
adb shell dmesg | grep -iE 'iommu|vop2|afbc|rockchip-drm'
```

`summary` 里应能看到类似：

```text
Cluster0-win0: ACTIVE
        format: AR24[AFBC] glb_alpha[0x0]
        src: pos[0, 0] rect[1280 x 720]
        buf[0]: addr: ... pitch: 2048 offset: 0
```

如果希望**像素级**远程确认，本板目前没有可用路径：RK3566 的 VOP2 驱动没有实现
writeback（`drivers/gpu/drm/rockchip` 里没有 WB 对象），无法把扫描输出抓回内存。
可行替代只有：HDMI 采集卡（把 HDMI 接到采集设备后用 ffmpeg 抓一帧比对颜色）、
或现场有人看一眼。上游已有 RK356x + Panfrost + VOP2 AFBC 的实测记录，加上本探针的
G1/G3/KERNEL_* 全部通过时，风险主要落在"驱动 advertise 与实际解码不一致"这类小概率
情况，可以接受后进入实现，再用真实界面回归兜底。

## 平台事实（实测）

- RK3566 只注册 **3 个平面**：Smart0 / Esmart0（primary，各自只绑一个 VP）+
  Cluster0（overlay，两个 VP 都可用）。Smart1 / Esmart1 / Cluster1 被
  `vop2_is_mirror_win()` 判为 mirror 窗口，不单独暴露。
- 本板 DSI 挂在 **VP1**（Esmart0 是它的主平面），VP0 的 Smart0 没有输出；
  `SetCrtc` 必须落在 VP1 上。
- 停止 SurfaceFlinger/HWC 后 encoder 会解绑（`enc->crtc_id=0`），此时必须按
  encoder 的 `possible_crtcs` 选 CRTC；探针现在会打印并沿用这个选择。

## 常见错误

| 报错 | 原因与处理 |
|---|---|
| `drmModeSetCrtc failed: Invalid argument` | CRTC 选错（DSI 只挂 VP1）。看日志里的 `encoder possible_crtcs`，或显式 `--crtc 1` |
| `缺少原子提交所需属性: ...` | 旧版探针把 `CRTC_W/CRTC_H` 误写成 `CRT_W/CRT_H`，重编最新源码 |
| `RESULT G2 KERNEL_STATE=skip` | debugfs 未挂载且自动挂载失败。手动执行 `mount -t debugfs none /sys/kernel/debug` 后重跑（探针会自动尝试挂载） |
| `KERNEL_AFBC_STATE=fail` 但 AddFB 成功 | 提交到错的平面（summary 里会看到线性 primary），检查平面选择或 modifier |


## 注意

- 探针是 debug 验证工具，不参与产品路径；
- AFBC 缓冲不可被 CPU 映射（minigbm 的 `rockchip_bo_map` 直接返回失败），所以程序
  只用 EGL 写入，不做 `gbm_bo_map`；
- 布局对齐：minigbm 预留 `ALIGN(header,1024)`，Mesa 按 `ALIGN(header,128)` 推导 body。
  探针若显示内容整体错位，优先怀疑这里，再决定是否改 minigbm 常量；
- 结论（含失败时的降级选择）要回填到 change 的 `tasks.md` 与 `design.md`。
