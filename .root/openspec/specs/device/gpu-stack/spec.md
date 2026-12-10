# device/gpu-stack Specification

## Purpose

定义 GPU 从内核驱动到用户态图形接口的完整契约：硬件渲染必须真实生效、缓冲必须能被 GPU 使用、能力声明必须与实测一致，预编译交付必须可追溯，并且任一环节失败都能回到可用的软件路径。

## Requirements

### Requirement: GPU 内核驱动随板级模块交付

板级内核 MUST 以模块形式提供 GPU 驱动，并在启动后暴露渲染节点；驱动缺失时系统 MUST 仍可完成开机。

#### Scenario: 渲染节点存在

- **WHEN** 系统启动完成
- **THEN** 存在 GPU 渲染节点，内核日志显示驱动探测成功，无固件或供电错误

#### Scenario: 驱动缺失

- **WHEN** 板级模块清单不包含 GPU 驱动
- **THEN** 系统仍完成开机并进入软件图形路径，不出现启动挂起

### Requirement: 图形接口由硬件渲染并支持构建期切换

设备 MUST 通过 GPU 完成客户端合成与窗口渲染；图形接口实现 MUST 能通过构建配置切换到其他实现，切换后系统 MUST 仍可启动并显示界面。

#### Scenario: 界面硬件渲染

- **WHEN** 系统启动到界面阶段
- **THEN** 图形接口解析到 GPU 实现，客户端合成与窗口渲染不再由 CPU 图形库承担；设备合成仍由硬件合成器决定

#### Scenario: 切换到软件实现

- **WHEN** 将构建配置指向软件实现，重新构建并刷写后重启
- **THEN** 系统正常启动并显示界面，可用于故障回退

### Requirement: 图形缓冲区可被 GPU 使用

图形缓冲分配结果 MUST 能被 GPU 导入并渲染。线性布局与设备声明为可用的压缩布局（AFBC）MUST 都能被 GPU 导入、采样，并在作为渲染目标时正确写入；压缩布局 MUST 只在 GPU 实际支持对应格式与布局时启用，且设备 MUST 保留线性回退，使 GPU 无法使用压缩布局时系统仍能正常显示。

#### Scenario: 分配并导入

- **WHEN** 合成器分配图形缓冲（线性或设备声明的压缩布局）并交给 GPU 使用
- **THEN** GPU 成功导入该缓冲并完成渲染，画面无错位或花屏

#### Scenario: 分配器不支持目标格式

- **WHEN** 请求的缓冲格式或布局无法由当前分配路径提供
- **THEN** 分配回退到可用格式或线性布局，合成器不崩溃，画面仍可正常输出

#### Scenario: 压缩缓冲写回

- **WHEN** 分配器按设备声明的压缩布局分配缓冲，并将其作为 GPU 渲染目标
- **THEN** GPU 成功写入该缓冲，随后作为纹理采样时颜色与几何均正确

#### Scenario: YUV 压缩缓冲采样

- **WHEN** 视频解码输出 YU08/YU10 AFBC 缓冲并交给 GPU 作为纹理
- **THEN** GPU 成功采样，颜色与线性 YUV 路径一致，不出现花屏或色度错位

#### Scenario: GPU 不支持该布局

- **WHEN** 请求的压缩布局或格式不被 GPU 实现支持
- **THEN** 该缓冲不被交给 GPU，分配回退为线性布局，合成仍能正常完成

### Requirement: 图形能力声明与实测一致

设备 MUST 只声明实际可用的图形接口版本与后端；未经实测的接口 MUST NOT 设为默认。

#### Scenario: GLES 版本声明

- **WHEN** 应用查询图形接口版本
- **THEN** 返回值不高于 GPU 实现实际支持的版本

#### Scenario: 未验证的 Vulkan 后端

- **WHEN** 硬件 Vulkan 后端尚未通过验证
- **THEN** 默认 Vulkan 后端仍为已验证实现，硬件后端仅能通过显式配置启用

### Requirement: 硬件 Vulkan 后端随预编译图形库交付

设备 MUST 交付基于同一 GPU 驱动的硬件 Vulkan 实现，并 MUST 能通过构建配置切换回软件实现；硬件后端未通过实测前 MUST NOT 设为默认。

#### Scenario: PanVK 实测通过

- **WHEN** 以 `ro.hardware.vulkan=panfrost` 构建并刷写后启动
- **THEN** `cmd gpu vkjson` 能枚举到 PanVK 物理设备，Vulkan 应用解析到硬件实现，基础渲染用例通过，系统正常启动

#### Scenario: 回退软件 Vulkan

- **WHEN** 将构建配置切回 `pastel` 并重新构建、刷写
- **THEN** Vulkan 应用仍可运行，系统正常启动

### Requirement: Vulkan 能力项随镜像对外声明

设备 MUST 将 Vulkan 标准系统特性（`android.hardware.vulkan.version`、`android.hardware.vulkan.level`、`android.hardware.vulkan.compute`）安装到 vendor 分区的权限目录，使应用与检测工具能通过 `PackageManager` 识别硬件 Vulkan；声明值 MUST NOT 高于实测的物理设备能力。

#### Scenario: 检测工具识别硬件 Vulkan

- **WHEN** 系统启动完成并查询系统特性
- **THEN** `pm list features` 包含上述 Vulkan 特性，依赖 `PackageManager` 的第三方检测工具能显示硬件 Vulkan 设备

#### Scenario: 声明高于实测能力

- **WHEN** 物理设备只支持 Vulkan 1.0
- **THEN** 特性声明版本 MUST 为 1.0.3，MUST NOT 声明 1.1 或更高，否则 HWUI 会按 `skiavk` 初始化并在版本断言处 abort

### Requirement: GPU 频率随负载调节

GPU MUST 在空闲时降频、负载上升时升频；MUST NOT 固定在最高频率导致常驻高功耗。

#### Scenario: 空闲与负载

- **WHEN** 分别处于无渲染负载与持续渲染负载
- **THEN** GPU 工作频率随之变化，且变化过程无渲染错误

### Requirement: 预编译图形库可追溯与可重建

以预编译形式交付的图形库 MUST 记录上游版本、构建参数、工具链版本与产物哈希，并 MUST 能按记录重建；来源不明的二进制 MUST NOT 交付。

#### Scenario: 交付前记录

- **WHEN** 交付一组预编译图形库
- **THEN** 上游版本、构建参数、工具链版本与每个产物的哈希均可查，且按记录能重建出等价产物

#### Scenario: 来源不明

- **WHEN** 无法说明某个图形库的上游版本或构建参数
- **THEN** 该产物不得进入系统镜像

### Requirement: GPU 在系统挂起与恢复后仍可用

系统挂起并恢复后，GPU MUST 继续可用；MUST NOT 因电源域、时钟或运行时电源管理未恢复导致渲染失败。

#### Scenario: 挂起后恢复

- **WHEN** 系统完成一次挂起与恢复
- **THEN** GPU 渲染节点与调频仍正常，内核日志无 GPU 相关错误

### Requirement: GPU 异常不影响系统可用性

单个 GPU 任务出错或驱动探测失败时，系统 MUST 保持可用；MUST NOT 因 GPU 故障导致内核崩溃或无法回退软件渲染。

#### Scenario: 任务执行出错

- **WHEN** 单个 GPU 任务触发硬件错误
- **THEN** 设备不出现内核崩溃，任务失败并可回退软件渲染，后续任务仍可执行

#### Scenario: 驱动探测失败

- **WHEN** GPU 驱动因资源或固件问题探测失败
- **THEN** 系统正常开机，图形接口回退到软件实现
