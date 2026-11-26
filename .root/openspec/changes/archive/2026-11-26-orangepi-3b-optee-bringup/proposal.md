# Proposal

## Why

当前设备的 KeyStore 由软件 KeyMint 承担：TA 与 HAL 同进程运行、根 KEK 为全零常量、证明私钥硬编码，应用会看到“硬件支持”而密钥材料实际暴露在普通世界（`hardware/interfaces/security/keymint/aidl/default/ta/{lib,soft,attest}.rs`）。硬件侧 TEE 通路本身是通的：开源 TF-A BL31（`SPD=opteed`）、U-Boot 以 `TEE=` 把 BL32 打进 `u-boot.itb`、内核 `tee`/`optee` 模块已加载、`/dev/tee0` 与 `/dev/teepriv0` 就绪。

问题在闭源 BL32（瑞芯微 OP-TEE 3.13.0，v2.18）：

- 用户 TA 经特殊处理**可以被加载**，但**无法被调用**（会话/命令执行失败）；
- 其内置的 TA 验签信任瑞芯微私有密钥，且主动拉黑上游默认测试密钥，项目无法掌握信任根。

因此闭源 BL32 无法承载我们的 KeyMint TA。要拿到可控、可用的 TEE 信任根，只能换成**自建的开源 OP-TEE BL32**：用项目自有密钥构建并替换闭源镜像，然后再完成 TEE 用户态接入与 KeyMint 落地。

## What Changes

- **替换 BL32**：给主线 OP-TEE（`$OPTEE_OS`，`4.11.0-223-gb285235a0`）新增 `PLATFORM_FLAVOR=rk3568`，用项目 RSA-4096 私钥构建 BL32，以 `TEE=<tee.elf>` 重建 `u-boot.itb` 替换其中的闭源 BL32；BL31、U-Boot 与分区布局不变。
- **门禁复跑**：替换后先用最小用户 TA 验证“可加载且可调用”，确认信任根已回到项目。
- 新增 `device/tee-stack` 能力，把“硬件通路 → 用户 TA 加载 → KeyMint 在 TEE 中运行 → HAL/VINTF/SELinux”固定成可验证的行为契约。
- 引入 TEE 用户态客户端：`tee-supplicant` 与 `libteec`，用户 TA 目录固定为 `/vendor/lib/optee_armtz`。
- 提供运行在 TEE 内的 KeyMint（TA + HAL），替换软件实现 `com.android.hardware.keymint.rust_nonsecure`。
- 修正安全等级声明：非硬件实现 MUST NOT 声称 `TrustedEnvironment`；降级路径改用 AOSP 自带、显式报告软件等级的 C++ 实现，避免修改上游源码。
- 补齐 TEE 设备节点的 SELinux 标签、ueventd 权限与服务运行身份。
- **显式披露安全边界**：rk3568 默认启用只读 OTP HUK；空片回退零值。不写熔丝、不做设备密钥生成，实际来源必须如实记录。
- 回滚：保留原 `u-boot.itb`，可一键恢复闭源 BL32。

## Capabilities

### New Capabilities

- `bootloader/tee-firmware`: 自建 BL32 的可复现构建、硬件参数与隔离、信任根、引导链集成、验证与回滚边界。
- `device/tee-stack`: TEE 硬件通路、用户 TA 加载与签名策略、KeyMint 在安全世界中的运行与暴露、TEE 服务的权限最小化与失败降级。

### Modified Capabilities

## Impact

- 独立仓库：`$OPTEE_OS` 直接承载 RK3568 flavor 源码改动与构建（由用户提交），本项目只记录参数与结论，不建立构建依赖。
- 设备配置：`vendor/6xyun/product/orangepi_3b/{ProductConfig.mk, manifest.xml, sepolicy/, etc/ueventd.rc}`
- 厂商代码：`vendor/6xyun/source/tee/` 采用 `厂商_功能_具体名称` 组织：`baylibre_hal_keymint`、`baylibre_hal_gatekeeper`、`baylibre_ta_keymint`、`baylibre_ta_gatekeeper`、`baylibre_common_optee`（公用 TA 代码、channel、`lib_teaclave_sdk` 与 `lib_crates`）；`scripts/` 放出树构建脚本；`prebuilts/` 放已签名 `.ta`；`optee_lib_common/`、`optee_lib_teec/`、`optee_bin_supplicant/` 分别放公共头文件、libteec、tee-supplicant。部署后为 `/vendor/bin/tee-supplicant`、`/vendor/lib64/libteec.so`、`/vendor/lib/optee_armtz/`
- KeyMint TA/HAL：TA 源码分别在 `vendor/6xyun/source/tee/baylibre_ta_keymint` 与 `baylibre_ta_gatekeeper`，公用部分在 `baylibre_common_optee`，Teaclave SDK 副本在 `vendor/6xyun/source/tee/baylibre_common_optee/lib_teaclave_sdk`，不再依赖 `vendor/baylibre`、`external/rust` 的 repo 项目；TA 产物在 `vendor/6xyun/source/tee/prebuilts/<uuid>.ta`（预编译），HAL 在 `vendor/6xyun/source/tee/baylibre_hal_*`（源码，AOSP 构建期编译）。安装入口统一为 `vendor/6xyun/source/tee/tee.mk`
- 系统接口：KeyMint / RemotelyProvisionedComponent / SecureClock / SharedSecret 的 AIDL 默认实例，以及 keystore2 的实例选择
- 引导固件：`u-boot.itb` 内的 BL32 被替换；BL31 与 U-Boot 只使用已有能力
- 不修改上游 AOSP 源码；确需修改时走 `vendor/6xyun/source/patches/`
- 安全口径：TA 信任根由项目私钥决定；HUK/安全存储强度本阶段不达标，必须在 `design.md` 与本规格中写明