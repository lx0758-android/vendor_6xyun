# device/tee-stack Specification

## Purpose

定义设备从 EL3 安全固件到 Android KeyStore 的 TEE 契约：硬件通路与用户 TA 的加载、签名与调用必须先被验证，KeyMint 必须运行在安全世界，安全等级声明必须诚实，权限必须最小化，失败路径必须显式且可判定。

## Requirements

### Requirement: TEE 硬件通路必须先于集成被验证

设备 MUST 在接入任何 Android 服务之前证明 TEE 通路可用：内核 TEE 驱动加载成功、TEE 字符设备存在，且与安全世界的 SMC 协商通过。

#### Scenario: 驱动与设备就绪

- **WHEN** 系统启动完成
- **THEN** `tee` 与 `optee` 模块已加载，存在 TEE 字符设备，且模块引用关系能证明 OP-TEE 驱动已挂到 TEE 核心上

#### Scenario: 协商失败

- **WHEN** 安全世界未响应，或能力与共享内存协商失败
- **THEN** 不产生 TEE 字符设备，集成 MUST 停止，而不是继续接入上层服务

### Requirement: 用户 TA 的加载、签名与调用能力必须先行确认

设备 MUST 在引入 KeyMint TA 之前，用最小用户 TA 验证安全固件是否接受第三方签名，并且
TA 能被真正调用；验证结果 MUST 被记录，并作为路线选择的依据。

#### Scenario: 最小 TA 加载并调用成功

- **WHEN** 使用项目签名密钥签名的最小 TA 经 supplicant 加载并调用
- **THEN** TA 返回预期结果，允许继续当前安全固件路线

#### Scenario: TA 无法调用

- **WHEN** TA 能被加载，但会话建立或命令执行失败
- **THEN** 记录返回码、supplicant 日志与安全世界证据，当前安全固件路线 MUST 停止

#### Scenario: 签名被拒绝

- **WHEN** 安全固件拒绝该 TA 的签名
- **THEN** 记录拒绝码与日志证据，当前安全固件路线 MUST 停止

#### Scenario: 路线切换

- **WHEN** 闭源安全固件无法提供可用的 TA 信任根或调用通路
- **THEN** 改用自建开源 BL32，由项目掌握信任根后重新执行本要求

### Requirement: KeyMint 必须在安全世界中运行

设备 MUST 提供运行于 TEE 的 KeyMint，并通过 `IKeyMintDevice/default` 暴露给密钥服务；密钥材料 MUST NOT 出现在非安全世界。

#### Scenario: 密钥服务选中 TEE 实例

- **WHEN** 密钥服务按可信环境安全等级查找 KeyMint 设备
- **THEN** 连到 TEE 中的实现，而不是软件实现

#### Scenario: 密钥材料不落普通世界

- **WHEN** 生成、使用或删除密钥
- **THEN** 普通世界的进程内存与持久化存储中不出现未封装的密钥材料

### Requirement: 安全等级声明必须诚实

非硬件实现的 KeyMint MUST NOT 声明可信环境或 StrongBox 等级；设备 MUST 只在密钥确实由 TEE 保护时对外报告硬件支持。

#### Scenario: 软件实现

- **WHEN** 设备只有软件 KeyMint 可用
- **THEN** 其安全等级为软件等级，应用不得把密钥判定为硬件支持

#### Scenario: TEE 实现

- **WHEN** KeyMint 运行在 TEE 中
- **THEN** 可以报告可信环境等级，且证明链中的等级字段与该实现一致

### Requirement: TEE 服务权限最小化

TEE 设备节点 MUST 具备专用 SELinux 类型且不可被应用域访问；只有 KeyMint HAL 与 supplicant 可以获得读写权限，且服务运行身份 MUST 与节点权限匹配。

#### Scenario: HAL 可访问

- **WHEN** KeyMint HAL 打开 TEE 设备
- **THEN** 访问被允许

#### Scenario: 应用被拒绝

- **WHEN** 普通应用尝试打开 TEE 设备
- **THEN** 访问被拒绝

#### Scenario: 早启阶段节点权限已就绪

- **WHEN** 系统进入 `late-fs` 并启动 `early_hal`
- **THEN** `/dev/tee0` 已是 `0660 root system`，`/dev/teepriv0` 已是 `0600 root root`
- **AND** 权限设置不依赖只作用于第一阶段节点的 ueventd 规则

#### Scenario: ueventd 规则未生效

- **WHEN** TEE 节点由第一阶段内核模块创建，vendor 的 `ueventd.rc` 来不及应用
- **THEN** init 在 `post-fs` 或更早阶段显式修正节点属主与权限

### Requirement: 失败路径必须显式

TEE 初始化失败时设备 MUST 给出可诊断日志，MUST NOT 静默伪装成硬件支持，且 MUST NOT 使依赖密钥的服务陷入反复崩溃重启。本阶段不要求软件 KeyMint 降级：TEE 不可用时密钥服务可以直接失败，软件降级作为后续变更。

#### Scenario: TEE 启动失败

- **WHEN** 安全固件未启动或 TA 加载失败
- **THEN** 记录失败原因；密钥服务不以硬件等级对外宣称（本阶段允许不可用，不要求软件降级）

#### Scenario: 崩溃循环防护

- **WHEN** TEE 服务在启动期持续不可用
- **THEN** 依赖它的关键服务不得因此进入反复重启

### Requirement: TEE KeyMint 在存储解锁前可用

TEE KeyMint MUST 在存储加密解锁之前完成注册，并按早启 HAL 阶段启动；服务 MUST 在收到首个请求前完成 TEE 通道初始化。

#### Scenario: 早启阶段可用

- **WHEN** 系统进入存储解锁阶段
- **THEN** TEE KeyMint 已作为默认实例存在

#### Scenario: 首次连接

- **WHEN** 密钥服务首次连接 KeyMint
- **THEN** 连接成功，不因通道未初始化而失败

#### Scenario: 存储解锁前加载 TA

- **WHEN** `/data` 尚未挂载，`/data/vendor/tee` 不存在
- **THEN** KeyMint TA 仍能从 `/vendor/lib/optee_armtz` 加载并建立会话
- **AND** 安全世界不得因 TA 版本库、Secure Storage TA store 等可选存储后端缺失而拒绝加载

#### Scenario: 解锁后使用安全存储

- **WHEN** `/data` 挂载完成
- **THEN** TA 的 `TEE_STORAGE_PRIVATE_REE` 数据（密钥、attestation IDs 等）可正常读写
- **AND** TA 二进制加载路径与这些数据的存储路径互不依赖

### Requirement: KeyMint 的 TA 加载不得依赖加密存储

KeyMint TA 二进制 MUST 能在加密存储解锁前从只读厂商分区加载；TA 的持久化数据 MUST 只在存储解锁后访问，两者不得混为一谈。

#### Scenario: 只读路径可用

- **WHEN** 系统在 `/data` 挂载前启动 KeyMint HAL
- **THEN** TA 从 `/vendor/lib/optee_armtz` 加载，且不访问 `/data/vendor/tee`

#### Scenario: 可选存储后端缺失

- **WHEN** REE FS 或 Secure Storage TA store 因存储未挂载而不可用
- **THEN** TA 加载不得被这些后端阻断，也不得把它们当作必要条件

#### Scenario: 版本库不落未挂载存储

- **WHEN** 使用带版本子头的 bootstrap TA
- **THEN** TA 版本库必须位于解锁前可用的存储；否则 MUST 改用不依赖版本库的 plain TA 签名

### Requirement: TEE 启动链路不得与存储解锁形成循环依赖

设备 MUST 保证 KeyMint 在 `/data` 挂载前可用，避免形成 `vold → keystore2 → KeyMint → /data` 的启动死锁。

#### Scenario: 存储解锁依赖 KeyMint

- **WHEN** `vold` 为挂载 `/data` 请求 KeyMint
- **THEN** KeyMint HAL 已完成 binder 注册并能响应请求
- **AND** 该链路不得等待 `/data` 或 `/data/vendor/tee`

#### Scenario: 链路失败可诊断

- **WHEN** KeyMint 在 `/data` 挂载前不可用
- **THEN** 必须记录具体失败点（TA 加载、节点权限、实例注册、环境信息）
- **AND** 不得把依赖它的关键服务拖入无休止重试

### Requirement: KeyMint HAL 的环境信息必须完整

KeyMint HAL MUST 能从系统属性构造完整的 HAL 环境信息；属性缺失或格式错误 MUST 显式失败并指明原因，不得注册不完整的实例。

#### Scenario: 补丁级别属性

- **WHEN** HAL 启动并读取 `ro.build.version.security_patch` 与 `ro.vendor.build.security_patch`
- **THEN** 两者均为 `YYYY-MM-DD` 格式
- **AND** 任一缺失或格式不符时，HAL 记录明确错误并退出

#### Scenario: 实例版本匹配

- **WHEN** VINTF 检查 KeyMint 实例
- **THEN** `IKeyMintDevice` 与 `IRemotelyProvisionedComponent` 的版本在 framework compatibility matrix 范围内

### Requirement: 密钥生成不得因缺少 DICE 链而完全不可用

设备 MUST 在无 DICE/RKP 时为 KeyMint 提供可用于 keyblob 绑定的根信任信息（ROT，可合成）；否则 vold/keystore2 无法生成 `/data` 的 FBE 密钥，系统无法完成启动。

#### Scenario: 无 DICE 时生成密钥

- **WHEN** KeyMint 生成密钥并把 ROT 绑定进 keyblob
- **THEN** 根信任信息可用，密钥生成成功
- **AND** 该 ROT 必须与设备绑定（例如 keyblob 的 KEK 仍由 HUK 派生），不得只放固定明文

#### Scenario: ROT 合成限制

- **WHEN** 设备没有真实 DICE 链、RKP 不可用
- **THEN** 必须记录合成 ROT 的来源与限制
- **AND** 不得据此对外宣称 StrongBox 或可用的远程证明

#### Scenario: 缺少 ROT

- **WHEN** KeyMint 在无 ROT 的情况下收到密钥生成请求
- **THEN** 必须明确返回“根信任信息不可用”，且该失败要能被上层诊断
- **AND** 不得让 vold 反复重试到系统无法启动

### Requirement: 密钥生成不得依赖未挂载的安全存储

KeyMint 在 `/data` 挂载前 MUST 能为 vold 生成普通密钥；rollback-resistant、attestation IDs 等需要持久化存储的能力 MAY 降级或不支持，但 MUST NOT 让普通密钥生成失败。

#### Scenario: vold 生成 FBE 密钥

- **WHEN** vold 在 `/data` 加密前请求 KeyMint 生成密钥
- **THEN** 普通 keyblob 生成成功，不访问 `/data/vendor/tee`
- **AND** rollback-resistant 请求不支持时，vold 能回退到 non-rollback-resistant key 并继续

#### Scenario: 持久化能力降级

- **WHEN** SecureDeletionSecretManager、attestation IDs 等依赖 REE FS 的能力在解锁前不可用
- **THEN** 这些能力明确降级或不支持，不得把 STORAGE_NOT_AVAILABLE 传播成普通密钥生成失败
- **AND** 降级状态要能被日志与上层诊断

### Requirement: 锁屏凭据的 Gatekeeper 通路必须走 TEE

Gatekeeper MUST 通过 OP-TEE TA 实现 `IGatekeeper/default`；Gatekeeper TA MUST 通过
`GET_AUTH_TOKEN_KEY` 从 KeyMint TA 获取 auth token key，不得把凭据校验放到普通世界。

#### Scenario: 设置并验证锁屏 PIN

- **WHEN** 用户设置 PIN 并重启后解锁
- **THEN** Gatekeeper HAL 返回成功，KeyMint 用同一 auth token key 校验 HardwareAuthToken
- **AND** 失败计数由 TEE 侧的 Gatekeeper TA 持久化

### Requirement: ID attestation 可在启动后 provisioning

设备 SHOULD 提供 `keymint-optee-provision-ids`，在 `/data` 可用后把设备身份写入
KeyMint TA；provisioning MUST 不在 `/data` 挂载前执行，且 MUST NOT 阻塞开机。
TA 只接受一次，后续调用返回 `TEE_ERROR_ACCESS_CONFLICT`。

#### Scenario: 未 provisioning

- **WHEN** 应用请求带设备 ID 的 attestation，而 TA 尚未 provisioning
- **THEN** 返回 `CANNOT_ATTEST_IDS`，普通密钥生成不受影响

#### Scenario: provisioning 后

- **WHEN** `post-fs-data` 后执行 provisioning，工具读到 brand/device/serial 等属性
- **THEN** 这些字段可在后续证书的 ID attestation 中查到
- **AND** 重复执行返回 `TEE_ERROR_ACCESS_CONFLICT`，不需要也不允许覆盖

### Requirement: 性能调优不得默认关闭安全防护

设备 MAY 为性能调整优化级别、bignum 窗口与内存池，但 MUST NOT 默认关闭 RSA blinding、CRT hardening、stack protector 等安全防护；所有性能取舍 MUST 记录并与实测一致。

#### Scenario: release 性能配置

- **WHEN** 构建发布用 BL32
- **THEN** 性能参数仅限优化级别、窗口、内存池等不削弱安全性的项
- **AND** `LTC_RSA_BLINDING`、`LTC_RSA_CRT_HARDENING`、`CFG_CORE_STACK_PROTECTOR` 保持开启

#### Scenario: 临时诊断配置

- **WHEN** 为定位性能临时关闭某个安全项
- **THEN** 必须记录临时状态、影响与恢复条件
- **AND** 不得把该临时配置作为发布默认
