# Tasks

## 1. 内核与引导配置（本次已完成源码改动）

- [x] 1.1 在 `kernel/common/arch/arm64/boot/dts/rockchip/rk3566-orangepi-3b.dtsi` 增加 `&rng { status = "okay"; }`；验证：源文件末尾存在该覆盖，且 `rk356x-base.dtsi` 中 `rng@fe388000` 默认仍为 `disabled`
- [x] 1.2 在 `u-boot/configs/orangepi-3b-rk3566_defconfig` 增加 `CONFIG_BOARD_RNG_SEED=y`、`CONFIG_DM_RNG=y`、`CONFIG_RNG_ROCKCHIP=y`；验证：`grep -E 'BOARD_RNG_SEED|DM_RNG|RNG_ROCKCHIP' configs/orangepi-3b-rk3566_defconfig` 三项齐全
- [x] 1.3 确认 U-Boot 设备树无需改动；验证：`arch/arm/dts/rk356x-u-boot.dtsi` 中存在 `&rng { status = "okay"; }`

## 2. 构建与刷写

- [x] 2.1 重编内核并确认 dtb 中 TRNG 已使能；验证：`//common:orangepi3b` 构建成功，dtc 反编译 `rk3566-orangepi-3b-v1.1.dtb` / `v2.1.dtb` 均显示 `rng@fe388000` 的 `status = "okay"`
- [x] 2.2 重编 U-Boot 并确认配置真正生效；验证：`u-boot/build/.config` 中 `CONFIG_BOARD_RNG_SEED`、`CONFIG_DM_RNG`、`CONFIG_RNG_ROCKCHIP` 均为 `=y`，且产出新的 `u-boot.itb`
- [x] 2.3 重新打包 boot/dtbo 并刷写内核与 U-Boot；验证：设备正常进入 Android，启动日志完整（`crng init done` 0.000s）

## 3. 启动时间与阻塞验证

- [x] 3.1 冷启动抓串口日志，确认 `random: crng init done` 不晚于 2 秒；验证：实测 0.000000s，且 U-Boot 无 `No RNG device` / `Reading RNG failed`
- [x] 3.2 确认第一阶段不再有秒级空档；验证：`init: Failed to copy /avb ...`（3.435699s）之后 4.2ms 即出现 dm-0 日志
- [x] 3.3 确认 dm-0 紧随 CRNG 就绪；验证：dm-0 于 3.439894s 创建，dm-1/dm-2 分别在 3.441696s / 3.443323s
- [x] 3.4 至少两次冷启动复测；验证：两次的 CRNG 就绪时间与无空档结论一致

## 4. 熵源可观测性与选择

- [x] 4.1 记录实际熵源集合；验证：`rng_available` 为 `rockchip-rng optee-rng`，四项输出已写入 `verification.md`
- [x] 4.2 确认 `/dev/hwrng` 的当前设备是否被 `optee-rng` 抢占；验证：`rng_current=optee-rng`、`rng_quality=1024`、`rng_selected=0`
- [x] 4.3 根据 4.2 决定是否固定快通路；验证：决定不固定，理由与实测已记录在 `verification.md`
- [x] 4.4 若 U-Boot 侧 TRNG 失败，评估是否为 `rockchip_rng` 补时钟使能；验证：B 已生效（CRNG 0.000s），无需补时钟
- [x] 4.5 复核实际 hwrng 节点与 `prng_seeder` 状态；验证：服务 `running` 且 `dmesg` 无 `Hanging forever`，节点为 `/dev/hw_random`
- [x] 4.6 撤销无效的 `/dev/hwrng` + `override` 假设；验证：vendor `ueventd.rc`/`file_contexts`/init rc 三处改动已回退，无需重编 system
- [x] 4.7 重新构建并刷入 vendor 后复核；验证：`init` 不再报 `overrides another service across the treble boundary`，`prng_seeder` 仍正常运行

## 5. 变更记录

- [x] 5.1 把实测时间线补入本次变更记录；验证：`verification.md` 中的数字与 `dmesg` 一致

## Workflow follow-up

- 验证通过后归档本变更，把 `device/entropy` 增量合并进主规格。
- 归档后复查主规格的 Purpose 与场景是否与实际观测一致。