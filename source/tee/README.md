# TEE 栈

本目录按 **非安全侧 client、BayLibre HAL/TA、公用代码与第三方依赖** 组织：

```text
vendor/6xyun/source/tee/
├── optee_lib_common/          # client 公共头文件/构建选项
├── optee_lib_teec/            # libteec（lib，源码 + Android.bp）
├── optee_bin_supplicant/      # tee-supplicant（bin，源码 + Android.bp + rc）
├── baylibre_hal_keymint/      # KeyMint HAL（源码）
├── baylibre_hal_gatekeeper/   # Gatekeeper HAL（源码）
├── baylibre_ta_keymint/       # KeyMint TA（出树构建）
├── baylibre_ta_gatekeeper/    # Gatekeeper TA（出树构建）
├── baylibre_common_optee/           # 公用代码 + Teaclave SDK + crates.io vendored sources
├── scripts/                   # TA 构建与签名脚本
├── prebuilts/                 # 已签名的 .ta
├── sepolicy/                  # OP-TEE 相关 SELinux
└── tee.mk
```

安装入口只有一个：`vendor/6xyun/source/tee/tee.mk`。产品配置只需：

```make
$(call inherit-product, vendor/6xyun/source/tee/tee.mk)
```

它负责安装 `tee-supplicant`、KeyMint/Gatekeeper TA 与两个 HAL。SELinux 目录在
`tee/sepolicy/`，由 `BoardConfig.mk` 的 `BOARD_SEPOLICY_DIRS` 引入（Board 层变量
不能在 product 文件里设置）；BL32 与内核驱动分别属于 U-Boot 和 GKI fragment。

交付方式：

- TA 是签名镜像，预编译放在 `vendor/6xyun/source/tee/prebuilts/<uuid>.ta`；
- HAL 直接以源码参与 AOSP 构建，位于 `vendor/6xyun/source/tee/baylibre_hal_*/`。

## 1. TEE Client（`optee_lib_*` / `optee_bin_*`）

非安全侧，运行在 Android，负责 `/dev/tee0`、`/dev/teepriv0` 与 supplicant。

```text
optee_lib_common/          # public 头文件、LICENSE、UPSTREAM、公共编译选项
optee_lib_teec/            # 上游 libteec 源码 + Android.bp（lib）
optee_bin_supplicant/      # 上游 tee-supplicant 源码 + Android.bp + rc（bin）
```

调用关系：

```text
KeyMint / Gatekeeper HAL
  → libtee_optee_channel (Rust)
    → libteec (optee_lib_teec)
      → /dev/tee0 → OP-TEE

tee-supplicant (optee_bin_supplicant)
  → /dev/teepriv0，代理 TA 加载 / REE FS / RPMB
```

AOSP 构建期编译：

```bash
m libteec tee-supplicant
```

`tee-supplicant` 常驻，为安全世界代理 TA 加载（`/vendor/lib/optee_armtz`）、
REE FS（`/data/vendor/tee`）、RPMB 模拟和 socket。

## 2. Trusted Application

安全世界代码，不能用 Soong 编译：需要 OP-TEE TA dev kit、Rust/cargo 和签名。
AOSP `m` 只安装 `prebuilts/` 下已签名的 `.ta`，不编译 Rust 源码。

```text
prebuilts/
├── dba51a17-….ta            # KeyMint TA（plain TA，AOSP 构建直接安装）
└── 4d573443-….ta            # Gatekeeper TA（plain TA）
scripts/
├── build_keymint_ta.sh      # KeyMint TA 出树构建 + plain TA 签名
├── build_gatekeeper_ta.sh   # Gatekeeper TA 出树构建
├── sign_ta.py              # plain（默认）/ bootstrap 签名
├── verify_bl32_key.py      # 查 BL32 内置验签公钥是否匹配某把 key
└── verify_ta_key.py        # 校验 TA 签名
baylibre_ta_keymint/         # KeyMint TA crate
baylibre_ta_gatekeeper/      # Gatekeeper TA crate
baylibre_common_optee/             # TA 公用代码与构建期三方依赖
├── ta_common/               # 原 security_ta/common（ta.mk、UUID、stubs）
├── const_oid/               # const-oid 0.9 shim
├── optee_channel/           # HAL/TA 两侧的 channel
├── lib_teaclave_sdk/        # Teaclave SDK 0.7.0
└── lib_crates/              # crates.io vendored sources
```

构建 TA（人工执行）。TA dev kit 是构建期依赖，不入库；脚本优先读
`OPTEE_DEV_KIT_DIR`，否则使用 `optee_os` 的默认导出路径：

```bash
# 从 optee_os 导出 dev kit（release 配置）
cd $OPTEE_OS
make -j$(nproc) CROSS_COMPILE32=arm-linux-gnueabihf- \
  CROSS_COMPILE64=aarch64-linux-gnu- PLATFORM=rockchip PLATFORM_FLAVOR=rk3568 \
  TA_SIGN_KEY=keys/default_ta.pem CFG_INSECURE=y CFG_CC_OPT_LEVEL=2 \
  CFG_CRYPTO_SIZE_OPTIMIZATION=n CFG_CORE_STACK_PROTECTOR=y all
export OPTEE_DEV_KIT_DIR=$PWD/out/arm-plat-rockchip/export-ta_arm64

# 构建并更新两个 TA 的产物
cd -
vendor/6xyun/source/tee/scripts/build_keymint_ta.sh
vendor/6xyun/source/tee/scripts/build_gatekeeper_ta.sh
```

流程：把 `baylibre_ta_*` 与 `baylibre_common_optee` 复制到
`$AOSP_ROOT/out/6xyun/optee-{keymint,gatekeeper}-ta/`，`baylibre_common_optee/lib_teaclave_sdk`
以软链接加入 → 改写 Cargo 里的 AOSP 绝对路径（`kmr-*`/`gk-*`/`hal-wire`、
`android-crates-io`）→ 加载 vendored crates → 用 dev kit + AOSP Rust/clang
构建 → 签成 plain TA → 更新 `vendor/6xyun/source/tee/prebuilts/<uuid>.ta`。

关键约束：

- **plain TA**（`img_type=0`）：KeyMint HAL 是 `early_hal`，必须在 `/data` 挂载前加载；
  bootstrap TA 的 `ta_ver.db` 在 REE FS 上，会导致
  `TEE_ERROR_STORAGE_NOT_AVAILABLE` 和 `vold → keystore2 → KeyMint → /data` 死锁。
  Gatekeeper 虽然不在 early_hal 阶段，但也统一用 plain TA，减少对 REE FS 的依赖；
- TA 的 `TEE_STORAGE_PRIVATE_REE` 数据（密钥、attestation IDs）仍然只在 `/data`
  挂载后的实际密钥操作中访问；
- Gatekeeper TA 通过 `GET_AUTH_TOKEN_KEY`（`0x10000`）向 KeyMint TA 取 auth token key；
- 私钥不入库，默认 `$OPTEE_OS/keys/default_ta.pem`。

## 3. KeyMint / Gatekeeper HAL

两个 HAL 都是 Android 用户态服务，直接以源码参与 AOSP 构建。依赖：

```text
system/keymint                        libkmr_hal_v4 / libkmr_wire（AOSP 上游）
system/gatekeeper                     libgk_hal（AOSP 上游）
baylibre_common_optee/optee_channel   libtee_optee_channel（项目内）
optee_lib_teec                  libteec（AOSP 构建期编译）
```

```text
baylibre_hal_keymint/
├── Android.bp、src/、*.rc、*.xml
├── provisioning/            # attestation IDs provisioning 工具
├── LICENSE、UPSTREAM
baylibre_hal_gatekeeper/
├── Android.bp、src/、*.rc、*.xml
├── LICENSE、UPSTREAM
```

HAL 侧 channel `libtee_optee_channel` 不在硬件仓库里，它在
`baylibre_common_optee/optee_channel`，与 TA 侧共用同一份源码。

构建：

```bash
source build/envsetup.sh
lunch <product>-<variant>
m android.hardware.security.keymint-service.optee.rust
m android.hardware.gatekeeper-service.optee.rust
# 或直接 m vendorimage
```

注意：HAL 与 `system/keymint`、`libbinder_ndk` 的 ABI 绑定；AOSP 升级这些模块后
需要重新构建。

### Attestation IDs provisioning

`baylibre_hal_keymint/provisioning` 的工具会随镜像安装到
`/vendor/bin/keymint-optee-provision-ids`，并由同目录的 init 服务在
`post-fs-data` 自动执行一次。此时 vold 已挂载 `/data`，`tee-supplicant` 已随
`early_hal` 启动，`/data/vendor/tee` 由 supplicant 的 `mkpath` 兜底创建；
它仍在 FBE 早启 KeyMint 路径之后，不会造成启动期存储依赖。

它把 brand/device/product/serial/manufacturer/model（以及可选的 IMEI/MEID）写入
KeyMint TA；TA **只接受一次**，后续开机再执行会返回
`TEE_ERROR_ACCESS_CONFLICT`，服务退出，不影响启动。

默认从属性读取：`ro.product.<name>_for_attestation`、`ro.product.vendor.<name>`、
`ro.product.<name>`，serial 取 `ro.serialno`；也可以用 `--brand`、`--serial` 等
覆盖。需要提前确认属性值时，在设备上手动跑：

```sh
keymint-optee-provision-ids set-attestation-ids --dry-run
```

注意：

- 服务在 `hal_keymint_default` 域运行，`tee/sepolicy` 已放行产品属性读取与 `tee_device`；
- 首次写入后不要再改产品身份属性，否则与 TA 内的值不一致；
- 需要重新 provisioning 时，清 userdata（或 `/data/vendor/tee`）后重启；
- 写入错误只能重置 TA 存储/恢复出厂后重新 provision。

## 4. 三者关系

```mermaid
flowchart LR
    APP["keystore2 / vold"] -->|binder| HAL["KeyMint HAL<br/>tee/baylibre_hal_keymint"]
    LS["LockSettingsService / gatekeeperd"] -->|binder| GK["Gatekeeper HAL<br/>tee/baylibre_hal_gatekeeper"]
    HAL -->|libteec| TEE0["/dev/tee0"]
    GK -->|libteec| TEE0
    SUP["tee-supplicant<br/>optee_bin_supplicant/"] -->|RPC| PRIV["/dev/teepriv0"]
    TEE0 --> BL32["OP-TEE BL32"]
    PRIV --> BL32
    BL32 -->|加载| TA["KeyMint / Gatekeeper TA<br/>tee/prebuilts/*.ta"]
    SUP -->|REE FS| DATA["/data/vendor/tee"]
```

## 5. 依赖

下文的 `$OPTEE_OS` 指本地 OP-TEE 源码树（路径按你的环境设置）：

```bash
export OPTEE_OS=/path/to/optee_os
```


| 依赖 | 用途 | 来源 |
|---|---|---|
| AOSP Rust 1.93.1 | TA 的 cargo 构建 | `prebuilts/rust-toolchain` |
| AOSP clang / ld.lld / llvm-objcopy | TA 链接与 strip | `prebuilts/clang` |
| AOSP prebuilt make | TA 的 `make` | `prebuilts/build-tools` |
| python3 + `openssl` | KeyMint / Gatekeeper TA 的 RSA-PSS 签名 | 系统包 |
| 项目 RSA-4096 私钥 | TA 签名 | 外部，不入库 |
| OP-TEE TA dev kit | TA 的 `libutee`/链接脚本 | `$OPTEE_OS` 导出，构建期依赖，不入库 |
| Teaclave SDK 0.7.0 | TA 的 `optee-utee` | 项目内 `baylibre_common_optee/lib_teaclave_sdk` |
| Rust TA 源码与 vendored crates | KeyMint + Gatekeeper TA | 项目内 `baylibre_ta_*`、`baylibre_common_optee`、`baylibre_common_optee/lib_crates` |
| AOSP `system/keymint` | KeyMint HAL 的 `libkmr_hal_v4`/`libkmr_wire` | AOSP 上游 |
| AOSP `system/gatekeeper` | Gatekeeper HAL 的 `libgk_hal`，TA 的 `gk-ta`/`gk-wire` | AOSP 上游 |

上表的 TA 侧依赖只参与出树构建；`m` 期间编译 `libteec`、`tee-supplicant`、
两个 HAL 及其 `libtee_optee_channel`。

### UPSTREAM 约定

- 每个独立上游组件根目录都有一份 `UPSTREAM`：
  `baylibre_hal_*`、`baylibre_ta_*`、`optee_lib_teec`、`optee_bin_supplicant`、
  `optee_lib_common`、`baylibre_common_optee`、`lib_teaclave_sdk`、`lib_crates`；
- 共享子目录（`baylibre_common_optee/ta_common`、`const_oid`、`optee_channel`）
  由父目录的 `UPSTREAM` 覆盖，不重复放；
- `scripts/`、`prebuilts/`、`sepolicy/` 是本项目文件，不是上游拷贝，没有
  `UPSTREAM`。

## 6. 验证

`tee.mk` 已被产品配置 inherit，构建 vendor 镜像即可：

```bash
m vendorimage
```

镜像侧自查（主机端）：

```bash
ls $OUT/vendor/bin/tee-supplicant
ls $OUT/vendor/lib64/libteec.so
ls $OUT/vendor/lib/optee_armtz/dba51a17-0563-11e7-93b1-6fa7b0071a51.ta
ls $OUT/vendor/bin/hw/android.hardware.security.keymint-service.optee.rust
ls $OUT/vendor/bin/hw/android.hardware.gatekeeper-service.optee.rust
ls $OUT/vendor/lib/optee_armtz/4d573443-6a56-4272-ac6f-2425af9ef9bb.ta
```

设备侧：

```sh
ls -lZ /dev/tee*
ls -l /vendor/lib/optee_armtz
ps -A | grep -E "tee-supplicant|keymint|gatekeeper"
service list | grep -iE "keymint|gatekeeper"
logcat -s keymint-hal-optee-rust:* gatekeeperd:* keystore2:*
keystore_cli_v2 generate --name=optee-test --seclevel=tee
keystore_cli_v2 sign-verify --name=optee-test
keystore_cli_v2 delete --name=optee-test
```

Gatekeeper 额外验证：设置 PIN/图案 → 重启 → 解锁；`gatekeeperd` 日志不应出现
`IGatekeeper` 连接失败。

BL32 构建参数、性能结论与失败排查记录见变更
`vendor/6xyun/.root/openspec/changes/orangepi-3b-optee-bringup/design.md`
（D3、D7、D12）。

## 7. 已知限制

| 限制 | 说明 |
|---|---|
| ID attestation 首次启动前不可用 | `keymint-optee-provision-ids` 由 init 在 `post-fs-data` 自动执行一次；首次启动完成前或未 provision 时返回 `CANNOT_ATTEST_IDS`。TA 只接受一次，清 userdata 后可重来 |
| RKP 不可用 | 没有 DICE 链，`get_dice_info`/`sign_data` 失败 |
| rollback-resistant 不支持 | `sdd_mgr: None`，`/data` 解锁前不能访问 REE FS；vold 回退到普通 key |
| 零 HUK | OTP 设备 key 为空时退回 16 字节零值，KEK 不具备设备唯一性；不写 OTP/熔丝 |
| RSA 性能 | 软件 tomcrypt/mbedtls，无硬件 RSA；2048 位签名约 1.1 秒、生成约 2.3 秒，优先使用 EC |
| 无软件 KeyMint 降级 | TEE 不可用时不会自动切到 C++ 软件实现；密钥服务会失败，但不会写坏数据 |
| GIC redistributor 警告 | BL32 未收到 DT，`gic_init()` 的 GICR base 为 0；当前不影响 SMC 与共享内存 |

## 8. 已移除的门禁测试（备查）

最早的 `hello_world` 只用于验证 BL32 的 TA 加载/签名通路，产品不需要，已从
本仓库删除。需要复现时按下表找回：

| 项 | 值 |
|---|---|
| 上游仓库 | `https://github.com/linaro-swg/optee_examples` |
| 版本 | 3.13.0 |
| commit | `0607ed40746afe4cb8993149a6f275df648f7bad` |
| 日期 | 2020-12-08 |
| 许可证 | BSD-2-Clause |
| 内容 | `hello_world/`（host client + TA，TA UUID `8aaaf200-2450-11e4-abe2-0002a5d5c51b`） |
| 原构建脚本 | `scripts/build_hello_world_ta.sh`（已删，逻辑就是 dev kit + `make` + 签名） |

恢复方式：checkout 上面的 commit，把 `hello_world/` 拷回 `tee/` 下；非安全侧
client 用 Soong 加一个 `cc_binary`，安全侧 TA 继续用 TA dev kit 构建。
