# device/touch-input Specification

## Purpose
定义触摸输入对 Android 的暴露契约：设备必须能被 Input 识别、坐标与面板一致、能力声明与硬件一致、在挂起恢复后继续可用，并且无硬件时不得产生幽灵设备。

## Requirements

### Requirement: 触摸设备可被 Android 识别

触摸控制器 MUST 以标准 input 设备暴露，包含 `ABS_MT_POSITION_X/Y`、`BTN_TOUCH` 与 `INPUT_PROP_DIRECT`；坐标范围 MUST 与面板当前分辨率一致，并来自设备树配置而不是驱动内硬编码。

#### Scenario: 设备枚举

- **WHEN** 系统启动完成且触摸控制器探测成功
- **THEN** 存在对应的 `/dev/input/event*`，`getevent -l` 能看到触摸坐标与按下/抬起事件

#### Scenario: 坐标映射

- **WHEN** 用户在 800x480 面板上触摸
- **THEN** 触摸位置与 UI 元素一致，不出现方向翻转或比例错误

### Requirement: 触摸能力声明与硬件一致

设备 MUST 只声明实际交付的触摸点数；本期按单点交付时 MUST NOT 声明为多点触摸设备。

#### Scenario: 单点能力

- **WHEN** 驱动按单点配置交付
- **THEN** 框架与应用的触摸能力声明与单点一致，不出现多点手势误判

### Requirement: 触摸方向与面板一致

触摸坐标方向 MUST 与面板实际显示方向一致，包括面板驱动内置的镜像/翻转配置；方向修正 MUST 通过可配置方式完成，而不是写死为某一款屏。

#### Scenario: 方向校验

- **WHEN** 面板存在水平镜像或旋转配置
- **THEN** 在屏幕上滑动时指针跟随手指移动，不出现上下/左右反向

### Requirement: 触摸挂起恢复

系统挂起并恢复后，触摸 MUST 继续可用；MUST NOT 因轮询线程或 I2C 未恢复导致触摸失效或卸载卡住。

#### Scenario: 挂起后恢复

- **WHEN** 系统完成一次挂起与恢复
- **THEN** 触摸仍能上报坐标与按下/抬起事件

#### Scenario: 驱动卸载

- **WHEN** 触摸驱动被停止或卸载
- **THEN** 轮询工作能退出，不出现不可中断的卸载等待

### Requirement: 无触摸硬件时不产生幽灵设备

触摸控制器不存在或探测失败时，系统 MUST NOT 注册可用的 input 设备；MUST NOT 因触摸缺失阻塞开机或产生可被应用误用的输入设备。

#### Scenario: 无触摸控制器

- **WHEN** 触摸控制器不在位或 I2C 探测失败
- **THEN** 系统中不存在对应的功能 input 设备，开机与其他输入不受影响

### Requirement: 触摸设备访问受权限约束

触摸设备 MUST 只对输入子系统与授权进程开放；MUST NOT 让普通应用直接读取原始触摸设备。

#### Scenario: 权限审查

- **WHEN** 检查 `/dev/input/event*` 的访问控制
- **THEN** 普通应用无法直接打开触摸设备，输入事件仍能正常分发
