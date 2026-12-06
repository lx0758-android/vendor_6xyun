# NV15 解码直出闭环测试

验证 **rkvdec 解码 → minigbm NV15 GEM → VOP2 直接扫描**，不经过 RGA2 或
CPU 拷贝。对应 OpenSpec change `orangepi-3b-nv15-direct-scanout` 的 Phase 1。

## 前提

- 内核与 minigbm 已包含 NV15 支持（minigbm 补丁
  `0003-minigbm-nv15-packed-10bit.patch`）；
- VOP2 的 NV15 Esmart 平面已验证（`source/hardware/display/test`）；
- 测试只解码并显示第一帧，不处理 DPB/播放生命周期。

## 构建与运行

```bash
m nv15_decode_scanout_test
adb push out/target/product/orangepi_3b/vendor/bin/nv15_decode_scanout_test /vendor/bin/
adb push <4k-main10>.annexb /data/local/tmp/
```

> 与 `nv15_scanout_test` 一样，**必须从 `/vendor/bin` 运行**，否则动态链接器
> 会加载旧 `/system/lib64/libgbm.so`（没有 NV15 支持）。

释放 DRM master 后运行（DSI 在 VP1，所以 crtc index 通常传 1）：

```bash
stop surfaceflinger
stop vendor.hwcomposer-3
/vendor/bin/nv15_decode_scanout_test hevc /data/local/tmp/4k-main10.annexb /dev/dri/card0 1
start vendor.hwcomposer-3
start surfaceflinger
```

## 预期输出

```text
connector=... crtc=...(index=1) mode=... 800x480
capture[0]: 3840x2160 stride=4800 uv_off=10368000 size=...（minigbm NV15）
frame: 3840x2160 fourcc=NV15 wait=...ms fd=...
解码帧已由 VOP2 直出（3840x2160 -> 800x480），保持 10 秒...
```

关键判读：

| 现象 | 含义 |
|---|---|
| `minigbm NV15` + `fourcc=NV15` | 解码器 CAPTURE 已使用 Surface/minigbm 的 NV15 块 |
| `uv_off == stride × coded_height` | minigbm 与 rkvdec 的 UV 偏移一致 |
| 画面正确、无 RGA 日志 | 零拷贝直出链路成立 |
| `gbm_bo_create(NV15)` 失败 | minigbm 补丁未生效或组合 use_flags 不匹配 |
| QBUF `-EINVAL` | minigbm 分配大小未覆盖 rkvdec 的 `sizeimage`（含 colmv） |
| 花屏/斜纹 | stride 或 UV 偏移与解码器不一致 |
