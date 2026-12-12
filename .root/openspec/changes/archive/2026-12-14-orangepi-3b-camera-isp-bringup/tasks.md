# Tasks

## 1. 前置核对与基线冻结

- [x] 1.1 核对 v1.1 与 v2.1 原理图的 CAM1 布线，确认 lane、CLK、PDN、I2C1 与供电是否一致；产出结论写入 `design.md` 的 Open Questions 或新建板级说明，验收标准：两版差异有明确结论，DTS 放置位置（共享 dtsi 或按版本拆分）已确定
- [x] 1.2 记录 OV5647 模组的 module/lens 丝印与镜头型号，确定使用 `ov5647_rpi-camera-v1p3_default.json`、`ov5647_OKDO-5MP_default.json` 或重命名方案；验收标准：IQ 文件名与 DTS 的 `rockchip,camera-module-name` / `lens-name` 对应关系已写入文档
- [x] 1.3 盘点 Rockchip 6.1 BSP 中 `isp/`、`phy-rockchip-csi2-dphy*`、`ov5647.c`、`rk-camera-module.h`、`VIDEOBUF2_CMA_SG` 的文件清单与依赖；验收标准：形成补丁文件清单，标明每个文件的目标路径
- [x] 1.4 对照 6.1 与 6.18 的 V4L2/media API 差异，列出预计需要修改的接口（subdev state、vb2、async probe、regulator、iommu 等）；验收标准：差异清单写入设计或补丁 README，后续编译错误可逐项映射

## 2. 内核驱动编译 spike

- [x] 2.1 新增 `vendor/6xyun/source/patches/kernel/camera-isp-v21/` 补丁目录与 README，记录来源、基线、文件清单与验证方式；验收标准：README 能指导从干净 6.18 树重放补丁
- [x] 2.2 回移 `VIDEOBUF2_CMA_SG` 与 `rk-camera-module.h` 等 ISP/传感器依赖，补齐 Kconfig/Makefile；验收标准：相关配置项能在 6.18 上被 Kconfig 正确识别
- [x] 2.3 回移 `rkisp` V21、`phy-rockchip-csi2-dphy`、`ov5647` 驱动到 6.18，处理编译期 API 差异；验收标准：`video_rkisp.ko`、`phy-rockchip-csi2-dphy.ko`、`ov5647.ko` 均能编译产出
- [x] 2.4 解决 GKI/KMI 符号问题：先加板级符号白名单，仍不足时评估 ISP 核心内建 GKI；验收标准：模块可加载，`dmesg` 无 unknown symbol 或 vermagic 错误
- [x] 2.5 在板级配置中启用 ISP V21、CSI2 DPHY、OV5647 与 VI 电源域；验收标准：最终 `.config` 中对应选项为启用状态，且模块进入加载清单

- [x] 2.6 启用 RK3566 独立 Hantro JPEG 编码器（`CONFIG_VIDEO_HANTRO*`、`hantro-vpu.ko`/`v4l2-jpeg.ko` 模块清单、KMI 符号）；验收标准：`/dev/video14` 为 `rockchip,rk3568-vepu-enc`，capture 侧含 `JPEG`

## 3. 设备树与链路探测

- [x] 3.1 按 1.1 的结论在共享 dtsi 或按版本 DTS 中加入 OV5647 节点（I2C1、0x36、2-lane、PDN `GPIO2_C6`、25MHz）；验收标准：DTS 编译通过，节点属性与原理图一致
- [x] 3.2 加入 `csi2_dphy1`、`rkisp`、`rkisp_vir0` 节点与 endpoint 连接；验收标准：DTS 编译通过，endpoint 的 remote-endpoint 双向一致
- [x] 3.3 启动后检查 probe 日志与 media 拓扑；验收标准：`dmesg` 出现 OV5647、DPHY、rkisp 成功 probe；`media-ctl -p` 拓扑为 `ov5647 -> rockchip-csi2-dphy1 -> rkisp` 且链路 ENABLED
- [x] 3.4 验证 sensor 缺失场景；验收标准：拔掉摄像头后系统正常启动，日志有明确探测失败原因，无 oops/panic
- [x] 3.5 若 split mode 失败，按设计 D4 用 full mode 2-lane 做 bring-up，并记录失败点与最终选择；验收标准：拓扑能建立，限制写入设计或补丁 README

## 4. 内核出流与稳定性

- [x] 4.1 用 `v4l2-ctl` 验证 1920×1080 NV12 出流；验收标准：连续 60 秒采集，平均 ≥29fps，丢帧 <1%
- [x] 4.2 用 `v4l2-ctl` 验证 2592×1944 单帧/低帧率采集；验收标准：输出完整帧，无半帧、错行、花屏
- [x] 4.3 验证格式与分辨率边界；验收标准：超过 4096×2304 或 OV5647 不支持的模式返回明确错误，不出现错误尺寸出流
- [x] 4.4 验证反复启停与格式切换；验收标准：60 秒内反复 STREAMON/STREAMOFF 与 1080p/5MP 切换，无 oops、panic、IOMMU 页错误或 vb2 卡死
- [x] 4.5 验证 HDR 请求路径；验收标准：HDR 请求返回不支持，普通线性模式不受影响

## 5. Android 相机 provider 与 rkaiq 集成

- [x] 5.0 构建并启动 rkaiq 3A server，安装 IQ，验证 AE/AWB 收敛；验收标准：服务 running，1080p 下 AE 约 1 秒收敛、AWB 中性
- [x] 5.1 自研 AIDL camera HAL（provider/device/session + rkisp V4L2 预览，见 design D12/D13）；验收标准：provider 注册 internal/0，`dumpsys media.camera` 可见 camera 0（back），1080p NV12 预览可用
- [x] 5.2 安装 OV5647 的 isp21 IQ 到 `/vendor/etc/camera/rkisp2/`，并对齐 DTS module/lens 命名；验收标准：启动日志无 `access ...json failed`，rkaiq 能加载对应 IQ
- [x] 5.3 配置 `camera3_profiles`、camera 特性 XML、VINTF manifest 与 provider 服务；验收标准：provider 启动，`dumpsys media.camera` 可见 camera 0 且 facing 为 back
- [x] 5.4 补充 SELinux、ueventd 与设备节点权限；验收标准：HAL/rkaiq 访问 `/dev/video*`、`/dev/media*` 与相关节点无 permission denied / avc denied
- [x] 5.5 验证相机缺失时的系统行为；验收标准：无 sensor 时系统正常启动，provider 不崩溃，只是无 camera 0
- [x] 5.6 板载麦克风采集（RK817 ADC / I2S capture PCM、Mic Capture Gain）；验收标准：采集打开 card1/device0，录像音轨非 0 样本，mp4 正常保存
- [x] 5.7 实现 BLOB/JPEG 流（Hantro `/dev/video14`）；验收标准：API1 拍照/JPEG 流输出可解码 JPEG，`camera3_jpeg_blob` 正确

## 6. Camera2 功能闭环

- [x] 6.1 验证 1080p 预览；验收标准：Camera2 默认预览 1920×1080 NV12，5MP ZSL 下约 15fps，FOV 完整（RGA）；1080p30 见 D14 延后
- [x] 6.2 验证 5MP JPEG 拍照；验收标准：输出 2592×1944 JPEG，可正常解码，无花屏/绿屏；拍照后预览恢复
- [x] 6.3 验证 AE/AWB 收敛；验收标准：亮度/色温变化后 2 秒内收敛，无持续偏绿或偏蓝
- [x] 6.4 验证固定焦距与无闪光灯声明；验收标准：应用查询能力时不出现可动对焦/闪光灯；AF 请求按固定焦距处理
- [x] 6.5 验证不支持能力被拒绝；验收标准：4K、1080p60、HDR、双摄请求返回不支持，不建立错误流
- [x] 6.6 验证应用异常退出恢复；验收标准：强杀相机应用后再次打开成功，相机不被永久占用

## 7. 集成验收与记录

- [x] 7.1 连续 open/close 20 次；验收标准：每次都能重新预览，无服务崩溃、无相机永久占用
- [x] 7.2 验证相机与 DSI 屏/触摸共用 I2C1；验收标准：同时接屏与相机时预览正常，无 I2C 超时；异常时能定位到屏/触摸/相机之一
- [x] 7.3 验证 1080p 预览 + 录像 + 显示的并发组合；验收标准：音视频轨连续编码 ≥10 分钟、预览不黑
- [x] 7.4 记录性能基线；验收标准：首帧延迟、cameraserver/rkaiq CPU 占用、内存占用写入验收记录，作为后续优化基线
- [x] 7.5 更新补丁 README 与板级说明，记录最终 DTS、DPHY 模式、IQ 选择、已知限制与回退方法；验收标准：文档能指导从干净树重放和回退
- [x] 7.6 执行 `openspec validate orangepi-3b-camera-isp-bringup` 并确认所有验收场景有对应结果；验收标准：校验通过，验收记录覆盖两份 spec 的全部 Scenario
