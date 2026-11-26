# Design

## Context

动机见 `proposal.md`。这里记录影响方案的现状、约束，以及“为什么这些参数是这些值”的证据来源。

### 已具备的部分（硬件通路）

```mermaid
flowchart TB
    subgraph FW["引导固件"]
        TPL["U-Boot TPL<br/>rk3566_ddr_1056MHz_v1.26.bin"]
        BL31["BL31<br/>开源 TF-A, SPD=opteed"]
        BL32["BL32<br/>瑞芯微 OP-TEE 3.13.0 (v2.18)<br/>TA 可加载但无法调用"]
        UBOOT["U-Boot proper<br/>CONFIG_OPTEE_IMAGE=y"]
    end
    subgraph KERN["内核"]
        TEE["tee.ko"]
        OPTEE["optee.ko / optee_rng.ko"]
    end
    subgraph REE["Android 用户态"]
        DEV["/dev/tee0, /dev/teepriv0"]
        SUP["tee-supplicant（缺失）"]
        TA["/vendor/lib/optee_armtz（缺失）"]
    end
    TPL --> BL31 --> BL32 --> UBOOT --> KERN
    OPTEE --> DEV
    SUP --> TA
```

- TF-A 的 RK3568 平台已定义 `PLAT_SKIP_OPTEE_S_EL1_INT_REGISTER`（`external/trusty/arm-trusted-firmware/plat/rockchip/rk3568/platform.mk:106`），即支持把 BL32 交给 OP-TEE 接管。
- BL31/BL32 由 U-Boot 的 binman 打进 `u-boot.itb`（`bootloader/u-boot/build/..binman_stamp.cmd`：`atf-bl31-path=../arm-trusted-firmware/build/rk3568/debug/bl31/bl31.elf`、`tee-os-path=../rkbin/bin/rk35/rk3568_bl32_v2.18.elf`）。
- TZDRAM 三处一致：DTS `secure_ddr: optee@8400000`（32 MiB）、`include/configs/orangepi-3b-rk3566.h:89-91`、`CONFIG_OPTEE_TZDRAM_SIZE=0x02000000`（`configs/orangepi-3b-rk3566_defconfig:100`）。
- 内核侧：`CONFIG_TEE=m` / `CONFIG_OPTEE=m`（`kernel-6.18/common/arch/arm64/configs/orangepi3b_gki.fragment:157-158`），`tee.ko` → `optee.ko` 加载顺序已在 `modules.load` 中固定。
- 设备侧实测：`/proc/devices` 显示 `503 tee`；`/dev/tee0`=`503:0`、`/dev/teepriv0`=`503:16`；`lsmod` 显示 `tee` 被 `optee,scmi_transport_optee,optee_rng` 引用。
- 由于 `optee_probe()` 在创建设备节点之前完成 UID/版本/能力/共享内存协商（`kernel-6.18/common/drivers/tee/optee/smc_abi.c:1720`），节点存在即可证明 SMC 通路已通。

### 缺失的部分

| 缺口 | 现状 |
|---|---|
| 可用的 TEE 信任根 | 闭源 BL32 虽然能让 TA 被加载（经特殊处理），但 TA 无法被调用；其验签信任厂商私有密钥，项目无法掌握 |
| 自建 BL32 | 主线 OP-TEE `4.11.0-223-gb285235a0` 的 `plat-rockchip` **没有 rk3568/rk3566 flavor**，需要补平台支持 |
| TEE 用户态客户端 | 源码已 vendor 到 `vendor/6xyun/source/tee/optee_lib_common`、`optee_lib_teec`、`optee_bin_supplicant`（3.13.0），分别由各自的 Android.bp 构建；尚未部署到设备 |
| 用户 TA | 无 `/vendor/lib/optee_armtz`；门禁用最小 TA 源码当时已 vendor，由 dev kit 构建（门禁完成后该测试源码已从产品树移除） |
| KeyMint TA | 闭源 BL32 内无 keymaster/keymint 痕迹 |
| TEE 版 KeyMint HAL | 只有 `rust_nonsecure`（TA 与 HAL 同进程） |
| 设备节点权限 | `crw------- root root`，HAL rc 为 `user nobody`，DAC 直接拒绝 |
| SELinux 标签 | `u:object_r:device:s0`，未标为 `tee_device` |
| VINTF | `vendor/6xyun/product/orangepi_3b/manifest.xml` 为空 |
| 证明根 | `BOARD_AVB_ENABLE := false` |
| 设备唯一密钥 | HUK 只读 OTP 偏移 `0x40`；空片回退零值，不写熔丝 |

### 约束

- 不改上游 AOSP；确需改动走 `vendor/6xyun/source/patches/`。
- `optee_os` 是独立仓库，其 RK3568 flavor 直接在该仓库修改并提交；同时在
  `vendor/6xyun/source/patches/optee_os/` 保留补丁作为留档与重建入口。
- 当前 SELinux 为宽容模式（`androidboot.selinux=permissive`），但**宽容模式不绕过文件 DAC 权限**。
- BL31 目前为 `DEBUG=1 LOG_LEVEL=40` 的调试构建。
- 构建/刷写/设备验证由用户执行。

## Goals / Non-Goals

**Goals:**

- 用主线 OP-TEE 自建 BL32，替换闭源镜像，让 TA 的信任根与执行都回到项目手里。
- 建成的 BL32 硬件参数正确、TZDRAM 被 DDR 防火墙隔离、随机数来自硬件 TRNG。
- 引导链可替换、可回滚；失败有串口日志。
- 在可用 TEE 上完成用户态接入，把 KeyStore 的默认 KeyMint 实例切到 TEE，且保持开机可用。
- 让失败可发现：TEE 不可用时不得伪装成硬件支持，也不得把密钥服务拖入重启循环。
- 安全边界如实声明（HUK 只读 OTP，空片回退零值，不写熔丝）。

**Non-Goals:**

- AVB、证明根与 Play Integrity 级别的 attestation。
- Gatekeeper、StrongBox、SecretKeeper、Confirmation UI。
- 用户数据加密策略（`keydirectory=` / `formattable` / metadata 加密）的调整——与本变更解耦，见 Open Questions。
- RPMB、secure boot（OTP 熔丝）、TA 加密。
- 修改 BL31 与 U-Boot 源码（仅使用已有能力）。
- 设备唯一密钥（HUK）的生产级实现（含熔丝写入/生成），本阶段只做只读 OTP 读取。

## Decisions

### D1：TEE OS 基线从闭源 BL32 切换为自建主线 OP-TEE

闭源 BL32 是 OP-TEE 3.13.0 的完整实现，最初按“无需移植 TEE OS”的思路选用。门禁实测推翻了这条路线：

- 用户 TA **可以被加载**（经特殊处理后不再被加载阶段拒绝），但**无法被调用**——安全世界不完成会话建立/命令执行；
- 其内置的 TA 验签信任瑞芯微私有密钥，并主动拉黑上游默认测试密钥；
- 该私钥不在本机任何树上，项目既无法签名 TA，也无法修改验签逻辑。

继续在闭源固件上做任何配置都不会改变“TA 不可用”的事实。自建 BL32 是唯一能把信任根与执行能力收回来的路径：

```mermaid
flowchart TB
    TPL["U-Boot TPL"] --> BL31["BL31<br/>主线 TF-A v2.16<br/>PLAT=rk3568 SPD=opteed"]
    BL31 --> BL32["BL32<br/>主线 OP-TEE 4.11<br/>新增 rk3568 flavor"]
    BL31 --> UBOOT["U-Boot proper<br/>本项目 fork"]
    BL32 --> KERN["Linux optee 驱动"]
    UBOOT --> KERN
```

替代方案：

- **继续闭源 BL32**：TA 无法调用，信任根不可得，已否决。
- **Trusty**：AOSP 生态最全，但树内只有 generic-arm64/vexpress/x86 端口，Rockchip 平台无先例，移植量最大。

### D2：门禁实验（判定闭源 BL32 的 TA 策略）

```mermaid
flowchart TD
    S["构建 optee_client + 最小 TA<br/>用默认签名密钥"] --> P["设备上手工运行 supplicant + client"]
    P --> R{"TA 可加载且可调用?"}
    R -- "是" --> OK["闭源路线继续<br/>进入 KeyMint TA 集成"]
    R -- "否" --> NG["记录返回码与日志<br/>闭源路线停止"]
    NG --> ALT["自建开源 BL32（本变更 D1/D3）"]
```

判定用最小 TA，而不是直接上 KeyMint TA，原因是：KeyMint TA 体积大、依赖安全存储与 RNG，失败时无法区分“签名被拒”和“其他环境问题”。最小 TA 能把失败原因收敛到签名策略与调用通路。

门禁的落地形态（`vendor/6xyun/source/tee/`）：

- 客户端（`libteec`、`tee-supplicant`；门禁用的 hello_world 已移除）用 Soong + AOSP clang 构建，
  源码是上游 3.13.0 的原样拷贝；
- 门禁专用 `tee-supplicant-gate` 变体打开 `TEEC_TEST_LOAD_PATH=/data/local/tmp/tee`，
  使 TA 可以从可写目录加载，**门禁阶段因此不需要改 `/vendor`、ueventd 或 SELinux**；
- TA 无法用 Soong 构建（需要 OP-TEE TA dev kit 的 `libutee`/`user_ta_header`/链接脚本），
  由当时的 `scripts/build_hello_world_ta.sh` 调上游 Makefile 构建（该脚本已随门禁测试源码移除），签名在链接阶段由
  dev kit 的 `ta/arch/arm/link.mk` 用 `keys/default_ta.pem` 完成；
- 门禁以 root 运行 supplicant，直接打开 `/dev/teepriv0`，因此不受当前 `0600 root root`
  与 `device:s0` 标签的影响；这些属于通过门禁后的集成工作（任务组 7）。

### D2 附：bootstrap TA 与 plain TA

`optee_os/scripts/sign_encrypt.py` 默认生成 bootstrap 格式（`img_type=1`，
`SHDR_BOOTSTRAP_TA`），文件布局为 `shdr | hash | sig | uuid+version | image`；
3.13 的 `ree_fs_ta_open()`（`core/kernel/ree_fs_ta.c`）对这类的处理多一步
`check_update_version()`，要用 `TEE_STORAGE_PRIVATE` 读写 `ta_ver.db`。

plain 格式（`img_type=0`，`SHDR_TA`）布局为 `shdr | hash | sig | image`，不碰版本数据库。
门禁里先用上游工具签 bootstrap 格式；若安全世界返回 `0xffff000f`（`TEE_ERROR_ITEM_NOT_FOUND`）
而不是 `0xffff0008`（`TEE_ERROR_SECURITY`），说明**验签已经通过**，失败点在版本数据库/安全存储，
此时用 `vendor/6xyun/source/tee/scripts/sign_ta.py` 重签为 plain 格式复测，把存储因素剥离出去。

**实测修正（重要）**：本设备闭源 BL32 在“签名不匹配”时返回的也是 `0xffff000f`，不是
`0xffff0008`。因此不能用错误码区分“验签失败”和“找不到 TA”，必须结合 supplicant 日志
（是否出现 `Attempt to load` / `TA not found`）与 BL32 内置公钥比对来判断。

### D2 附 2：闭源 BL32 的反汇编证据

`rk3568_bl32_v2.18.elf` 的 `shdr_verify_signature`
（`stp x29,x30,[sp,#-0xc0]!` 起，VA `0x8413d5c`–`0x8414074`）是双密钥逻辑：

- 先用“旧默认密钥”（模数 VA `0x846b0ad`，即上游 3.13 默认测试密钥）验签；
- 验签**成功**时，打印 `TA signd by old default key is not support now! please resign TA!`，
  返回 `TEE_ERROR_ITEM_NOT_FOUND`（`0xffff000f`）——即主动拉黑旧密钥；
- 验签失败时，才回退用第二把模数（VA `0x846b1ad`，紧随其后 256 字节，RSA-2048）再验。

因此闭源 BL32 要求用**瑞芯微的新私钥**重签 TA；该新公钥模数已提取到
（取证时提取的闭源 BL32 第二把公钥模数；取证文件已清理，结论保留在案。）

### D3：在主线 OP-TEE 中直接新增 `rk3568` flavor

源码改动**直接提交到** `$OPTEE_OS`；同一组改动以补丁形式
留档在 `vendor/6xyun/source/patches/optee_os/0001-rk3568-platform-and-crypto.patch`
（`git am` 可重放，补丁头部有中文说明）：

- `core/arch/arm/plat-rockchip/conf.mk`：新增 flavor 段（4 核、GICv3、CE、TZDRAM/SHMEM、
  早期串口）；`CFG_ARM64_core` 与 `CFG_WITH_ARM_TRUSTED_FW` 由 `cortex-armv8-0.mk`
  的 `platform-flavor-armv8=1` 自动 force，`CFG_INSECURE` 保持 `mk/config.mk` 的默认 `y`；
- `core/arch/arm/plat-rockchip/platform_config.h`：新增地址段；
- `core/arch/arm/plat-rockchip/platform_rk3568.c`：防火墙 + TRNG + 只读 OTP/HUK；
- `core/arch/arm/plat-rockchip/sub.mk`：编译新源文件。

为什么用 `cortex-armv8-0.mk`：它负责设置 `platform-flavor-armv8=1`，从而自动打开
`CFG_ARM64_core`、`CFG_WITH_ARM_TRUSTED_FW` 与 `ta_arm64`；RK3588 flavor 同样做法。

参数证据：

| 参数 | 取值 | 依据 |
|---|---|---|
| CPU | 4× Cortex-A55 | RK3566 硬件；TF-A `platform_def.h` 的 `PLATFORM_CLUSTER0_CORE_COUNT=4` |
| GIC | GICv3；GICD `0xFD400000`，GICR `0xFD460000` | RK 内核 `rk356x.dtsi:694`（`arm,gic-v3`，reg 两组） |
| 调试串口 | UART2 `0xFE660000`，64 KiB，1500000，24 MHz | RK 内核 `rk3568-android.dtsi` 的 `earlycon=uart8250,mmio32,0xfe660000`、`fiq-debugger` 波特率 |
| TZDRAM | `0x08400000` + `0x02000000`（32 MiB） | 闭源 BL32 内含 `0x08400000`/`0x02000000` 常量；与既有文档一致 |
| SHMEM | `0x0A400000` + `0x00400000`（4 MiB） | 闭源 BL32 按 `TZDRAM_START+TZDRAM_SIZE` 计算；大小沿用 RK3588 flavor。**启动后需用驱动上报的 shm 配置复核** |
| DDR 防火墙 | `0xFE200000`，区域寄存器 `0x0+4*i`，使能 `0x80`，128 KiB 粒度，共 16 区 | TF-A `plat/rockchip/rk3568/drivers/secure/secure.{h,c}` + `rk3568_def.h:54` |
| TRNG | cryptov2 的 RNG 块：基址 `0xFE380000`，CTL `+0x400`、SAMPLE_CNT `+0x404`、DOUT `+0x410` | 闭源 BL32 内 `0xFE380000` 常量（反汇编 `0x84187b0`）；寄存器布局来自 RK 内核 `rockchip-rng.c` 的 `crypto_v2_read()` |

DDR 防火墙按 128 KiB 粒度、region 1：TF-A 启动时已用 region 0 保护 0–1 MiB 的 BL31 区域；
OP-TEE 的 `platform.c` 会调用 `platform_secure_ddr_region(1, CFG_TZDRAM_START, CFG_TZDRAM_SIZE)`。
RK3568 的防火墙与 RK3588/RK3576 不同：**区域单位是 128 KiB**，使能位在 `0x80`。
实现直接复刻 TF-A `secure.c` 的 `ddr_fw_rgn_config()`：

```c
/* 128 KiB 粒度；RG_MAP_SECURE: top/base 各 15 bit */
io_write32(fw + FIREWALL_DDR_RGN(rgn),
           RG_MAP_SECURE((st + sz) >> 17, st >> 17));
io_setbits32(fw + FIREWALL_DDR_CON, BIT(rgn));
```

若区间未按 128 KiB 对齐、或超出 4 GiB，必须报错而不是“近似”配置。

`platform_config.h` 只列本 flavor 实际被引用的宏，不是 SoC 寄存器总表：

- `main.c` 需要 `GIC_BASE/GIC_SIZE/GICD_BASE/GICC_BASE` 与早期串口的 `CFG_EARLY_CONSOLE_*`
  （后者在 `conf.mk` 里映射到 `UART2_BASE/UART2_SIZE`）；
- `platform.c` 用 `CFG_TZDRAM_START/SIZE`；本 flavor 的 `platform_rk3568.c` 用
  `FIREWALL_DDR_BASE/SIZE` 与 `TRNG_S_BASE/SIZE`；
- GICv3 不需要 GICC，但 `main.c` 的 `gic_init()` 仍会传 `GICC_BASE`，因此必须定义（置 0）；
- 未启用的功能不声明宏：UART0/1/3（早期串口只用 UART2）、DSU 防火墙（RK3568 的 TF-A 只配 DDR 防火墙，
  没有 DSU 相关定义）不声明；OTP/HUK 使用独立的只读驱动，不启用 `CFG_ROCKCHIP_OTP`。

TRNG 一次取 32 字节：写 `SAMPLE_CNT=100` → 写 `CTL = (256BIT | SLOWER_RING0 | ENABLE | START) | 0xFFFF << 16`
（值在低 16 位，写掩码在高 16 位）→ 轮询 `START` 清零 → 从 `DOUT` 读 8 个字按大端展开 → 写 `0xFFFF << 16` 关闭。
超时返回 `TEE_ERROR_BUSY`，不复用旧数据。

构建在独立仓库内完成，本项目不引入脚本、模块或构建依赖。实测可用命令：

```bash
cd $OPTEE_OS

# debug
make \
    -j$(nproc) \
    CROSS_COMPILE32=arm-linux-gnueabihf- \
    CROSS_COMPILE64=aarch64-linux-gnu- \
    PLATFORM=rockchip \
    PLATFORM_FLAVOR=rk3568 \
    TA_SIGN_KEY=keys/default_ta.pem \
    CFG_TEE_CORE_LOG_LEVEL=4 \
    CFG_TEE_TA_LOG_LEVEL=4 \
    DEBUG=1 \
    all

# release
make \
    -j$(nproc) \
    CROSS_COMPILE32=arm-linux-gnueabihf- \
    CROSS_COMPILE64=aarch64-linux-gnu- \
    PLATFORM=rockchip \
    PLATFORM_FLAVOR=rk3568 \
    all

# 产物：out/arm-plat-rockchip/core/tee.elf（O 默认即 out）
```

`-j$(nproc)` 放在变量赋值之前实测可用。最终 `tee.elf` 以**最后一条**构建命令的配置为准；
切换 debug/release 前建议清掉 `out/arm-plat-rockchip`，避免旧对象混用。

不需要显式指定 `CFG_ARM64_core`（由 `platform-flavor-armv8=1` 自动 force）和
`CFG_INSECURE`（`mk/config.mk` 默认 `y`）。若要关闭 `CFG_INSECURE`，需要同时把
`TA_SIGN_KEY` 换成非 `keys/default_ta.pem` 的路径，并确认 REE FS 的单调计数器/RPMB 可用。

`tee.elf` 留在 `optee_os` 仓库内，U-Boot 构建时用绝对路径注入 `TEE=`。

### D4：项目自有密钥即 BL32 的信任根

BL32 编译时把 `keys/default_ta.pem` 的公钥模数编进 `ta_pub_key_modulus`；TA 签名用同一私钥。
当前 `optee_os/keys/default_ta.pem` 是 RSA-4096，**公钥模数 SHA-256**：
`ec00a6a57c4a34f174f3453458ff548e3af0b6a72ef772bd3ef01628b9dafad7`。

私钥 MUST NOT 进入任何仓库；本项目只记录指纹、参数与构建命令，不保存私钥或构建脚本。
若该私钥曾用于其他用途，建议重新生成一把仅用于本项目的密钥，并更新指纹。

### D5：HUK 只读 OTP，空片回退零值；不写熔丝

本阶段只做**只读** HUK：

- 在 `platform_rk3568.c` 实现 RK3568 OTP 只读驱动（SBPI/User 接口，移植自 TF-A）；
- 读 OTP 字节偏移 `0x40` 的 32 字节设备 key，非零则取前 16 字节作为 HUK；
- 空片、读取失败或 ECC 错误时回退 16 字节零 HUK，并在串口打印来源；
- **不包含任何 OTP 写入/编程/熔丝路径**，也不启用 `CFG_ROCKCHIP_OTP` 的写入实现；
- rk3568 flavor 默认编译并启用该只读驱动，不再额外增加配置开关。

这样安全存储与 KeyMint 仍能工作；如果板子出厂预置了该设备 key，就获得设备唯一 HUK，
否则退化为零 HUK，与闭源固件行为一致。文档与规格必须如实标注实际来源。

**候选地址的假设**：`0x40` 是闭源 BL32 使用的 32 字节设备 key（空片时回退到硬编码串
`taenckeyen…`，VA `0x84673e3`）。我们只读该槽，不判断其是否一定全局唯一；
首次设备验证时要看串口 `HUK source: OTP device key` 还是 `using zero HUK`。

**为什么不直接照搬 rk3588 的 OTP/HUK**：

- RK3588 的 OP-TEE OTP 驱动用 `AUTO_CTRL`（`core/drivers/rockchip_otp.c:18`）这套寄存器；
  RK3568 的 OTP 是另一套 IP：TF-A 用 SBPI（`REG_OTPC_SBPI_CTRL 0x0020`）和
  user 接口（`REG_OTPC_USER_* 0x0100+`，`plat/rockchip/rk3568/drivers/otp/otp.h`），
  直接开 `CFG_ROCKCHIP_OTP` 会访问错寄存器；
- rk3588 的 HUK 在 OTP 为空时会**生成并写入一次性熔丝**
  （`platform_rk3588.c:208` 的 `persist_huk()`）；这种做法属于本项目明确排除的 C 方案。

**取证结论（闭源 BL32，2026-11-25）**：RK3568 闭源 BL32 **没有 HUK 派生实现**，
因此没有可照搬的 RK3568 HUK 索引。证据：

| # | 事实 | 证据 |
|---|---|---|
| 1 | RK3588 闭源 BL32 有 HUK 派生符号 | `rk3588_bl32_v1.23.bin` 的字符串含 `rk_derive_huk`、`security_level_to_otp_value` |
| 2 | RK3568 闭源 BL32 没有对应符号 | 闭源 BL32 镜像全量字符串（取证文件已清理）中无 `rk_derive_huk`，只有 PTA 的 `storage_write_oem_huk` / `Not support write oem huk!` |
| 3 | RK3568 OTP 只用于普通资产 | 反汇编可见 OTP 偏移 `0x08`（chip id，喂给 `tee_otp_get_die_id`）、`0x28`（fw encrypt key）、`0x40`（32 字节设备 key，空片时回退到硬编码串 `taenckeyen…`）、`0x80`（secure boot flag）、`0x1c0–0x1ff`（OEM NS OTP）、`0x200–0x27f`（4 个 OEM key 槽，`(keyid<<5)+0x200`）、`0x2a0–0x37f`（OEM OTP 数据） |
| 4 | HUK 相关字符串只出现在 PTA，不在核心 | `storage_write_oem_huk` 走的是 OEM key 槽写入 PTA，未发现核心 `tee_otp_get_hw_unique_key` 读取路径 |

**明确排除的 C 方案**：不生成 HUK、不写 OTP、不烧熔丝、不启用 secure boot 熔丝。
原因是一次性写入不可回滚，且 RK3568 的 OTP 布局/ECC/写保护没有足够证据。

### D5 附：软件 PRNG 与 TRNG 启动依赖

`CFG_WITH_SOFTWARE_PRNG` 默认是 `y`。本 flavor 提供与 rk3588 相同的
`plat_init_soft_prng()`：用 `hw_get_random_bytes()` 取 48 字节种子，再 `crypto_rng_init()`。
另外 `CFG_CORE_STACK_PROTECTOR_STRONG` 默认 `y`，启动早期
`plat_get_random_stack_canaries()` 也会请求随机数。

因此 TRNG 是启动期依赖：TRNG 初始化不正确会在串口 panic，而不是静默降级。
TRNG 的时钟/复位按闭源 BL32 的初始化序列补齐（SGRF `0x0c` bit6/7、`0x250` bit1），
由本地串口验证确认取数正常。这里不回退到时间戳或常量，避免掩盖硬件问题。

### D6：HAL 复用 `libkmr_hal`，只替换传输通道

参考 `system/core/trusty/keymint/src/keymint_hal_main.rs` 的结构：HAL 逻辑全部由 `kmr_hal` 提供，差异只在 `SerializedChannel` 的实现。

```mermaid
flowchart LR
    KS["keystore2"] --> HAL["vendor KeyMint HAL<br/>register_binder_services + ALL_HALS"]
    HAL --> CH["SerializedChannel<br/>(TEEC 实现)"]
    CH --> DEV["/dev/tee0"]
    DEV --> TA["KeyMint TA (安全世界)"]
    SUP["tee-supplicant"] -. RPC / 文件 / RPMB .-> TA
```

替代方案：
- **直接抄 BayLibre 的 OP-TEE HAL**：可作参考，但仍是外部依赖，版本与许可证需评估；优先复用 AOSP 的 `kmr_hal`。
- **自研完整 HAL**：重复实现 AIDL 语义，收益低。

### D7：TA 选型与版本对齐

选用 **BayLibre 的 Rust KeyMint 栈**，不使用 AOSP 的 `tee/optee/ta/keymint`。

| 组件 | 来源 | 固定版本 |
|---|---|---|
| KeyMint TA（含 TA 侧 channel） | `github.com/BayLibre/android_vendor_baylibre_optee_ta_rust` | 项目源码 `vendor/6xyun/source/tee/baylibre_ta_keymint` + `baylibre_ta_gatekeeper` |
| KeyMint HAL | `github.com/BayLibre/android_hardware_baylibre_optee_rust` | 项目源码 `vendor/6xyun/source/tee/baylibre_hal_keymint` |
| HAL 侧 channel | 同上 `android_vendor_baylibre_optee_ta_rust/optee_channel` | 项目副本 `vendor/6xyun/source/tee/baylibre_common_optee/optee_channel` |
| TA 侧 `optee-utee` | `github.com/BayLibre/android_external_rust_teaclave-trustzone-sdk` | 项目副本 `vendor/6xyun/source/tee/baylibre_common_optee/lib_teaclave_sdk`（0.7.0） |
| `kmr-*` | 本树 `system/keymint` | Android 17 |
| TA 源码（项目内副本） | `vendor/6xyun/source/tee/baylibre_ta_*` + `baylibre_common_optee` | 同步自 BayLibre `e77b124f` |
| crates.io 依赖 | `vendor/6xyun/source/tee/baylibre_common_optee/lib_crates` | 由 TA 的 `Cargo.lock` 固化 |
| TA 交付 | `vendor/6xyun/source/tee/prebuilts/<uuid>.ta` + `scripts/build_keymint_ta.sh` | AOSP 构建只安装预编译产物 |
| TA dev kit | 外部 `optee_os/out/arm-plat-rockchip/export-ta_arm64` | 构建期依赖，不入库；脚本检测并提示 |
| HAL 交付 | `vendor/6xyun/source/tee/baylibre_hal_*`（源码） | AOSP 构建期编译，rc/xml 随模块安装 |

放弃 AOSP 方案的原因（均已实测核对）：

1. `tee/optee/ta/keymint` 最后提交是 2024-05-02，TA 上报 `version_number: 3`（KeyMint 3.0）；
2. 它依赖的 `optee-utee` 目录不在仓库里，需要自己配 Teaclave，且旧 API 与当前 Teaclave v0.10 已不兼容；
3. 它与 Android 17 的 `system/keymint` 有 API 漂移，至少要补
   `kmr_common::crypto::Implementation.mldsa`（`system/keymint/common/src/crypto/traits.rs:24`）。

BayLibre 的 TA 基于同一个 AOSP 实现重写，但：

- 上报 `version_number: 4`，与 `libkmr_hal_v4` 对齐；
- 自带 `optee-ipc-ta` 与 HAL 侧 `libtee_optee_channel`，协议固定为 WRITE/READ + 分片；
- 同一套 TA 源码 同时维护 KeyMint 与 Gatekeeper TA：Gatekeeper 通过
  `GET_AUTH_TOKEN_KEY`（`0x10000`）从 KeyMint TA 取 auth token key，锁屏凭据与
  KeyMint 的 HardwareAuthToken 共用同一信任根；
- 使用 GP TEE Internal Core API（`optee-utee`）实现 `kmr_common::crypto`，不依赖 BoringSSL；
- TA 用 `PTA_SYSTEM_DERIVE_TA_UNIQUE_KEY` 派生根密钥，直接受 HUK 影响；
- TA 源码已按 crate 拆到 `vendor/6xyun/source/tee/baylibre_ta_*`，公用部分在 `baylibre_common_optee`，
  包括 `sdd_mgr=None`、合成 `BootInfo` 与 Cargo 路径适配；AOSP 构建不再在
  `out/` 里临时改写上游副本。

启动顺序约束：KeyMint HAL 是 `early_hal`，必须在本平台 `/data` 挂载前加载 TA。
bootstrap TA 的版本库 `ta_ver.db` 在 REE FS（`/data/vendor/tee`），`/data`
不可用时会以 `TEE_ERROR_STORAGE_NOT_AVAILABLE`（`0xF0100003`）失败，并让
`vold → keystore2 → KeyMint → /data` 形成死锁。因此 KeyMint TA 用
`scripts/sign_ta.py` 签成 **plain TA**（`img_type=0`，无 uuid/version
子头），core 不访问版本库；TA 的 `TEE_STORAGE_PRIVATE_REE` 数据仍只在
`/data` 挂载后的密钥操作中访问。

已知风险：官方 `android-17` 分支当前只有 LICENSE，可用代码在个人分支
`vsatoes/android-17`，同步后需要记录实际 commit，并在上游合并后切回官方分支。

TA 的 KeyMint 版本与 keystore2 的对应关系仍按 `system/security/keystore2/src/globals.rs`
核对；Android 17 的 HAL 当前声明 KeyMint v4，与 TA 一致。

### D8：服务身份与节点权限

- KeyMint HAL 用 `user system` + `group system`（BayLibre 的 rc 自带）：Android 没有专用 TEE
  AID，`system` 组正好对上 ueventd 给 `/dev/tee0` 的组。
- `/dev/tee0` 0660 root system，`/dev/teepriv0` 0600 root root；supplicant 以 root 运行，
  HAL 只碰普通节点，避免普通进程冒充 supplicant 回应安全世界的 RPC。
- SELinux 增加 `/dev/tee[0-9]* → tee_device` 映射；平台侧已有 `hal_keymint_server` 访问 `tee_device` 的授权（`system/sepolicy/private/hal_keymint.te:8`），无需改平台策略。
- attestation IDs provisioning 工具放在 `hal_keymint_default` 域：它需要
  `tee_device`，又要读 `serialno_prop`；后者受 `domain.te` 的 neverallow 限制，
  只有 `hal_keymint_server` 等少数域例外，放 `tee` 域会直接编译失败。
- TEE 节点由第一阶段内核模块创建，节点 uevent 在 vendor 分区挂载前就已处理，
  因此 vendor 的 `ueventd.rc` 规则作用不到 `/dev/tee0`。DAC 由 init 在
  `on post-fs` 显式设置——`class_start early_hal` 在 `on late-fs`，`post-fs`
  早于它，时序上成立。

补充：如果产品没有声明 `android.software.secure_lock_screen` feature，
`LockSettingsService` 会以 `mHasSecureLockScreen=false` 初始化并拒绝设置安全凭据，
表现为 Settings 没有可用的 PIN/Pattern/Password 选项。`ProductConfig.mk` 需要
显式复制 `frameworks/native/data/etc/android.software.secure_lock_screen.xml`。

注意：DAC 权限与 SELinux 是两道独立的门，只配 SELinux 不够；而 DAC 的设置时机
又要早于 `early_hal`，不能放在 `post-fs-data`。

### D9：安全等级诚实性用“换实现”而不是“打补丁”

当前 `rust_nonsecure` 在 `ta/lib.rs` 里写死 `SecurityLevel::TrustedEnvironment`，在真机上会让应用误判为硬件支持。不修改上游的做法是：

- 正常路径：TEE KeyMint 报告可信环境等级（真实）。
- 降级路径：改用 AOSP 自带的 C++ 软件服务 `android.hardware.security.keymint-service`（`service.cpp` 用 `SecurityLevel::SOFTWARE`），它不撒谎且不需要补丁。
- 直接下线 `com.android.hardware.keymint.rust_nonsecure`。

本阶段只完成了“下线 `rust_nonsecure`”，**没有接入 C++ 降级服务**。因此 TEE
不可用时密钥服务直接失败，不会自动切到软件等级；这是已知风险，不影响当前
正常路径，作为后续独立变更（tasks 10.1/10.2）。

### D10：U-Boot 集成方式与回滚

不改 U-Boot 源码，只改构建参数：

```bash
make ... TEE=<optee>/out/.../core/tee.elf
```

`tee-os` 节点在 ARM64 下是 `split-elf`，binman 会按 ELF 的 program headers
生成 FIT 的 `load`/`entry`；OP-TEE 链接地址即 `CFG_TZDRAM_START=0x08400000`。
闭源镜像原本也是“ELF 包装 + raw bin”，替换等价。

```mermaid
flowchart TD
    A["备份原 u-boot.itb"] --> B["构建 BL32（项目密钥）"]
    B --> C["构建 u-boot.itb（TEE=tee.elf）"]
    C --> D["刷写 + 串口观察"]
    D --> E{"OP-TEE 启动?"}
    E -- "否" --> R["恢复备份 itb"]
    E -- "是" --> F["/dev/tee* + supplicant"]
    F --> G["项目签名的最小 TA：加载 + 调用"]
    G -- "失败" --> R
    G -- "成功" --> H["继续 KeyMint 集成"]
```

串口是最重要的判据：OP-TEE 自身会打印版本与初始化信息；`CFG_EARLY_CONSOLE=y`
让它在 U-Boot 之前就能输出。Linux 侧的 `/dev/tee*`、`dmesg | grep optee` 作为二次确认。

### D11：客户端源码 vendor 进 `vendor/6xyun/source`，不引入上游仓库

OP-TEE 客户端没有作为 AOSP 项目存在（树内无 `external/optee_client`），而本项目的约束是
改动只落在 `vendor/6xyun/product/` 与 `vendor/6xyun/source/`。因此：

- 源码以固定版本原样拷贝到 `vendor/6xyun/source/tee/optee_lib_*` / `optee_bin_*`、`baylibre_*` 等目录，附 `UPSTREAM` 记录
  repo/tag/commit/许可证，避免依赖 `.repo/local_manifests` 与额外 sync；
- 删除上游的 `Android.mk` 与 `tee_supplicant_android.mk`：AOSP 的 Make 扫描会自动包含
  树内任意 `Android.mk`，它们用旧式 `LOCAL_MULTILIB := both` 定义同名模块，会与 Soong
  模块重名；构建统一改用 `Android.bp`；
- 只引入 `libteec` 与 `tee-supplicant`（外加最小 client），`libckteec` 保留源码但不构建，
  减少门禁阶段的面；
- 门禁专用变体用**另一个模块名**（`tee-supplicant-gate`）而不是宏开关，确保生产二进制里
  不残留“可从可写目录加载 TA”的搜索路径。该变体只用于门禁，现已从产品源码树移除；
  需要复现时直接改 `optee_bin_supplicant` 的源码/编译参数。

替代方案：
- **repo local_manifest 引入 `external/optee_*`**：更贴近上游构建方式，但会改动 device/vendor
  之外的 manifest，且需要网络 sync；与本项目“本地设备配置自包含”的做法不一致。
- **只做外部预编译二进制**：最快，但不可复现，通过门禁后还要重新解决源码来源。

最终选择：TA 出树构建后以预编译交付；HAL 与 HAL 侧 channel 以源码随 AOSP 构建；
Teaclave SDK、TA 源码与 vendored crates 全部本地化到 `vendor/6xyun/source/tee/`，不再依赖
`vendor/baylibre`、`external/rust` 的 repo 项目。

## 门禁结论（实测，闭源 BL32）

**结果：不可用，转向自建开源 BL32。** 闭源 BL32 的 TA 经特殊处理**可以被加载**，但**无法被调用**：
`TEEC_Opensession` 返回 `0xffff000f`（`TEE_ERROR_ITEM_NOT_FOUND`），bootstrap 与 plain 两种签名格式、
上游 3.13 默认密钥与本地 RSA-4096 密钥结果一致；supplicant 日志确认 TA 已被读取（无 `TA not found` /
`failed to open`），失败发生在安全世界，且 kernel 无记录。

证据链：

| # | 事实 | 证据 |
|---|---|---|
| 1 | 硬件通路与用户态客户端都正常 | `/dev/tee0`、`/dev/teepriv0` 存在；gate supplicant 打印 `using device "/dev/teepriv0"`，并对 hello_world 两次打印 `Attempt to load /data/local/tmp/tee/optee_armtz/8aaaf200-....ta`；全程无 `TA not found` / `failed to open` |
| 2 | TA 能被加载，但调用阶段失败 | `TEEC_Opensession` 返回 `0xffff000f`；bootstrap/plain 与两把密钥结果一致 |
| 3 | BL32 内置两把 TA 公钥 | `shdr_verify_signature`（VA `0x8413d5c`–`0x8414074`）先用模数 VA `0x846b0ad`（上游 3.13 默认测试密钥）验签；成功即打印 `TA signd by old default key is not support now! please resign TA!` 并返回 `0xffff000f`；失败才用第二把模数 VA `0x846b1ad`（RSA-2048）复验 |
| 4 | 第二把公钥的私钥不在本机 | 第二把模数已提取并比对（取证文件已清理）；对本机候选 PEM 目录（bootloader、openwrt、linux、source SDK 等）逐一比对模数，无一命中 |
| 5 | 上游与本地树都不匹配 | 上游 3.13/3.14/4.0/master 的 `keys/default*.pem` 均不匹配；本地树那把 RSA-4096 也不匹配 |

因此：**闭源 BL32 的加载路径与信任根都不受项目控制**，这不是配置或签名格式问题。
按本变更的目标，改为自建主线 OP-TEE BL32（D1/D3/D4），用项目密钥重签 TA 后复跑门禁；
通过后继续任务组 7–12。

## Risks / Trade-offs

| 风险 | 缓解 |
|---|---|
| 刷错 `u-boot.itb` 导致设备不启动 | 刷写前备份并校验备份；保留可进入的刷机方式（USB/串口）；一次只改 BL32 |
| SHMEM 与 Linux 内存冲突 | 先用驱动上报的 shm 配置复核；必要时调整 `CFG_SHMEM_START/SIZE` 并在设备上验证稳定性 |
| TRNG 寄存器假设错误 | 首次启动看串口；若取数超时，改为按内核 `trng_v1` 路径适配（该 IP 在 RK3568 上也可能实例化为 TRNG_V1） |
| 防火墙配置错误导致 TZDRAM 未隔离 | 实现里对对齐/范围做严格检查；启动日志与 `platform_secure_ddr_region` 失败必须显式中断 |
| OTP 设备 key 未预置或读取失败 | 回退零 HUK 并在串口告警；文档明确不具备设备唯一性；不改为写熔丝 |
| 只读 OTP 时钟/复位寄存器操作错误 | 读写前后保存/恢复 CRU/SCRU/SGRF 状态；首次串口确认 `HUK source`，失败不影响启动（回退零） |
| 主线 4.11 与闭源 3.13 的客户端/内核 ABI 差异 | 门禁复跑用现有 supplicant + 最小 TA；失败时按返回码定位是 header 版本还是 SMC 参数 |
| 私有密钥丢失或泄露 | 私钥不入库、单独备份；公钥指纹入库用于核对；必要时轮换并重刷 BL32/重签 TA |
| bootstrap TA 需要安全存储做版本跟踪（`ta_ver.db`） | 必要时用 plain `SHDR_TA`（`scripts/sign_ta.py`）把版本数据库从链路里排除 |
| OP-TEE 4.11 与 KeyMint AIDL 5 的 ABI/特性不匹配 | 先核对版本与能力，再决定 TA 实现；必要时降低 AIDL 版本 |
| 闭源 BL32 未启用安全存储/RPMB，KeyMint TA 无法持久化密钥 | 自建 BL32 上单独验证一次 TEE 存储（创建/读写对象）；不可用时评估 TEE 内部不持久化方案 |
| 宽容模式掩盖 SELinux 问题 | 在 enforcing 的子集上验证 `/dev/tee*` 访问，不只依赖 permissive 日志 |
| BL31 调试构建带来体积/性能与日志噪声 | 产品化时切换 `DEBUG=0 LOG_LEVEL=30`，并在切换后重跑门禁 |
| 启动期耦合：密钥服务在 `/data` 挂载前就需要 KeyMint | 保持 TEE 服务为早启 HAL；并在集成测试里覆盖“无 /data 时的首次连接” |
| ID attestation 首次启动前不可用 | `keymint-optee-provision-ids` 由 init 在 `post-fs-data` 自动执行一次（`/data` 已由 vold 挂载，`/data/vendor/tee` 由 supplicant 兜底创建，仍避开 FBE 早启路径）；TA 只接受一次，清 userdata 后可重来 |
| TEE 故障时无软件 KeyMint 降级 | 本阶段接受：TEE 不可用时密钥服务直接失败，不接入 C++ 软件实现；后续变更（tasks 10.1/10.2）补齐 |

### D12：RSA 性能与发布配置

实测环境：RK3568 / Cortex-A55 1.8GHz（performance governor），KeyMint TA 用
tomcrypt + mbedtls MPI，无 A64 汇编加速。

| 配置 | `sign-verify` | `generate` RSA-2048 |
|---|---|---|
| debug BL32 + core/TA log level 4 | 1.54s | 4.2s |
| release BL32 + 性能参数 | 0.69s | 1.85s |
| release + 恢复安全项（预期） | ~1.1s | ~2.5s |

耗时分解：`rsa_exptmod` 的两个 CRT 模幂各约 313ms（`dP`/`dQ`），即每次签名
约 626ms 在 1024 位软件模幂上；其余为 blinding、CRT hardening、公钥自检和收尾。

**保留的性能配置**（不牺牲安全）：

- `CFG_CC_OPT_LEVEL=2`：默认 `s`（`-Os`）会明显拖慢大数运算；
- `CFG_CRYPTO_SIZE_OPTIMIZATION=n`：不启用 `LTC_SMALL_CODE`；
- `MBEDTLS_MPI_WINDOW_SIZE=5`：窗口 3 → 5，减少模乘次数；
- `MPI_MEMPOOL_SIZE=256KB`：默认 46KB 在 2048 位 RSA 上容易触发 mempool 回退。

**必须恢复的安全默认**：

- `LTC_RSA_BLINDING`（诊断时临时关闭，约省 0.4s）；
- `LTC_RSA_CRT_HARDENING`（CRT 后公钥自检）；
- `CFG_CORE_STACK_PROTECTOR=y`（普通 canary）。

**未做**：Rockchip crypto v2 的 RSA 硬件驱动移植、A64 bignum 汇编实现。
当前软件 RSA 是性能上限；应用层优先使用 EC（P-256），其软件路径为毫秒级。

另外，`/data/vendor/tee` 的旧数据在 enforcing 前需要一次
`restorecon -R /data/vendor/tee`，否则 `tee-supplicant` 访问 `dirf.db` 会被
SELinux 拒绝（permissive 下已在日志中观察到）。

## Migration Plan

1. **取证与备份**：记录当前 `u-boot.itb` 来源与刷写分区，备份原文件；记录设备当前
   shm 配置（驱动上报）作为对照。
2. **BL32 源码**：在 `optee_os` 中直接加入 RK3568 flavor，确认
   `PLATFORM=rockchip PLATFORM_FLAVOR=rk3568` 可配置成功。
3. **构建 BL32**：用项目密钥与固定工具链构建，核对产物中的 TZDRAM/串口/公钥指纹。
4. **构建 `u-boot.itb`**：`TEE=tee.elf`，核对 FIT 中 `tee` 的 load/entry 为 `0x08400000`。
5. **刷写与启动**：先串口确认 OP-TEE 启动，再确认 Linux 侧 `/dev/tee*` 与 `lsmod`。
6. **门禁复跑**：用现有 gate supplicant + 项目签名的最小 TA，确认加载、会话与命令调用。
7. **回滚演练**：用备份 itb 恢复一次，确认路径有效。
8. **通过后**：vendor 集成 → TA/HAL 就位 → 切换 `ProductConfig.mk` → 验证 → 回归。
9. **回写**：把实测参数、限制与结论写回本变更的规格/设计。

## Open Questions

- RK3568 的 SHMEM 是否就是 `0x0A400000`？需要设备运行时用驱动上报值确认。
- RK3568 的 TRNG 安全实例是 cryptov2（`+0x400`）还是 TRNG_V1？先按 cryptov2 实现，
  失败再按内核 `trng_v1_init()` 的版本寄存器路径适配。
- OTP 偏移 `0x40` 的设备 key 是否在本板上预置、是否全局唯一？只能通过设备串口
  `HUK source` 与实际跨重启行为验证；未预置时保持零 HUK 回退。
- 是否需要为 OP-TEE 提供一个专用 DTS 片段（例如 UART 时钟/`optee` 兼容节点）？
  当前主线 flavor 依赖 U-Boot 传入的 DT，先按现状验证。
- 用户数据分区是否保留 metadata 加密（`keydirectory=`）？它决定 KeyMint 在启动期的调用路径与失败影响面，但不阻塞 BL32 门禁；由独立变更决定。
- 不开 AVB 时是否接受自签证明链？影响后续验收口径，不影响本变更的 TEE 通路与密钥保护目标。