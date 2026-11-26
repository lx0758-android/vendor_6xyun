# bootloader/tee-firmware Specification

## Purpose

定义“自建 BL32 替换闭源 BL32”的契约：构建可复现、硬件参数正确、信任根由项目掌握、
内存隔离与熵源真实、引导链可替换可回滚、失败可诊断，并且安全边界必须如实声明。

本能力服务于 `device/tee-stack`：只有 BL32 提供的 TEE 信任根与调用通路可用，
用户 TA 与 KeyMint 才能在安全世界中落地。

## Requirements

### Requirement: BL32 构建必须可复现并与硬件一致

BL32 MUST 能用固定源码版本、固定工具链与固定参数重建；平台参数 MUST 与本机硬件一致，
包括 CPU 核数、GIC 版本与基址、调试串口、TZDRAM/SHMEM 起止地址与大小。
RK3568/RK3566 的平台支持 MUST 以源码形式维护在 OP-TEE 仓库中。

#### Scenario: 重建产物一致

- **WHEN** 在同一源码版本与工具链下重复执行构建
- **THEN** 生成同一份 BL32 镜像，且镜像中 TZDRAM/SHMEM/串口参数与设备实际一致

#### Scenario: 参数与硬件不符

- **WHEN** TZDRAM/SHMEM 或 GIC/串口参数与实际硬件不一致
- **THEN** 构建结果 MUST NOT 被用于刷写；必须先修正参数并重新验证

### Requirement: BL32 必须使用项目自有信任根

BL32 内置的 TA 验签公钥 MUST 来自项目自有的密钥对，MUST NOT 使用 OP-TEE 默认测试密钥；
用户 TA MUST 用对应私钥签名。

#### Scenario: 构建时使用项目密钥

- **WHEN** 构建 BL32 并签名 TA
- **THEN** 两者使用同一项目密钥对，且 BL32 内的公钥指纹与项目公钥一致

#### Scenario: 默认测试密钥

- **WHEN** 有人尝试用 OP-TEE 默认测试密钥作为信任根
- **THEN** 视为不合规，不得进入验证阶段

### Requirement: TZDRAM 必须被硬件隔离

BL32 MUST 在启动时通过 SoC 的 DDR 防火墙把 TZDRAM 标记为安全区域；
MUST NOT 仅依赖“约定不访问”。

#### Scenario: 启动后隔离生效

- **WHEN** BL32 完成平台初始化
- **THEN** DDR 防火墙中包含覆盖 TZDRAM 的安全区域，非安全世界无法读写该区域

#### Scenario: 隔离缺失

- **WHEN** 防火墙配置失败或未执行
- **THEN** 必须显式失败或给出可诊断信息，不得静默继续启动

### Requirement: 熵源必须来自硬件 TRNG

BL32 MUST 从硬件 TRNG 获取随机数；MUST NOT 用固定值、时间戳或伪随机数代替。

#### Scenario: 正常取随机数

- **WHEN** 安全世界请求随机数
- **THEN** 数据来自 TRNG 数据寄存器，且读取失败时返回错误

#### Scenario: TRNG 超时

- **WHEN** TRNG 在限定时间内未完成
- **THEN** 返回失败并记录原因，不得返回常量或复用旧数据

### Requirement: 引导链替换必须可控且可回滚

新 BL32 MUST 以 `tee-os` 形式进入 `u-boot.itb`，替换闭源镜像；
BL31、U-Boot 与分区布局 MUST 保持不变；刷写前 MUST 保留可恢复的原镜像（备份，或可按原厂配置重建），失败时 MUST 能恢复。本阶段不做回滚演练。

#### Scenario: 替换后启动

- **WHEN** 刷入含新 BL32 的 `u-boot.itb`
- **THEN** 引导链正常进入 U-Boot，安全世界初始化完成，串口可见 OP-TEE 版本信息

#### Scenario: 回滚

- **WHEN** 新 BL32 无法启动或验证失败
- **THEN** 用备份或按原厂配置重建的 `u-boot.itb` 恢复，设备回到变更前状态

### Requirement: 用户 TA 加载必须被验证

替换 BL32 后 MUST 用现有 supplicant 与客户端验证用户 TA 可加载、可开会话、可执行命令；
失败 MUST 记录完整返回码与日志。

#### Scenario: 最小 TA 通过

- **WHEN** 用项目密钥签名的最小 TA 经 supplicant 加载
- **THEN** 客户端完成会话与命令调用并得到预期输出

#### Scenario: 签名不匹配

- **WHEN** 用非项目密钥签名的 TA 被加载
- **THEN** 加载被拒绝，并记录可诊断的返回码

### Requirement: 安全边界必须如实声明

本阶段 HUK MUST 来自只读 OTP 预置 key 或零值回退；MUST NOT 写入 OTP 或烧写熔丝。
只读 OTP 路径在 rk3568 flavor 默认启用，但 MUST 只读；空片或读取失败时
MUST 回退零值 HUK 并明确记录实际来源。文档与规格 MUST NOT 对外声称密钥受设备唯一密钥保护，
除非设备上确实读到了非零的预置密钥。

#### Scenario: 文档审查

- **WHEN** 审查本变更的规格与设计
- **THEN** 能找到 HUK 来源（OTP 预置或零值回退）、影响范围与“不写熔丝”的边界

#### Scenario: 对外声明

- **WHEN** 描述当前设备的密钥保护能力
- **THEN** 声明与设备实际读到的 HUK 来源一致，不夸大安全等级

#### Scenario: 禁止写入

- **WHEN** 实现或验证 HUK 路径
- **THEN** 代码中不存在 OTP 写入、熔丝编程或 secure boot 熔丝操作
