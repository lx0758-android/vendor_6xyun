# device/framebuffer-compression Specification

## Purpose

定义 AFBC 压缩缓冲在设备上的可见契约：哪些分配请求可以使用压缩、压缩缓冲对 CPU 的可见性、合成阶段如何按缓冲布局选择平面、源矩形对齐约束、关闭开关与回退行为，以及必要的可观测性。目标是让压缩只出现在明确支持它的路径上，任何不支持的情况都回退到线性且画面正确。

## ADDED Requirements

### Requirement: AFBC 只分配给明确支持的请求

分配器 MUST 仅对同时满足以下条件的请求分配 AFBC：像素格式属于设备已声明的 RGB AFBC 格式（当前为 8888 族；2bpp/3bpp/10-bit 虽已实现布局，但与 VOP2 解码未对齐前 MUST NOT 自动启用）或设备声明的 YUV AFBC 格式（YU08/YU10/YUYV/Y210 等）、宽度不超过 2560 且为 4 的整数倍、用途属于明确支持 AFBC 的目标（GPU 渲染的应用窗、硬件解码输出、硬件编码输入、相机/ISP AFBC 输出；客户合成目标默认线性，需显式开启），且不包含任何 CPU 访问、线性、光标或受保护用途。任一条件不满足时 MUST 分配线性缓冲且 MUST NOT 让分配失败。AFBC 的 header stride、payload 偏移、像素内布局与平面数 MUST 与对应生产者（GPU/解码器/ISP）一致，并 MUST 经显示扫描或 GPU 采样实测确认。

#### Scenario: 应用窗缓冲获得 AFBC

- **WHEN** 应用以 GPU 渲染方式请求一块 4 字节 RGB 的应用窗缓冲，且用途中不含 CPU 访问
- **THEN** 分配结果为 AFBC 缓冲，宽度不超过 2560 时生效

#### Scenario: 客户合成目标默认线性

- **WHEN** 合成器为 GPU 合成请求客户合成目标，且未显式开启 A2 AFBC
- **THEN** 分配结果为线性缓冲，避免与视频 AFBC 抢唯一的 AFBC 平面

#### Scenario: 显式开启客户合成目标 AFBC

- **WHEN** 通过 `debug.minigbm.afbc.client_target=1` 显式开启 A2 AFBC，或没有视频 AFBC 占用平面
- **THEN** 分配结果为 AFBC 缓冲，并可由支持该布局的显示平面直接扫描

#### Scenario: 相机请求 AFBC_V1

- **WHEN** ISP/相机链路请求 AFBC_V1 格式的捕获缓冲（含 4:2:2）
- **THEN** 分配结果符合 ISP 声明的 AFBC_V1 布局，可被显示或编码直接消费

#### Scenario: 解码器请求 YUV AFBC

- **WHEN** 硬件解码器请求 YU08 或 YU10 的 AFBC 捕获缓冲
- **THEN** 分配结果为对应格式的 AFBC 缓冲，header stride 与 payload 偏移符合生产者约定的公式

#### Scenario: 未验证的 RGB 格式回退线性

- **WHEN** 应用请求 RGB565、RGB888 或 2101010 的 GPU 渲染目标
- **THEN** 分配器 MUST 返回线性缓冲（这些格式的 AFBC 像素布局尚未与 VOP2 解码对齐），除非后续实测把该格式加入已验证列表

#### Scenario: 源宽不是 4 的整数倍

- **WHEN** 请求宽度不是 4 的整数倍（例如 15 像素宽的图标）
- **THEN** 分配结果为线性缓冲，不出现 AFBC

#### Scenario: 请求带 CPU 访问

- **WHEN** 请求用途中包含任意 CPU 读写标志（例如截图、区域采样）
- **THEN** 分配结果为线性缓冲，不出现 AFBC

#### Scenario: 超出压缩能力

- **WHEN** 请求宽度超过 2560，或格式不是受支持的 4 字节 RGB
- **THEN** 分配器回退为线性缓冲并成功返回，不报错、不崩溃

### Requirement: 压缩缓冲对 CPU 不可见

分配器 MUST NOT 把 AFBC 缓冲交给声明了 CPU 访问的请求；对 AFBC 缓冲的 CPU 映射请求 MUST 明确失败，而不是返回错误数据。系统 MUST NOT 因这类失败产生崩溃、花屏或静默的错误画面。

#### Scenario: 误用 CPU 映射

- **WHEN** 客户端对一块 AFBC 缓冲发起 CPU 映射
- **THEN** 映射明确失败，客户端按线性回退路径重新分配

#### Scenario: 截图与采集

- **WHEN** 系统执行截图、录屏或区域采样
- **THEN** 使用的缓冲为线性，采集内容与屏幕一致

### Requirement: 合成器按缓冲布局选择平面

合成器 MUST 读取每个平面声明的格式与布局组合，并按缓冲实际声明的布局进行校验；AFBC 缓冲 MUST 只提交到支持该布局的平面，线性缓冲 MUST NOT 提交到只支持 AFBC 的平面。平面未声明布局信息时 MUST 维持线性行为。

#### Scenario: AFBC 层落到 AFBC 平面

- **WHEN** 某层缓冲为 AFBC，且存在支持该布局的平面
- **THEN** 该层由该平面直接扫描输出，不经过 GPU 合成

#### Scenario: 线性层不占用 AFBC 平面

- **WHEN** 某层缓冲为线性，而某平面只支持 AFBC
- **THEN** 该层不会提交到该平面

#### Scenario: 布局信息缺失

- **WHEN** 平面未提供格式与布局组合信息
- **THEN** 合成按全线性处理并正常显示

#### Scenario: 组合不被支持

- **WHEN** 缓冲布局与任何平面的能力都不匹配
- **THEN** 该层回退为 GPU 合成，画面正确，日志给出明确原因

### Requirement: 单一 AFBC 平面的确定性仲裁

当设备只有一个可扫描 AFBC 的显示平面时，合成器 MUST 按“能力优先 + 源带宽分数”仲裁：

- YUV AFBC（解码器/相机）在当前 GPU strict import 下 MUST 优先作为 device 层，
  不得被静默 client 合成（否则失去 AFBC 扫描）；
- 没有 YUV AFBC 时，可 device 的 RGB AFBC 层 MUST 按 `源宽 × 源高 × bpp`
  选择最大的一层占用 AFBC 平面，其余层 client；
- 同时存在多个 YUV AFBC 层时 MUST 记录明确冲突日志并回退到原规划，不得生成
  已知错误的合成方案；
- 仲裁方案 MUST 经过提交前验证；验证失败 MUST 回退并记录原因；
- 仲裁结果 MUST 可观测（层号、格式、源尺寸、分数、原因）。

客户合成目标（A2）默认线性，把唯一的 AFBC 平面让给视频；需要纯 UI AFBC 时
MUST 通过显式开关开启。

#### Scenario: 视频 AFBC 与 RGB AFBC 竞争

- **WHEN** 同一帧同时有 YUV AFBC 视频层和 RGB AFBC 应用窗
- **THEN** 视频层占用 AFBC 平面，RGB 层 client 合成，日志给出选择原因

#### Scenario: 多个 RGB AFBC 竞争

- **WHEN** 没有 YUV AFBC，且有两层以上 RGB AFBC
- **THEN** 源带宽分数最大的层占用 AFBC 平面，其余 client 合成

#### Scenario: 多个 YUV AFBC

- **WHEN** 同时存在视频和相机两个 YUV AFBC 层
- **THEN** 合成器记录冲突日志并回退，不强行生成可能黑屏的方案

### Requirement: AFBC 源矩形必须 4 像素对齐

在 AFBC 源矩形受 4 像素对齐约束的硬件上，AFBC 层 MUST 只在源宽度为 4 的整数倍时提交给 AFBC 平面；不满足时 MUST NOT 走 AFBC 平面，也 MUST NOT 依赖驱动静默裁剪产生错误画面。

#### Scenario: 对齐的源矩形

- **WHEN** AFBC 层的源宽度为 4 的整数倍
- **THEN** 该层可以由 AFBC 平面扫描输出，画面完整

#### Scenario: 非对齐的源矩形

- **WHEN** AFBC 层的源宽度不是 4 的整数倍
- **THEN** 系统不让该层走 AFBC 平面，改走线性合成路径，右侧边缘无缺列或花屏

### Requirement: AFBC 可以关闭且回退一致

设备 MUST 提供关闭 AFBC 的开关。关闭后，新的缓冲分配与合成行为 MUST 与引入 AFBC 之前一致；切换 MUST NOT 产生混合布局导致的错误画面。

#### Scenario: 关闭 AFBC

- **WHEN** 通过设备开关关闭 AFBC 并重启
- **THEN** 所有新缓冲为线性，界面显示与引入 AFBC 前一致

#### Scenario: 重新开启

- **WHEN** 重新开启 AFBC 并重启
- **THEN** 符合条件的缓冲再次使用 AFBC，显示正常

### Requirement: AFBC 接入可观测

系统 MUST 能查询某块缓冲的实际布局，以及某层最终由哪个平面输出；布局不匹配导致的回退 MUST 留下可定位的日志。

#### Scenario: 查询缓冲布局

- **WHEN** 在设备上查看某窗口缓冲的布局信息
- **THEN** 能明确看到它是 AFBC 还是线性

#### Scenario: 定位回退原因

- **WHEN** 某层因为布局或对齐不满足而未能使用 AFBC 平面
- **THEN** 日志包含该层、平面与失败原因，便于定位

### Requirement: 不支持 AFBC 的加速器必须显式拒绝

不支持 AFBC 的硬件加速器（例如 RK3566 的 RGA2）MUST 拒绝 AFBC 输入，MUST NOT 把压缩数据当作线性数据处理。上层 MUST 在收到拒绝后改用支持 AFBC 的路径（显示平面直接扫描或 GPU 采样），或先把缓冲解压为线性再交给该加速器。

#### Scenario: RGA2 收到 AFBC 缓冲

- **WHEN** 上层把 YU08/YU10 或 RGB AFBC 缓冲交给 RGA2
- **THEN** RGA 明确返回不支持，不产生错误图像；上层改用 VOP2 缩放/扫描或 GPU 合成

#### Scenario: 必须使用 RGA 的场景

- **WHEN** 某个处理只能用 RGA 完成（例如特定的 YUV 转换）
- **THEN** 系统先通过 GPU 或线性回退解压，再交给 RGA，并记录该额外开销

### Requirement: 单一 AFBC 平面下的合成仲裁

设备只有一个可直接扫描 AFBC 的显示平面时，系统 MUST 在多个 AFBC 层之间做确定性仲裁：选定一个层由该平面输出，其余层 MUST 被合成进该层或转为线性路径，MUST NOT 丢帧、错序或产生花屏。仲裁结果 MUST 可观测。

#### Scenario: 视频 AFBC 与 UI AFBC 同时存在

- **WHEN** 同一帧里视频层与 UI 层都是 AFBC
- **THEN** 系统按既定优先级让其中一层走 Cluster 平面，另一层被合成进去，画面顺序正确

#### Scenario: AFBC 层与线性层叠加

- **WHEN** 一个 AFBC 层与一个线性层需要同时显示
- **THEN** AFBC 层走 Cluster 平面、线性层走主平面（或反之），两者按主序正确叠加

### Requirement: 相机/ISP AFBC_V1 输出可被显示与编码消费

相机/ISP 链路输出的 AFBC_V1 缓冲 MUST 能被 VOP2 的 AFBC 平面直接扫描，或作为硬件编码器的 AFBC 输入；MUST NOT 要求 CPU 解压。ISP 驱动 MUST 声明 AFBC_V1 的格式、header stride、payload 偏移与平面布局；未声明或不支持时相机链路 MUST 回退线性 YUV，并记录该限制。

#### Scenario: 相机 AFBC 直接显示

- **WHEN** 相机以 AFBC_V1 输出 4:2:0 或 4:2:2 帧
- **THEN** 该帧可由 Cluster 平面直接显示，颜色与几何正确

#### Scenario: 相机 AFBC 直接编码

- **WHEN** 相机 AFBC_V1 帧进入硬件编码器
- **THEN** 编码器直接消费，不出现 CPU 解压或整帧拷贝

#### Scenario: ISP 不支持 AFBC

- **WHEN** 相机驱动或硬件不支持 AFBC_V1 输出
- **THEN** 相机链路回退线性 YUV，功能可用，限制写入验收记录
