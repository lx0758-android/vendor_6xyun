# Tasks

## 1. 设备配置与规格

- [x] 1.1 修改 `vendor/6xyun/product/orangepi_3b/etc/fstab.orangepi_3b` 的 `/data` 行：保留 `keydirectory=/metadata/vold/metadata_encryption`，显式写 `metadata_encryption=aes-256-xts`，保留 `fileencryption=software`，并增加 `formattable`；验证：`grep 'by-name/userdata' <fstab>` 同时满足“有 keydirectory、有 metadata_encryption、有 fileencryption=software、有 formattable”
- [x] 1.2 把规格改成“元数据加密 + 文件级加密 + 密钥丢失显式失败 + 能力声明与实测一致”；验证：规格条目与 fstab 实际内容一致，且不包含平台做不到的内联加密/硬件封装密钥声明

## 2. 重建数据分区与首次开机

- [x] 2.1 重建 `/data`（`fastboot erase userdata` 或 `fastboot flash userdata userdata.img`）后开机；验证：`/data` 成功挂载且是 dm 设备（`mount | grep ' /data '` 显示 `/dev/block/dm-*`，即 `mapper/userdata` 的解析结果），无 `Invalid f2fs superblock`。注意迁移未完成时的失败签名不可预期（本次曾观察到 `reboot,netbpfload-missing`，也可能是别的，不保证进 recovery），判据以 `/data` 挂载与加密属性为准
- [x] 2.2 检查加密状态；验证：`getprop ro.crypto.state` 为 `encrypted`，`getprop ro.crypto.type` 为 `file`，`getprop ro.crypto.metadata.enabled` 为 `true`
- [x] 2.3 检查密钥服务；验证：`keystore_cli_v2 generate --name=enc_check --seclevel=tee` 成功，`sign-verify` 通过，`delete` 后 `exists` 为 no，且 `/data/misc/keystore` 数据库存在

## 3. 语义与故障注入验证

- [x] 3.1 单独擦除 `/metadata` 并重启；验证：按规格**显式失败**（`/data` 不被挂载，日志出现 `No key found in /metadata/vold/metadata_encryption/key` 或等价信息），不出现静默重建；随后重建 `/data` 能正常开机
- [x] 3.2 单独擦除 `/data` 并重启；验证：一次开机完成格式化、元数据密钥生成、dm 设备创建与挂载
- [x] 3.3 抽查离线可见范围；验证：对 `/dev/block/by-name/userdata` 原始内容检索时，文件内容、文件名与目录结构相关痕迹均不可读（标记串命中数为 0），结果与规格描述一致

## 4. 回归与回滚

本轮跳过：见 `## Workflow follow-up`。

## Workflow follow-up

- 4.1 与硬件 TEE 变更共存验证：跳过。待 `orangepi-3b-optee-bringup` 落地后再复查“元数据密钥与 FBE 密钥仍经密钥服务封装”。
- 4.2 回滚演练：跳过。需要时按迁移步骤（恢复旧配置 + 重刷 vendor + 重建 `/data`）执行。
- 本变更只改设备 fstab，不修改上游 AOSP；若将来需要“单擦 metadata 也能开机”，另起变更并通过 `vendor/6xyun/source/patches/` 给 `fs_mgr`/`vold` 增加“密钥缺失即重建 + 明确确认”逻辑。
- f2fs 增强（`gc_merge`、`atgc`、`age_extent_cache`、压缩）与加密正交，作为后续独立变更评估。
- 在本项目评审要求满足后归档本变更。