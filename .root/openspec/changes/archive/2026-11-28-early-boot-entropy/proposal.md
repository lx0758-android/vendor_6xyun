# Proposal

## Why

设备在启动第一阶段被一次随机数读取卡住约 11.7 秒：`fs_mgr/libdm` 创建第一个
device-mapper 设备时要生成随机 UUID，`uuid_generate()` 读 `/dev/urandom`；此时内核
CRNG 尚未就绪，`urandom_read_iter()` 同步执行 `try_to_generate_entropy()` 现场攒熵，
直到 `random: crng init done` 才返回。`boot.log` 中 init 在 3.524s 打完
`Failed to copy /avb ...` 后静默，15.245928s CRNG 就绪，15.247500s 才出现
`Created logical partition system on device /dev/block/dm-0`（dm-1、dm-2 随后各 2ms 内完成）。

根因是启动早期没有任何可用硬件熵源：RK3566 的 `rng@fe388000` 在
`rk356x-base.dtsi` 中默认 `status = "disabled"`，OP-TEE 侧 RNG 通路当时不可用或很慢，
`prng_seeder` 又位于 `/system`、属于第二阶段，救不了第一阶段的 init。开发板以启动速度
优先，安全不作为首要目标，因此选择把所有可用熵源一次性接上。

## What Changes

- **内核设备树**：在 `rk3566-orangepi-3b.dtsi` 打开 `&rng`（RK3566 TRNG，NS 侧），
  使 `rockchip-rng` 在启动早期注册为 hwrng（quality 900），持续向 CRNG 喂熵。
- **U-Boot**：打开 `CONFIG_BOARD_RNG_SEED`、`CONFIG_DM_RNG`、`CONFIG_RNG_ROCKCHIP`，
  用同一 TRNG 生成 64 字节种子写入 `/chosen/rng-seed`。Linux 6.18 默认
  `trust_bootloader=on`（该配置符号已被上游移除，只剩 cmdline 开关），种子直接计入熵，
  实测 CRNG 在设备树解析阶段（0.000s）即就绪；`CONFIG_DM_RNG` 同时使能
  `/chosen/kaslr-seed` 注入。
- **OP-TEE 侧保留现状**：RNG PTA 已开启，当前以软件 PRNG 经 PTA 对外呈现，实测速度可接受。
  本次不改动其实现，只把它纳入 hwrng 选择与质量声明的讨论。
- **不修改 `fs_mgr/libdm`**：拒绝用“非阻塞 UUID”绕过问题，修复留在内核/引导层。
- **显式接受质量偏离**：上游认为 RK3566 TRNG 随机质量不可接受，因此默认不启用；
  本次为开发板启动速度启用，必须在规格与文档中记录该决定，后续产品化前重新评估。

## Capabilities

### New Capabilities

- `device/entropy`: 定义开机早期熵源（引导种子、SoC TRNG、TEE RNG）的通路、CRNG
  就绪时限、hwrng 选择可观测性与失败诊断契约。

### Modified Capabilities

<!-- 无：设备/内核既有规格未定义熵源行为；本次新建该能力 -->

## Impact

- 内核：`kernel/common/arch/arm64/boot/dts/rockchip/rk3566-orangepi-3b.dtsi`，需重编
  `//common:orangepi3b` 并重新打包 boot/dtbo 镜像。
- U-Boot：`configs/orangepi-3b-rk3566_defconfig`，需重编并重新刷写 `idbloader.img`
  与 `u-boot.itb`；U-Boot 设备树无需改动（`rk356x-u-boot.dtsi` 已使能 `&rng`）。
- OP-TEE：无代码改动，沿用已启用的 RNG PTA。
- AOSP 用户态：无改动，不触碰 `fs_mgr`/`libdm`/SELinux。
- 行为：第一阶段不再出现 getrandom 阻塞；`/dev/hw_random` 的 current 设备由 quality
  决定，可能为 `optee-rng`，但不再影响开机；安全姿态相对“只用 TEE 熵”有所放宽。