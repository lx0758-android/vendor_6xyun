# Proposal

## Why

设备侧加密最初为了“单独擦 `/metadata` 也能开机”，选择了关闭 dm-default-key（metadata 加密）。这是最小可用解，但不是 AOSP 的完整形态。本变更把目标修正为**本硬件能做到的满配**：回到 AOSP 的“元数据加密 + 文件级加密”，补上 `formattable` 自愈，并把“元数据密钥丢失不可恢复”这一语义显式化。这样既能完整复现 AOSP 的启动链与密钥链，也能避免把“密钥丢失”误判成配置缺陷。

## What Changes

- 保留 `keydirectory=/metadata/vold/metadata_encryption`（dm-default-key），并显式写 `metadata_encryption=aes-256-xts`。
- 保留 `fileencryption=software`（软件 FBE）。
- 补 `formattable`：`/data` 被擦除或内容无效时自动重建。
- **BREAKING**：当前 `/data` 是 FBE-only 的明文块设备，启用元数据加密必须重建 `/data`，否则旧内容会被按新密钥错误解密。
- 规格层面修改 `device/first-stage-mount`：加密形态回到“元数据加密 + 文件级加密”，新增“元数据密钥丢失必须显式失败”“加密能力声明必须与实测一致”等要求。
- 不引入平台做不到的能力：`inlinecrypt`、`inlinecrypt_optimized`、`wrappedkey_v0`。

## Capabilities

### New Capabilities

### Modified Capabilities

- `device/first-stage-mount`: 用户数据分区恢复为“元数据加密 + 软件文件级加密 + 可格式化”，并显式化密钥丢失语义与能力声明边界。

## Impact

- 设备配置：`vendor/6xyun/product/orangepi_3b/etc/fstab.orangepi_3b`（一行）
- 数据交付：必须重建 `/data`
- 安全口径：整块设备加密 + 文件级加密；两类密钥均由密钥服务封装；离线读取时内容、文件名、目录结构均不可读
- 不修改上游 AOSP；不涉及 AVB 与证明策略