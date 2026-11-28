# device/entropy Specification

## Purpose

定义设备在开机早期获得熵源的契约：引导程序与内核至少各提供一条可用通路，使 CRNG 在
用户态首次阻塞式随机数请求之前就绪，并让熵源的选择、质量与失败状态可观测、可固定。

## Requirements

### Requirement: 启动早期必须存在可用熵源

设备 MUST 在 init 第一阶段向内核提供至少一条可用熵源；至少一条通路 MUST 在用户态首次
发起阻塞式随机数请求之前使 CRNG 就绪，不得依赖长时间的中断/定时器 jitter 累积。

#### Scenario: 引导种子通路生效

- **WHEN** 引导程序用硬件 RNG 生成种子并写入设备树 `/chosen/rng-seed`，且内核按默认策略信任该种子
- **THEN** `random: crng init done` 出现在 init 第一阶段首次阻塞式随机数请求之前，时间戳不晚于 2 秒

#### Scenario: 引导种子缺失时由内核硬件熵源兜底

- **WHEN** 引导程序没有提供种子，或种子不被内核信任
- **THEN** 内核在启动早期注册 SoC TRNG 为 `hwrng`，并持续向其输入池记账，CRNG 在 3 秒内就绪

#### Scenario: 两条通路都失效

- **WHEN** 引导种子与内核 `hwrng` 均不可用
- **THEN** CRNG 仍最终就绪，但就绪时间退化到十几秒量级，且该状态 MUST 被视为缺陷而不是可接受的默认行为

### Requirement: 第一阶段的随机数等待不得超过 1 秒

init 第一阶段的任何步骤 MUST NOT 因 CRNG 未就绪而出现超过 1 秒的无日志停顿；
device-mapper 设备的随机 UUID 生成 MUST 在 CRNG 就绪后立即返回。

#### Scenario: 第一个 device-mapper 设备创建

- **WHEN** CRNG 已就绪，init 创建第一个逻辑分区
- **THEN** `Created logical partition ... on device /dev/block/dm-N` 在 CRNG 就绪后 100ms 内出现，
  且 dm-N 的创建日志与 `random: crng init done` 之间不存在秒级空档

#### Scenario: 回归检查

- **WHEN** 抓取一次冷启动的串口日志
- **THEN** 第一阶段相邻日志行的时间戳差不超过 1 秒（模块批量加载的过程日志除外）

### Requirement: 熵源状态必须可观测

设备 MUST 让非安全世界能看到当前可用的 `hwrng` 列表、当前选择、质量声明与是否被用户固定；
熵源缺失或读取失败时 MUST 产生可判定的日志或 sysfs 状态。

#### Scenario: 正常状态可读

- **WHEN** 系统启动完成
- **THEN** `rng_available` 至少包含一个具体设备名，`rng_current` 不为 `none`，
  `rng_quality` 返回该设备声明的质量，`rng_selected` 表明当前选择是否由用户固定

#### Scenario: 熵源失败可判定

- **WHEN** 引导程序的 RNG 不可用或 TEE RNG 读取失败
- **THEN** U-Boot 串口打印 `No RNG device` 或 `Reading RNG failed`，
  或内核日志出现对应的 `HWRNG read failed` 类错误，而不是只表现为“启动慢”

### Requirement: 多个 hwrng 的选择必须可判定且可固定

存在多个 `hwrng` 时，设备 MUST 按质量声明选择当前设备；MUST 允许用户态将当前设备固定为
指定名称，固定后 MUST NOT 被后续注册的高质量设备自动抢占。

#### Scenario: 高质量设备抢占

- **WHEN** 一个质量声明更高的 `hwrng` 在启动过程中完成注册，且用户尚未固定当前设备
- **THEN** 该设备成为 `rng_current`，两个设备都保留在 `rng_available` 中

#### Scenario: 用户固定当前设备

- **WHEN** 用户态把 `rockchip-rng` 写入 `rng_current`
- **THEN** `rng_selected` 变为已固定状态，后续注册的更高 `quality` 设备不再替换它

### Requirement: 安全质量偏离必须显式记录

启用被上游判定为低质量的 SoC TRNG MUST 被记录为有意偏离；设备 MUST NOT 对外宣称该
熵源达到密码学质量，且产品化前 MUST 重新评估。

#### Scenario: 检查规格与设计

- **WHEN** 审阅本能力的主规格与本次变更设计
- **THEN** 能看到 RK3566 TRNG 的质量警告、启用理由（开发板启动速度优先）以及复评要求

#### Scenario: 术语与声明

- **WHEN** 设备向外部文档或接口描述自身熵源
- **THEN** 不得把 SoC TRNG 或 TEE 软件 PRNG 描述为“经过认证的密码学熵源”