# Design

## Context

- 内核关闭了 `VT`/`FB`/`FB_CONSOLE`，需要 `DRM_CLIENT_LOG` 提供文本控制台。
- Android 侧显示驱动（`rockchipdrm.ko` 及依赖）原本作为 vendor 模块在 ~3.1s 才由 init 加载，屏幕在此之前没有任何输出。
- 曾经尝试“U-Boot 保留已点亮帧缓冲 → `simple-framebuffer` 节点 → 内建 `simpledrm` 在交接缓冲上画日志”，实测能 0.8s 出日志，但交接给 `rockchipdrm` 时不可靠，已放弃（见 D1）。

## Goals / Non-Goals

- Goals：内核在用户态接管显示前把 `printk` 画到屏幕；只用标准 DRM 路径；不引入可交互终端；失败不影响启动。
- Non-Goals：0~1s 的屏幕日志（这段只有串口）；开机 logo；recovery/fastbootd 的图形界面改造。

## Decisions

### D1：放弃 U-Boot 帧缓冲交接，改由内建 `rockchipdrm` 尽早接管

历史尝试与实测结论（供后续排查参考）：

- `simpledrm` + `drm_log` 确实在 0.8~3.15s 往交接缓冲写入了 671 条日志（注销时 `1 scanout(s), 671 records drawn`），说明控制台路径本身工作；
- 但 U-Boot 交接过来的是“已运行”的 VOP/DSI：
  - `vop_mmu`/`dsi` 与 VOP 同在 `PD_VO`，Rockchip 的 PM 域胶水层会在设备运行时挂起时 `pm_clk_suspend()` 关掉共用的 `ACLK_VOP`/`HCLK_VOP`/`PCLK_DSITX_1`，并在域内最后一个设备挂起时由 `genpd_power_off()` 断电（`rockchip_pd_attach_dev()`、`drivers/pmdomain/core.c:956-1024`）；IOMMU 驱动是 `device_initcall`，probe 完即挂起，于是 `simpledrm` 阶段需要额外保持电源域与时钟；
  - 即使清掉 bootloader 遗留的 eSmart/Smart 窗口，`rockchipdrm` 首次 modeset 仍会在 `vp1` 上每帧报 `POST_BUF_EMPTY irq err`（`rockchip_drm_vop2.c:2192`），画面只剩纯色并最终拖死系统；U-Boot 的 `rk3568_vop_remove()` 注释也明确写了 “Booting into Linux with a window plane enabled causes VOP IOMMU to fail”。
- 结论：`rockchipdrm` 只有在显示硬件处于复位状态时接管才可靠，这与“保留 bootloader 画面跨 3 秒”目标冲突。启动期屏幕日志改由内核自己尽早初始化显示来实现。

### D2：显示栈内建到 GKI vmlinux

在 `gki_defconfig` 打开：

```
CONFIG_DRM_ROCKCHIP=y
CONFIG_ROCKCHIP_VOP2=y
CONFIG_ROCKCHIP_DW_MIPI_DSI=y
CONFIG_ROCKCHIP_DW_HDMI=y
CONFIG_DRM_PANEL_RASPBERRYPI_TOUCHSCREEN=y
CONFIG_PHY_ROCKCHIP_INNO_DSIDPHY=y
CONFIG_I2C_RK3X=y
CONFIG_MFD_RK8XX_I2C=y
CONFIG_REGULATOR_RK808=y
```

- 面板挂在 `i2c1`（树莓派 7 寸触摸屏，面板与背光都由触摸控制器经 I2C 控制），因此 RK356x I2C 控制器也必须内建；
- `&hdmi` 的 `avdd-0v9`/`avdd-1v8` 由 RK809 的 `vdda0v9_image`/`vcca1v8_image` 提供。PMIC 的 MFD/regulator 若是模块，HDMI 组件会一直 `-EPROBE_DEFER`，DRM 主设备（含 DSI）也跟着 deferred probe，实测整个屏幕拖到 ~3s 才亮；把 PMIC 内建后 DRM 在 ~1s 内完成 probe。`DRM_PANEL_RASPBERRYPI_TOUCHSCREEN` 依赖的 `DRM_MIPI_DSI`/`DRM_DW_MIPI_DSI` 由 `ROCKCHIP_DW_MIPI_DSI` select。上述符号从 `orangepi3b_gki.fragment` 的模块项中移出（mixed build 下 bool `=y` 在 fragment 会被丢弃）。

内建后 `rockchipdrm` 在 ~1s 完成 probe → `drm_client_setup()` 注册 `drm_log` 控制台 → 日志从 ~1s 起持续到用户态接管。

### D3：`drm_log` 不再周期性提交 scanout（补丁 0001）

`drm_log` 每画一行调用一次 `drm_client_framebuffer_flush()`，真实驱动（`drm_atomic_helper_dirtyfb`）会触发阻塞式 atomic commit 并等 vblank，控制台吞吐只有约 30 行/秒，启动日志会被拖成一条缓慢下移的黑色擦除带。

关键点：`dirtyfb` 并不影响内容能否显示。VOP 持续扫描同一块 framebuffer，CPU 写进 WC 映射的内存在下一帧就能取到；`dirty` 只是给驱动的 damage 提示。所以周期性提交可以直接去掉。

补丁（`0001-drm-log-batch-flush.patch`）：

- 每行只合并 damage 到 `scanout->dirty`；
- 由 `drm_client_lib.flush_interval_ms` 控制是否提交：默认 0 表示从不提交，滚动跟随显示刷新率；`>0` 时每 N 毫秒统一提交一次，供需要显式 damage 通知的驱动（PSR/自刷新面板）使用；
- 补齐静默失败路径日志（`init_err` 等），便于区分“没画”和“画了但显示链路不通”。

代价：没有 vblank 同步，滚动时可能有轻微撕裂。要做到绝对无撕裂需要双缓冲 + 非阻塞 flip，改动远大于收益。

### D4：命令行

- `console=drm_log` 放在 `console=ttyS2` 之前：`register_console()` 只在 `console=` 未指定控制台时才默认启用新控制台；显式列出既能启用 `drm_log`，又让串口保持最后一个 `console=`（`drm_log` 不是 tty，`/dev/console` 仍绑串口）。
- `log_buf_len=4M`：默认环形缓冲装不下完整启动日志，放大后 `dmesg` 可回看早期记录（注意 `dmesg` 从 `clear_seq` 起读，被覆盖的早期记录无法恢复）。
- 不再需要 `clk_ignore_unused`/`pd_ignore_unused`（它们是为交接帧缓冲保留时钟/电源域而加的）。

### D5：不引入可交互终端

不打开 `VT`、`FRAMEBUFFER_CONSOLE`、`FB`、`DRM_FBDEV_EMULATION`；`drm_log` 只渲染 `printk`，不提供输入。

### D6：失败路径

显示驱动 probe 失败不影响启动；`drm_log` 的 modeset/提交失败仅打印告警，串口始终可用。

### D7：面板驱动先注册面板，再创建 DSI 设备（补丁 0002）

`mipi_dsi_device_register_full()` 会同步 probe 新建的 DSI client：
`dw_mipi_dsi_host_attach()` → `devm_drm_of_get_bridge()` 需要在 DRM panel 注册表里
找到这块面板才能建立 panel bridge。而 `panel-raspberrypi-touchscreen.c` 原本把
`drm_panel_add()` 放在 `register_full()` 之后，第一次 attach 必然
`-EPROBE_DEFER`：

```
rpi-ts-dsi fe070000.dsi.0: failed to attach dsi to host: -517
```

`driver_deferred_probe_enable` 在 `deferred_probe_initcall()`（`late_initcall`）
之前一直是 false（`drivers/base/dd.c`），所以这个失败要等到整个 initcall 阶段
结束才重试，实测把 rockchipdrm 的绑定从 0.86s 拖到 1.17s。

补丁 0002：

- `drm_panel_add()` 提到 `mipi_dsi_device_register_full()` 之前；
- `rpi_touchscreen_dsi_probe()` 在 `mipi_dsi_attach()` 之前用
  `of_graph_get_port_parent()` + `of_drm_find_panel()` 找到面板并回填
  `ts->dsi`——attach 会同步触发 component bind 与 `drm_log` console 注册，
  printk 的 nbcon 线程可能立刻做首次 modeset 回调 `prepare/enable`，此时
  `ts->dsi` 必须有效。

不改 `drivers/base/dd.c` 把 deferred probe 整体提前：那会改变全系统的 probe 时机，
影响面远大于这 0.3s。

### D8：接受剩余的 ~0.3s，不再压缩

补丁 0002 落地后，DSI attach 首次即成功（`-517` 消失），但 `console [drm_log0]`
仍在 1.183s 注册，原因是 **HDMI 组件还没有注册**：

- `&hdmi` 的 `avdd-0v9-supply`/`avdd-1v8-supply` 指向 RK809 的
  `vdda0v9_image`/`vcca1v8_image`；
- 内核默认 `fw_devlink=on`，带 `*-supply` 的设备在 probe 前要等 supplier 绑定；
- RK809 挂在 i2c0，与面板所在的 i2c1 同属 i2c initcall（0.86 前后），于是 HDMI 在
  0.79s 的 gpu initcall 里 `-EPROBE_DEFER`，而 deferred probe 要到
  `late_initcall` 才重试（1.17s），bind 随之完成。

时间线：

```
0.791  vop 加入 iommu group（gpu initcall）
~0.86  i2c initcall：RK809 regulator 就绪；面板 probe 成功，DSI attach 成功，
       但 HDMI 组件缺失 → component 集合不完整 → 不 bind
1.172  late_initcall deferred probe 重试 HDMI → bind → drm_log 注册
1.189  clk: Disabling unused clocks（late_initcall_sync）
```

曾评估过两条继续压缩的路径，均不采纳：

- `fw_devlink=permissive`（或 `off`）：预计能把 HDMI 的 probe 提前到 0.79s，从而
  0.9s 左右上屏；但这是**全局**行为变更，会影响所有设备的 probe 顺序，收益仅
  0.3s，不为此引入全局风险；
- 把 `i2c-rk3x` 提到 `subsys_initcall`：RK809 能提前就绪，但面板也会跟着提前到
  DSI host 之前 probe，重新落到 deferred probe，收益不确定，且同样影响全局。

结论：按 1.18s 上屏归档。屏幕日志仍远早于 Android 首帧，满足规格中“用户态接管
前可在屏幕上看到内核日志”的要求。

## Risks / Trade-offs

- **`rockchipdrm` 等进入 GKI vmlinux** → 失去“显示驱动按模块更新”的灵活性，vmlinux 体积增加；换取可靠的早期屏幕日志。
- **0~1s 仍无屏幕日志** → 只能靠串口；这是放弃帧缓冲交接后的必然取舍。
- **GKI 侧符号** → 显示栈内建后 `rockchipdrm.ko` 不再引用 `drm_client_setup`；`gki/aarch64/symbols/6xyun` 中的条目可保留（多余符号不报错），后续清理时确认无模块引用再删。
- **`drm_log` 是较新的 mainline 代码** → 已用 `CONFIG_DRM_CLIENT_LOG=y` + 补丁验证过 simpledrm 路径，行为可控。
- **内建化后模块列表变化** → `rockchipdrm.ko`/`dw-mipi-dsi` 等不再出现在 `modules.load`，需要重新构建 vendor_boot；旧的静态模块清单若手工维护会报加载失败。