# Tasks

## 1. 显示栈内建到 GKI vmlinux

- [x] 1.1 在 `kernel-6.18/common/arch/arm64/configs/gki_defconfig` 打开 `CONFIG_DRM_ROCKCHIP=y`、`CONFIG_ROCKCHIP_VOP2=y`、`CONFIG_ROCKCHIP_DW_MIPI_DSI=y`、`CONFIG_ROCKCHIP_DW_HDMI=y`、`CONFIG_DRM_PANEL_RASPBERRYPI_TOUCHSCREEN=y`、`CONFIG_PHY_ROCKCHIP_INNO_DSIDPHY=y`、`CONFIG_I2C_RK3X=y`、`CONFIG_MFD_RK8XX_I2C=y`、`CONFIG_REGULATOR_RK808=y`（HDMI 的 avdd 供电来自 RK809，缺它时 DRM 主设备一直 deferred probe，屏幕拖到 ~3s 才亮）
- [x] 1.2 从 `kernel-6.18/common/arch/arm64/configs/orangepi3b_gki.fragment` 移除上述符号的 `=m`/`=y` 模块项（mixed build 下 bool `=y` 会被丢弃）
- [x] 1.3 构建 `//common:orangepi3b_dist` 后核对：`out/cache/*/common/.config` 中上述符号全部为 `=y`；`out/orangepi3b/dist/modules.load` 中 `rockchipdrm/dw-mipi-dsi/dw-hdmi/i2c-rk3x/rk8xx-*/rk808-regulator/panel-*/phy-rockchip-inno-dsidphy` 均为 0 条

## 2. 命令行

- [x] 2.1 `vendor/6xyun/product/orangepi_3b/BoardConfig.mk` 的 `BOARD_KERNEL_CMDLINE` 保持 `console=drm_log`（置于 `console=ttyS2` 之前）、`log_buf_len=4M`，删除交接方案才需要的 `clk_ignore_unused`、`pd_ignore_unused`
- [x] 2.2 启动后核对：`/proc/cmdline` 含 `console=drm_log console=ttyS2,1500000n8`；`/proc/consoles` 为 `ttyS2`、`drm_log0`、`ttynull0`，`/dev/console` 仍绑串口

## 3. `drm_log` 补丁

- [x] 3.1 默认不再周期性提交 scanout（`drm_client_lib.flush_interval_ms`，默认 0），每行只合并 damage、靠 VOP 持续扫描同一块 framebuffer 显示内容；补齐静默失败路径日志；补丁登记到 `vendor/6xyun/source/patches/kernel/boot-console/0001-drm-log-batch-flush.patch`
- [x] 3.2 设备实测日志滚动跟随显示刷新率、不再一卡一卡，未启用 `flush_interval_ms`；`dmesg` 中无 `drm_log: scanout ... flush failed`

## 4. 回退旧的帧缓冲交接方案

- [x] 4.1 回退 U-Boot 改动：恢复 `CONFIG_VIDEO_REMOVE=y`，去掉 `CONFIG_FDT_SIMPLEFB`/`CONFIG_OF_BOARD_SETUP` 与板级 `ft_board_setup()` 实现
- [x] 4.2 删除板级设备树的 `boot-display-clock-hold` 节点与 `&cru` GPLL 覆盖（交接方案遗留）
- [x] 4.3 删除 `vendor/6xyun/source/patches/kernel/boot-console/0002-drm-log-hold-boot-display-clocks.patch` 与 `drm_log.c` 中的 bootfb 保持代码
- [x] 4.4 重新构建并刷入还原后的 U-Boot：`u-boot` 工作树干净、`orangepi-3b-rk3566_defconfig:153` 为 `CONFIG_VIDEO_REMOVE=y`、无 `fdt_simplefb` 代码；设备启动无 `simplefb`/`POST_BUF_EMPTY` 记录

## 5. 行为验证

- [x] 5.1 冷启动时间线：`1.172` 开始绑定组件，`1.183` `console [drm_log0] enabled`，早于 Android 首帧并持续输出到用户态接管
- [x] 5.2 无 `POST_BUF_EMPTY irq err at vp1`，无显示控制器 IOMMU fault（`dmesg | grep -E "POST_BUF_EMPTY|iommu.*(fault|err)"` 只有通用的 `iommu: Default domain type` 与 KVM 的 `-19`）
- [x] 5.3 失败路径按代码路径复用确认：`drm_log` 不区分输出，DSI 不可用时 scanout 自然落在 HDMI；面板 probe 失败不阻塞启动（失败路径只记录 `init_err`/`flush_err`）。**无 v2.1 实机，未做实机验证**
- [x] 5.4 `/proc/consoles` 中只有 `ttyS2`、`drm_log0`、`ttynull0`，无 fb/vt 控制台

## 6. 面板 probe 顺序（补丁 0002）

- [x] 6.1 在 `drivers/gpu/drm/panel/panel-raspberrypi-touchscreen.c` 把 `drm_panel_add()` 提到 `mipi_dsi_device_register_full()` 之前，并在 `rpi_touchscreen_dsi_probe()` 于 `mipi_dsi_attach()` 之前回填 `ts->dsi`；补丁登记到 `vendor/6xyun/source/patches/kernel/boot-console/0002-panel-rpi-touchscreen-add-panel-before-dsi.patch`
- [x] 6.2 冷启动确认 `rpi-ts-dsi fe070000.dsi.0: failed to attach dsi to host: -517` 消失（DSI attach 首次即成功）；`console [drm_log0] enabled` 为 **1.183s**，未达到 0.9s 目标——剩余约 0.3s 来自 HDMI 组件等 RK809 regulator 的 `fw_devlink` probe 顺序，deferred probe 只在 `late_initcall` 重试（见 design D8），按决策接受当前时序
- [x] 6.3 回归确认面板显示正常（无花屏/黑屏）、无 `panel power on timed out`、重启后无 panel/DSI 相关错误

## Workflow follow-up

- 验证完成后按项目评审要求归档该变更。
- 归档时确认不再需要修改 `bootloader/early-display` 规格（已回到“跳转前关闭显示”的原始约束）。