# kernel/display-stack Delta

## ADDED Requirements

### Requirement: 显示控制器直接扫描 AFBC 缓冲

显示控制器 MUST 能直接扫描设备声明支持的 AFBC 布局缓冲，并输出正确的颜色与几何；AFBC 层与线性层 MUST 能在同一显示上正确叠加。当 AFBC 层是唯一可见层时，系统 MUST 仍能完成显示；若硬件无法在该配置下出图，系统 MUST 通过合成路径回退保证画面可见，而不是黑屏或挂起。

#### Scenario: AFBC 层单独出图

- **WHEN** 只有一层 AFBC 缓冲需要显示
- **THEN** 屏幕输出该层内容，颜色正确，无花屏、黑屏或挂起

#### Scenario: AFBC 与线性层叠加

- **WHEN** 同一显示上同时存在 AFBC 层与线性层
- **THEN** 两层按各自位置正确叠加，互不干扰

#### Scenario: 4:2:2 AFBC 扫描

- **WHEN** 一层 YUYV 或 Y210 AFBC 缓冲提交到 Cluster 平面
- **THEN** 显示控制器按 YUV422 AFBC 解码，U/V 顺序正确，无偏色

#### Scenario: YUV AFBC 扫描

- **WHEN** 一层 YU08/YU10 AFBC 缓冲提交到 Cluster 平面
- **THEN** 显示控制器按 AFBC 解码并正确输出 Y/U/V，无偏色或块错位
- **AND** modifier 不带 YTR/SPLIT，源宽度为 4 像素整数倍

#### Scenario: 客户合成目标为 AFBC

- **WHEN** 合成器把一块 AFBC 缓冲作为客户合成目标（最底层）提交，且其上方还有线性层
- **THEN** 客户合成目标与上层内容按主序正确叠加，画面完整

#### Scenario: 组合不受支持

- **WHEN** 请求的格式、布局或尺寸组合不被显示控制器支持
- **THEN** 该提交被明确拒绝，上层可回退到线性或 GPU 合成，内核不崩溃

### Requirement: AFBC 源矩形对齐限制必须可见

显示控制器对 AFBC 源矩形存在对齐限制时，驱动 MUST 让该限制对上层可见：MUST 拒绝不满足限制的提交，或以可见错误记录该情况；MUST NOT 静默裁剪源矩形并把缺列画面输出到屏幕。

#### Scenario: 非对齐的源矩形

- **WHEN** 上层以不满足对齐要求的源矩形提交 AFBC 层
- **THEN** 驱动拒绝该提交或在日志中给出明确错误，屏幕不出现缺列或错误内容

#### Scenario: 对齐的源矩形

- **WHEN** 上层以满足对齐要求的源矩形提交 AFBC 层
- **THEN** 提交成功，画面完整
