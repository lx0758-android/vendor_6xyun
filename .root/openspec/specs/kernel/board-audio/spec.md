# kernel/board-audio Specification

## Purpose

定义板级内核必须注册的音频声卡能力，包括板载模拟编解码器与 machine driver、HDMI 音频通路，以及这些能力以板级模块交付、由设备树绑定、不修改共享内核的约束。

## Requirements

### Requirement: 板载模拟声卡可被注册

板级内核 MUST 在启动后注册板载模拟声卡，使系统能通过标准 PCM 设备访问编解码器的播放与采集通路。

#### Scenario: 启动后声卡出现在列表中

- **WHEN** 设备启动完成
- **THEN** 声卡列表中包含由板载编解码器与 machine driver 组成的模拟声卡，名称与设备树声明一致

#### Scenario: 播放设备可打开

- **WHEN** 音频服务打开该声卡的播放 PCM 设备
- **THEN** 打开成功，不返回设备不存在或忙的错误

#### Scenario: 驱动缺失时的表现

- **WHEN** 板级配置未提供编解码器或 machine driver
- **THEN** 声卡列表为空，音频服务打开 PCM 设备失败，评审阶段必须检出

### Requirement: HDMI 音频通路可用

板级内核 MUST 提供 HDMI 的音频接口能力，使显示通路连接后对应的 HDMI 声卡可被注册。

#### Scenario: HDMI 连接后声卡出现

- **WHEN** HDMI 显示器连接并完成链路训练
- **THEN** 声卡列表中出现 HDMI 音频声卡，可被音频服务用于输出

#### Scenario: 未连接时的状态

- **WHEN** 未连接 HDMI 显示器
- **THEN** HDMI 声卡不提供可用输出，且不影响板载模拟声卡工作

### Requirement: 模拟音频驱动以板级模块交付

板载模拟音频的编解码器与 machine driver MUST 以模块形式声明并进入模块加载表，不得依赖共享内核内建，也不得在共享内核配置中新增这些驱动。

#### Scenario: 模块产物存在

- **WHEN** 完成内核构建
- **THEN** 模拟音频编解码器与 machine driver 对应的模块文件存在

#### Scenario: 启动时自动加载

- **WHEN** 设备启动
- **THEN** 模块加载表包含上述音频模块，无需人工介入即可完成声卡注册

#### Scenario: 共享内核保持干净

- **WHEN** 检查共享内核配置中的本地改动
- **THEN** 模拟音频编解码器与 machine driver 未出现在共享内核中

### Requirement: HDMI 音频随显示子系统内建

HDMI 音频接口 MUST 与显示子系统的 HDMI 控制器一同内建，不得作为板级模块交付。

#### Scenario: 内建后无需模块加载

- **WHEN** 完成内核构建
- **THEN** 构建产物中不存在 HDMI 音频接口模块，该能力随共享内核镜像提供

#### Scenario: 未连接显示器时互不影响

- **WHEN** 设备启动且未连接 HDMI 显示器
- **THEN** 板载模拟声卡仍正常注册与播放，HDMI 音频不影响其他声卡

#### Scenario: 以模块方式交付时被检出

- **WHEN** 构建产物中出现 HDMI 音频接口模块
- **THEN** 判定为方案回退，必须在评审阶段修正为内建

### Requirement: 声卡参数由设备树与产品配置决定

声卡与编解码器的绑定、时钟、引脚与输出形态 MUST 由设备树和产品配置描述，内核驱动不得内嵌特定板卡的常量。

#### Scenario: 更换编解码器不需要改驱动

- **WHEN** 板卡更换为另一种受支持的编解码器
- **THEN** 只需调整设备树与产品配置即可完成适配，无需修改内核驱动源码

#### Scenario: 设备树绑定生效

- **WHEN** 内核按设备树解析音频节点
- **THEN** 编解码器与控制器通过设备树中的引用完成绑定，日志中不出现缺少时钟或缺少 sound-dai 的错误