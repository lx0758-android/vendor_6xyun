# Design

## Context

动机与范围见 `proposal.md`；行为契约见 `specs/device/entropy/spec.md`。这里只记录现状证据、
取舍与落地方式。

### 故障链（修复前，实测）

```mermaid
sequenceDiagram
    participant I as init (PID1, first stage)
    participant F as fs_mgr/libdm
    participant U as libext2_uuid
    participant K as kernel RNG
    I->>F: CreateLogicalPartitions()  (3.52s)
    F->>U: CreateEmptyDevice() → uuid_generate()
    U->>K: read(/dev/urandom)
    Note over K: CRNG 未就绪，urandom_read_iter()<br/>同步执行 try_to_generate_entropy() ≈ 11.7s
    K-->>U: 16 字节 + 打印 "crng init done" (15.2459s)
    U-->>F: UUID
    F-->>I: dm-0 创建完成 (15.2475s)
```

- 阻塞点：`system/fs/fs_mgr/libdm/dm.cpp:167` `GenerateUuid()` → `uuid_generate()`；
  Android 构建的 libext2_uuid 未定义 `HAVE_GETRANDOM`，走 `/dev/urandom` 读取。
- 内核路径：`drivers/char/random.c` 的 `urandom_read_iter()` 在 CRNG 未就绪时调用
  `try_to_generate_entropy()`；成功时打印 `crng init done`。
- 日志证据（`~/temp/boot.log`）：3.524250s 之后 11.7s 无 init 日志；15.245928s
  `crng init done`；15.247500s `Created logical partition system on device dm-0`；
  dm-1 / dm-2 各在随后 2ms 内完成，说明只有第一次 UUID 生成被阻塞。
- SELinux 与本次阻塞无关：`selinux.cpp` 只是对 `/dev/random`、`/dev/urandom` 做
  `restorecon`；策略加载发生在 15.48s，已在阻塞之后。

### 修复后实测（2026-11-28 冷启动）

| 观测点 | 修复前 | 修复后 |
| --- | --- | --- |
| `random: crng init done` | 15.245928s | 0.000000s（DT 解析阶段） |
| `/avb` 复制失败 → dm-0 创建 | 3.524250s → 15.247500s | 3.435699s → 3.439894s（4.2ms） |
| `rng_available` | `none` | `rockchip-rng optee-rng` |
| `rng_current` / `rng_quality` | `none` / — | `optee-rng` / `1024` |
| `rng_selected` | — | `0` |

两条修复通路均已生效：引导种子让 CRNG 在设备树解析阶段就绪，SoC TRNG 同时注册为
`hwrng`；TEE RNG 如预期以质量 1024 抢占 current，但不影响开机。完整记录见
`verification.md`。

### 本板熵源现状（修复前）

| 通路 | 状态 | 原因 |
| --- | --- | --- |
| 引导种子 | 不存在 | U-Boot 未开 `BOARD_RNG_SEED`/`RNG_ROCKCHIP`，defconfig 未启用 |
| SoC TRNG | 未启用 | `rk356x-base.dtsi` 中 `rng@fe388000` 默认 `status = "disabled"` |
| TEE RNG | 可用（早期曾失败） | OP-TEE RNG PTA 已开，软件 PRNG 的读取速度实测可接受；更早的 `HWRNG read failed` 是改 PRNG 之前的状态 |
| `prng_seeder` | 无效 | 位于 `/system`，属第二阶段；且当时报 `HWRNG read failed` |

## Goals / Non-Goals

**Goals:**

- 用最小改动让 CRNG 在 init 首次阻塞式随机数请求之前就绪，第一阶段不再出现秒级空档。
- 保留至少两条独立通路（引导种子、内核 SoC TRNG），任一失效不退化到十几秒。
- 熵源状态与失败原因可观测；`/dev/hwrng` 的当前设备可判定、可固定。
- 不修改 AOSP 用户态（`fs_mgr`/`libdm`/SELinux）。

**Non-Goals:**

- 对 RK3566 TRNG 做熵质量测评或认证；本次只接受开发板风险。
- 重新设计 OP-TEE 的 RNG 实现或替换其软件 PRNG。
- 移除 `prng_seeder`，或把它提前到第一阶段。
- 调整 KeyMint / Gatekeeper / 存储加密的随机数使用策略。

## Decisions

### D1：引导种子作为第一条通路（U-Boot 生成，内核默认信任）

- U-Boot 的 `board_rng_seed()`（`arch/arm/mach-rockchip/board.c`）通过 RNG uclass 读
  SoC TRNG，把默认 64 字节写入 `/chosen/rng-seed`（`boot/fdt_support.c`）。
- U-Boot 设备树无需改动：`arch/arm/dts/rk356x-u-boot.dtsi` 已对全系 RK356x 使能 `&rng`。
- Linux 6.18 中 `trust_bootloader` 默认为 true（`drivers/char/random.c:814`，源自上游
  提交 `b9b01a5625b5`）；`CONFIG_RANDOM_TRUST_BOOTLOADER` 已从 Kconfig 移除，只剩
  `random.trust_bootloader=on/off` 命令行开关。64 字节种子直接 credit 512 bit。
- 顺带收益：打开 `CONFIG_DM_RNG` 后 U-Boot 还会注入 `/chosen/kaslr-seed`。

**备选与否决**：不在 U-Boot 里写死种子，也不依赖 `rng_seed_size` 环境变量（默认 64 已够）。

### D2：内核对 SoC TRNG 兜底，并作为运行期熵源

- 在 `rk3566-orangepi-3b.dtsi` 增加 `&rng { status = "okay"; }`；驱动
  `CONFIG_HW_RANDOM_ROCKCHIP=y` 已由 `default HW_RANDOM` 自动启用，无需改配置。
- 注册成功后 `quality = 900`（`drivers/char/hw_random/rockchip-rng.c` 的 rk3568 数据）；
  hwrng 喂熵线程在 CRNG 未就绪时不睡眠，连续读取，毫秒级即可攒满初始化阈值。
- **明确接受上游警告**：`rk356x-base.dtsi` 的注释指出 RK3566 HWRNG 实测质量不可接受，
  因此默认关闭。本决定只适用于开发板（启动速度优先），产品化前必须复评。

**备选**：只靠 TEE RNG。否决原因：模块加载在 ~2s，无法覆盖第一阶段最早的随机数请求。

### D3：保留 OP-TEE RNG 现状，只把它当作一个 `hwrng`

- OP-TEE 侧已开启 RNG PTA，当前以软件 PRNG 经 PTA 对外提供；不修改其实现。
- 多设备选择由 `hwrng` 核心按 quality 决定：`rockchip-rng` 为 900，`optee-rng` 的
  quality 由 TA 上报（若为 1024 会在加载后抢占 current），相等不抢占。
- 需要更快通路时，用户态可 `echo rockchip-rng > /sys/class/misc/hw_random/rng_current`
  固定选择；或把 OP-TEE 的质量声明降到 900 以下。两者都不影响 CRNG 已就绪的事实。

### D4：不修改 `fs_mgr` / `libdm`

- 拒绝“把 UUID 生成改成非阻塞”的方案：dm UUID 只用于唯一标识，确实不需要密码学强度，
  但改上游只能掩盖启动早期缺熵的根因，且会扩大维护面。
- 修复留在引导层与内核层；用户态保持 AOSP 原样。

### D5：SELinux 不做改动

`/dev/random`、`/dev/urandom` 的 `restorecon` 只打标签，不读随机数；本次不新增策略。

## Risks / Trade-offs

- **U-Boot TRNG 时钟未开** → `rk_cryptov2` 驱动本身不 `clk_get`，若 CRU 门控默认关闭，
  串口会打印 `Reading RNG failed`。缓解：以内核侧 D2 兜底；需要时再给 U-Boot 驱动补时钟。
- **OP-TEE 抢占 current** → 软件 PRNG 速度实测可接受，只影响后台喂熵路径，不影响已就绪的
  CRNG；需要时按 D3 固定或降低质量声明。
- **SoC TRNG 质量风险** → 开发板接受；产品化前复评，必要时回退为仅 TEE 熵源。
- **`prng_seeder` 曾经失败** → 旧日志的 `HWRNG read failed` 来自 OP-TEE RNG 读取失败，
  不是节点命名问题；OP-TEE 改用软件 PRNG 后服务自动恢复。尝试用 vendor `override`
  改读取源会被 treble 边界拒绝，已回退，无需设备侧改动。
- **引导种子默认被信任** → 安全姿态放宽；如需收紧，用 `random.trust_bootloader=off`。
- **重刷 U-Boot 有变砖风险** → 保留可恢复镜像与刷写通道；改动仅在 defconfig，可回退。

## Migration Plan

1. 重编内核 `//common:orangepi3b`，确认生成的 dtb 中 `rng@fe388000` 为 `okay`。
2. 重编 U-Boot，确认 `.config` 中 `CONFIG_BOARD_RNG_SEED`、`CONFIG_DM_RNG`、
   `CONFIG_RNG_ROCKCHIP` 均为 `y`，并更新 `idbloader.img` / `u-boot.itb`。
3. 重新打包并刷写 boot / dtbo，冷启动抓串口日志。
4. 按 `tasks.md` 验证；失败时回退 defconfig 与 DTS 两处改动即可恢复原行为。
5. OP-TEE 无改动，不需要重新打包 BL32。

## Open Questions

- 无设备侧遗留项；下次重新构建 vendor 后确认 init 不再打印
  `overrides another service across the treble boundary` 即可。
- 是否需要在 `init.rc` 中增加“固定 `rockchip-rng`”的 root 服务，可在有性能诉求时再决定；
  当前观测下不固定。