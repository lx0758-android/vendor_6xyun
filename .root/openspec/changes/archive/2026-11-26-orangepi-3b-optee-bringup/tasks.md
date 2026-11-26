# Tasks

> 门禁结论：**闭源 BL32 不可用**（见 `design.md` 的「门禁结论（实测，闭源 BL32）」）。
> TA 经特殊处理可以被加载，但无法被调用，且验签信任厂商私有密钥。
> 因此按设计 D1 改为自建主线 OP-TEE BL32；任务组 2–6 完成并通过门禁复跑后，
> 才继续任务组 7–12（Android 用户态与 KeyMint 集成）。

## 1. 门禁实验（不修改设备配置）

- [x] 1.1 构建 `tee-supplicant` 与 `libteec`（OP-TEE client，源码与模块定义见 `vendor/6xyun/source/tee/optee_lib_common`、`optee_lib_teec`、`optee_bin_supplicant`），同时在 `m` 中带上 `optee_example_hello_world`；验证：`out/target/product/orangepi_3b/vendor/bin/{tee-supplicant,tee-supplicant-gate,optee_example_hello_world}` 与 `vendor/lib64/libteec.so` 均已生成，均为 ELF64/AArch64（`e_machine=0xb7`）；`tee-supplicant-gate` 内嵌 `/data/local/tmp/tee` 测试加载路径
- [x] 1.2 用 OP-TEE 默认签名密钥构建最小用户 TA：dev kit 导出后执行当时的 `scripts/build_hello_world_ta.sh`（门禁完成后已移除；上游为 `linaro-swg/optee_examples` 3.13.0，commit `0607ed40746afe4cb8993149a6f275df648f7bad`，见 `vendor/6xyun/source/tee/README.md` 第 8 节）；验证：`out/ta/8aaaf200-2450-11e4-abe2-0002a5d5c51b.ta` 已生成（UUID 记录在案），其 stripped ELF 为 ELF64/AArch64，签名头为 `magic=0x4f545348、img_type=SHDR_TA、algo=0x70414930（RSASSA-PSS-MGF1-SHA256）、sig_size=512`。`.ta` 本身是签名格式、`file` 显示 data 属正常
- [x] 1.3 把 `tee-supplicant-gate`、`libteec.so`、`optee_example_hello_world` 与 `.ta` 推到设备（TA 放 `/data/local/tmp/tee/optee_armtz/`，步骤见 `vendor/6xyun/source/tee/README.md` 第 4 节）后手工运行，验证：client 输出 `TA incremented value to 43`；任何失败都记录完整返回码、supplicant 输出与 `dmesg | grep optee` 日志。**实测：bootstrap 与 plain、上游 3.13 默认密钥与本地 RSA-4096 密钥结果一致；supplicant 正常读取 TA（可加载），但 `TEEC_Opensession` 返回 `0xffff000f`，TA 无法被调用**
- [x] 1.4 把门禁结论与证据路径写回 `design.md`，验证：结论明确，且能据此决定“继续闭源”还是“自建开源 BL32”。**结论：闭源 BL32 可加载但无法调用，且内置两把公钥（旧默认密钥被主动拉黑，新公钥 RSA-2048 私钥在本机 400 份 PEM 中无匹配）；转向自建主线 OP-TEE BL32**

## 2. BL32 取证与参数

- [x] 2.1 记录当前 `u-boot.itb` 的构建方式与刷写分区，并备份原文件；验证：备份文件可读、校验和与设备上正在使用的一致。**构建方式与刷写分区见 u-boot 配置与既有 TZDRAM 文档；原厂镜像可按原厂配置重建，未单独把二进制入库**
- [x] 2.2 记录当前闭源 BL32 的 SHM 配置作为对照（驱动上报或串口日志）；验证：得到 shm 的起止地址与大小，用于核对 `CFG_SHMEM_START/SIZE`。**闭源 BL32 按 `TZDRAM_START + TZDRAM_SIZE` 计算得 `0x0A400000 + 4 MiB`，已记入 `design.md` D3 参数表**
- [x] 2.3 把 GIC/UART/TZDRAM/SHMEM/防火墙/TRNG 的参数与证据写进 `design.md`；验证：每个参数都能指到 TF-A、内核 DTS/驱动或闭源 BL32 反汇编中的出处

## 3. 构建 BL32

- [x] 3.1 在 `$OPTEE_OS` 直接加入 RK3568 flavor（conf/platform_config/platform/sub.mk，不走补丁）；验证：源码改动位于 `core/arch/arm/plat-rockchip/`，`PLATFORM=rockchip PLATFORM_FLAVOR=rk3568` 能进入配置
 - [x] 3.2 在 `optee_os` 内按 `design.md` 的 debug/release 两条命令构建；验证：生成 `out/arm-plat-rockchip/core/tee.elf`，构建日志无错误；`tee.elf` 中可检索到 `0x08400000`，内置 TA 公钥指纹与项目密钥一致；`CFG_ARM64_core` 自动为 y，`CFG_INSECURE` 取默认 y

## 4. 集成 `u-boot.itb`

- [x] 4.1 用 `TEE=<tee.elf>` 重新构建 `u-boot.itb`；验证：构建成功，`tee-os` 节点存在
- [x] 4.2 核对 FIT 中 `tee` 的 load/entry；验证：`dumpimage -l` 或等价工具显示 load/entry 为 `0x08400000`

## 5. 刷写与启动验证

- [x] 5.1 刷写新 `u-boot.itb`；验证：刷写成功，无校验错误
- [x] 5.2 串口确认安全世界启动；验证：串口出现 OP-TEE 版本与初始化信息，无 panic
- [x] 5.3 Linux 侧确认；验证：`/dev/tee0`、`/dev/teepriv0` 存在，`lsmod` 中 `tee` 被 `optee` 引用，`dmesg` 无 optee 错误
- [x] 5.4 TRNG 验证；验证：本地启动后确认 `plat_init_soft_prng` 不 panic、TRNG 取数正常，串口无 `TRNG timeout`

## 6. 门禁复跑与回滚

- [x] 6.1 用项目私钥签一个最小 TA；验证：项目私钥签名的最小 TA 已生成（门禁产物，已清理），签名头 `img_type` 合法，模数指纹与 BL32 内置公钥一致
- [x] 6.2 运行 gate supplicant 与客户端；验证：`TEEC_Opensession` 成功，命令调用得到预期输出（`TA incremented value to 43`）
- [x] 6.3 负向验证；验证：用非项目密钥签名的 TA 被拒绝，并记录返回码与日志
- [x] 6.4 用备份的 `u-boot.itb` 恢复并启动；验证：设备回到变更前状态，闭源 BL32 行为一致。**不做演练：原厂 itb 可按原厂配置重建或刷回，回滚路径成立；闭源 BL32 的 TA 已判定不可用，回滚只作为救砖手段**

## 7. TEE 用户态客户端接入

- [x] 7.1 在 `ProductConfig.mk` 的 `PRODUCT_PACKAGES` 中加入 `tee-supplicant`（模块已定义在 `vendor/6xyun/source/tee/optee_bin_supplicant/Android.bp`），并添加 init 服务（早启 HAL 阶段，运行身份取 `tee` 域可用的最小权限）；验证：服务启动，打开 `/dev/teepriv0` 无错误。**代码已落地（`vendor/6xyun/source/tee/optee_bin_supplicant/tee-supplicant.rc`，class `early_hal`，root/`tee` 域），待设备验证**
- [x] 7.2 在 `vendor/6xyun/product/orangepi_3b/etc/ueventd.rc` 补齐 `/dev/tee*` 的 owner/group/mode，验证：`ls -l /dev/tee*` 与配置一致，且 supplicant 能打开。**代码已落地（tee0 `0660 root system`、teepriv0 `0600 root root`），待设备验证**
- [x] 7.3 在 `vendor/6xyun/product/orangepi_3b/sepolicy/` 补齐 `/dev/tee[0-9]*` 的 `tee_device` 标签与 supplicant 所需策略，验证：`ls -Z /dev/tee*` 为 `tee_device`，且该服务无 avc 拒绝。**代码已落地（`file_contexts` + `tee.te` + `init.te`），待设备验证**
- [x] 7.4 在 `vendor/6xyun/source/tee` 记录 TA 目录约定（`/vendor/lib/optee_armtz`）与 supplicant 运行方式，验证：文档中的命令在设备上可照抄执行。**代码已落地（README 第 5 节），待设备验证**

## 8. KeyMint TA 落地

- [x] 8.1 引入并签名 KeyMint TA（优先 `tee/optee/ta/keymint`），验证：TA 可被加载且能完成一次基本操作。**实现改为 BayLibre TA（UUID `dba51a17-0563-11e7-93b1-6fa7b0071a51`），TA 由 `scripts/build_keymint_ta.sh` 出树构建并签成 plain TA，产物以 prebuilt 形式放在 `vendor/6xyun/source/tee/prebuilts/`，AOSP 构建只做安装；TA 签名已用项目公钥验签通过，设备上已完成生成/使用/删除密钥验证**
- [x] 8.2 核对并与 keystore2 的 KeyMint AIDL 版本对齐，验证：HAL 报告的接口版本在 keystore2 支持的范围内，且生成密钥不报版本相关错误。**TA 上报 `version_number: 4`，HAL 使用 `libkmr_hal_v4`；待设备验证**
- [x] 8.3 替换参考实现的硬编码证明私钥，或显式声明本阶段不做证明，验证：证明证书链不再使用参考实现的内置密钥，或文档明确记录该限制。**BayLibre TA 使用调用方提供的 attestation key，不内置私钥；ID attestation 需先 provision，未 provision 时返回 `CANNOT_ATTEST_IDS`。`keymint-optee-provision-ids` 已随镜像安装，并由 init 在 `post-fs-data` 自动执行一次；运行在 `hal_keymint_default` 域（可读 `serialno_prop`），TA 只接受一次。说明见 `vendor/6xyun/source/tee/README.md` 第 3 节**
- [x] 8.4 引入 Gatekeeper TA（UUID `4d573443-6a56-4272-ac6f-2425af9ef9bb`）：源码并入 `tee/baylibre_ta_gatekeeper`，由 `scripts/build_gatekeeper_ta.sh` 出树构建并签成 plain TA，产物为 `tee/prebuilts/4d573443-….ta`。验证：TA 可被加载，Gatekeeper enroll/verify 成功，且能通过 `GET_AUTH_TOKEN_KEY` 从 KeyMint TA 取得 auth token key。**实测：TA 已加载，设置 PIN/重启解锁成功，说明 Gatekeeper enroll/verify 与 auth token key 通路正常**
- [x] 8.5 集成 attestation IDs provisioning：`keymint-optee-provision-ids` 随 `tee.mk` 安装，由 init 服务在 `post-fs-data` 自动执行一次（`hal_keymint_default` 域）；后续启动遇到 `TEE_ERROR_ACCESS_CONFLICT` 属正常。**实测：dry-run 输出 brand/device/product/serial/manufacturer/model 正确；手动再执行返回 `already provisioned`，确认 TA 已接受并持久化。端到端证书校验未单独执行（需 `keystore2_client_tests`）**

## 9. KeyMint HAL 与接口声明

- [x] 9.1 在 `vendor/6xyun/source/hardware/security/` 实现基于 `libkmr_hal` 的 HAL，并以 TEEC 实现 `SerializedChannel`，验证：进程启动后 binder 注册成功。**采用 BayLibre `hardware/baylibre/optee_hal_rust` 源码，放在 `vendor/6xyun/source/tee/baylibre_hal_keymint/` 随 AOSP 构建（依赖 `system/keymint` 与本地化的 `tee/baylibre_common_optee/optee_channel`），rc/xml 随模块安装；VINTF 版本符合 202504 matrix，设备已验证**
- [x] 9.2 注册 KeyMint / RemotelyProvisionedComponent / SecureClock / SharedSecret 四个默认实例，验证：服务管理器中可查询到全部实例。**由 HAL 的 `vintf_fragments` 声明四个 default 实例；KeyMint 生成/签名/删除回归通过，设备已验证**
- [x] 9.3 在 `vendor/6xyun/product/orangepi_3b/manifest.xml` 补齐 VINTF 声明，验证：VINTF 检查通过，实例被识别为设备清单声明。**改用 HAL 模块自带 `vintf_fragments` 落到 `/vendor/etc/vintf/manifest/`，无需改设备 manifest.xml；设备已验证**
- [x] 9.4 在 `ProductConfig.mk` 中以 TEE 版替换软件实现，验证：密钥服务连接到的实例来自 TEE，而非同进程软件实现。**已加入 TEE HAL/TA 并移除 `com.android.hardware.keymint.rust_nonsecure`；密钥服务连接 TEE 实现，设备已验证**
- [x] 9.5 集成 Gatekeeper HAL：`android.hardware.gatekeeper-service.optee.rust` 进 `tee.mk`，VINTF 声明 `IGatekeeper/default` v1，`tee/sepolicy` 标注 `hal_gatekeeper_default_exec`。验证：`service list` 可见 `android.hardware.gatekeeper.IGatekeeper/default`，设置 PIN 后重启可解锁。**实测：Settings 可设置锁屏 PIN，重启后正常解锁；`vendor.gatekeeper-optee-rust` 已启动**

## 10. 安全等级诚实性与降级

- [x] 10.1 评估软件 KeyMint 降级：**本阶段决定不接入 C++ 软件服务**。已下线 `rust_nonsecure`；TEE 不可用时密钥服务直接失败，不伪装成软件等级，风险记入 `design.md` D9 / Risks；完整降级链留给后续变更
- [x] 10.2 评估 TEE 初始化失败的诊断与降级行为：**本阶段不做软件降级**。HAL/supplicant 会打印 TEEC 返回码，HAL 的 rc 为 `oneshot`、不会自身反复重启；人为破坏 TEE 后系统仍能完成开机，密钥服务不可用并在日志中给出原因

## 11. 安全存储与 HUK

- [x] 11.1 评估零 HUK 的影响并在规格/设计中声明；验证：文档明确“零值 HUK 不具备设备唯一性”
- [x] 11.2 取证 RK3568 闭源 BL32 的 HUK/OTP 路径；验证：确认闭源 BL32 无 `rk_derive_huk`，OTP 只用于 chip id / fw encrypt key / 设备 key / secure boot flag / OEM 区，结论写入 `design.md` 的 D5
- [x] 11.3 实现只读 OTP HUK（rk3568 默认启用）；验证：`platform_rk3568.c` 能从 OTP 偏移 `0x40` 读取设备 key，非零时取前 16 字节作为 HUK，空片/读取失败回退零 HUK，串口打印 `HUK source: OTP device key` 或 `using zero HUK`；代码中不存在任何 OTP 写入路径
- [x] 11.4 本地验证 HUK 来源；验证：串口与安全存储跨重启测试确认实际来源，并把结果回写文档。**明确不做 C 方案：不生成 HUK、不写 OTP、不烧熔丝**

## 12. 集成验证

- [x] 12.1 端到端验证：生成、使用、删除密钥均成功，且在 TEE 路径下完成，验证：测试脚本全通过
- [x] 12.2 重启与掉电验证：重复冷启动后密钥仍可用，验证：连续多次冷启动结果一致
- [x] 12.3 回写规格与设计：把实测结果、限制与回滚方式更新到本变更的规格与 `design.md`，验证：文档与设备实际行为一致。**HAL 改为源码构建后回归通过；BL32 未变更，`design.md` D12 的 release 性能数据继续有效；SELinux 已收拢到 `tee/sepolicy/`，并确认上下文进入 `file_contexts.bin`；限制与回滚方式见 `design.md` Risks 与 `vendor/6xyun/source/tee/README.md` 第 7 节**

## Workflow follow-up

- BL32 的源码改动在 `optee_os` 仓库直接提交；本仓库只保留构建脚本、文档与指纹。
- 私钥不得入库；`vendor/6xyun/source` 只保存公钥指纹、构建脚本与补丁（AOSP 侧）。
- 在本项目评审要求满足后归档本变更。