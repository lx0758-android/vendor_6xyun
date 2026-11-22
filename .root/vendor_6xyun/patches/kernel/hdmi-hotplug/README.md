# kernel/hdmi-hotplug

HDMI 热插拔（HPD）相关内核补丁。

## 来源

- 仓库：`kernel-6.18/common`（AOSP 官方内核 + 设备补丁）
- 基线：`feat: 完成 OrangePI-3B HDMI 与 MIPI DSI 显示适配`
- 上游文件：`drivers/gpu/drm/bridge/synopsys/dw-hdmi.c`

## 补丁

| 序号 | 文件 | 内容 |
| --- | --- | --- |
| 0001 | `0001-dw-hdmi-ignore-hpd-low-while-phy-off.patch` | 桥 disabled（PHY 掉电）期间忽略 HPD 低电平，不再误报拔线、不清 `rxsense` |

## 现象与原因

熄屏时 `dw_hdmi_bridge_atomic_disable()` 会关掉 PHY（`hdmi->disabled = true`），
而 HPD / RX_SENSE 比较器在 PHY 内部，PHY 掉电后 `HDMI_PHY_STAT0` 恒为 0，
中断处理按原逻辑就上报一次 `connector_status_disconnected`，随后
`dw_hdmi_setup_rx_sense()` 把 `hdmi->rxsense` 清掉。

用户态表现：

- 每次熄屏都出现 `Detaching connector HDMI-A-1` → `Attaching connector HDMI-A-1`；
- HWC display id 每次递增，显示管线被反复重建；
- 偶发重建后的管线卡死，亮屏后 HDMI 黑屏，只能拔插线材恢复。

## 应用

`kernel/` 下的补丁不参与 Android 构建，由维护者在内核仓库手动应用：

```bash
cd <kernel>/common
git apply /path/to/0001-dw-hdmi-ignore-hpd-low-while-phy-off.patch
```

确认已应用：

```bash
git apply --reverse --check 0001-dw-hdmi-ignore-hpd-low-while-phy-off.patch
```

## 验证

```bash
# 主机端：编译并刷入 boot.img 后
adb shell dumpsys SurfaceFlinger | grep -E "^Display [0-9]+ \(HWC"
```

- 反复熄屏/亮屏，`logcat -s drmhwc:*` 中不再出现 `HDMI-A-1` 的
  `Detaching` / `Attaching`，HDMI 的 HWC display id 保持不变；
- 亮屏后 HDMI 正常出图，无需拔插；
- 熄屏期间真正拔线要等到下次亮屏或下一次 HPD 边沿才会更新连接状态，
  这是该补丁的已知取舍。

## 备注

- 与该补丁配套的早期改动（只让 HPD 唤醒线程、丢弃并保持 mute RX_SENSE）
  已在显示适配提交中，用于抑制 RK3566 上 `RX_SENSE` 抖动造成的
  ~10 万次/秒 中断风暴；本补丁只处理 HPD 误报，不涉及 RX_SENSE 路径。
