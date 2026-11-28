# 验收记录

记录 `early-boot-entropy` 的上机结果。设备路径、序列号与镜像哈希按约定不写入本文档。

## 环境

| 项 | 值 |
| --- | --- |
| 平台 | RK3566（Orange Pi 3B v1.1） |
| 内核 | `6.18.33-android17-6-maybe-dirty-4k`，GKI mixed build |
| 内核改动 | 板级 DTS 使能 `rng@fe388000`（`status = "okay"`） |
| U-Boot 改动 | `CONFIG_BOARD_RNG_SEED=y`、`CONFIG_DM_RNG=y`、`CONFIG_RNG_ROCKCHIP=y` |
| 用户态 | AOSP 17；`fs_mgr`/`libdm`/SELinux 未改动 |
| 观测时间 | 2026-11-28 冷启动 |

## 关键结果

| 观测点 | 变更前 | 变更后 |
| --- | --- | --- |
| `random: crng init done` | 15.245928s | **0.000000s**（DT 解析阶段，早于 `Machine model`） |
| `Failed to copy /avb ...` → `Created logical partition ... dm-0` | 3.524250s → 15.247500s（11.72s 空档） | 3.435699s → **3.439894s（4.2ms）** |
| dm-1 / dm-2 创建 | 15.249288s / 15.251007s | 3.441696s / 3.443323s |
| `uninitialized urandom read` | 未确认 | 无 |
| `rng_available` | `none` | `rockchip-rng optee-rng` |
| `rng_current` / `rng_quality` | `none` / — | `optee-rng` / `1024` |
| `rng_selected` | — | `0`（未固定） |
| `/dev/hwrng` | — | 不存在（见下） |

dm 设备 UUID 抽样（均为 UUIDv4 格式且互不相同）：

```
dm-0: d14538aa-5534-43c1-b219-9e0e15a97836
dm-1: 70d9469c-e9c7-45e2-beac-3a622514e45f
```

结论：

- **引导种子通路（B）生效**：CRNG 在 0.000s 就绪，说明 U-Boot 通过 `/chosen/rng-seed`
  提供的种子被内核信任并计入熵；`Reading RNG failed` 未出现，U-Boot 侧 TRNG 正常。
- **内核 SoC TRNG 通路（A）生效**：`rockchip-rng` 出现在 `rng_available` 中。
- **第一阶段随机数阻塞消失**：`Failed to copy /avb` 到 dm-0 创建之间仅 4.2ms（原 11.72s）。
- **TEE RNG 按预期参与竞争**：`optee-rng`（quality 1024）注册后抢占 `rockchip-rng`
  （quality 900）成为 current；不影响开机，是否固定见 4.3。

## 分项结果

| 任务 | 验收内容 | 结果与证据 |
| --- | --- | --- |
| 3.1 | `crng init done` ≤2s | 通过：0.000000s |
| 3.2 | 第一阶段无秒级空档 | 通过：相邻 init 日志差 4.2ms |
| 3.3 | dm-0 紧随 CRNG 就绪 | 通过：dm-0 在 3.439894s，三块逻辑分区均在毫秒级完成 |
| 4.1 | 熵源集合可观测 | 通过：`rng_available` 同时列出 `rockchip-rng` 与 `optee-rng` |
| 4.2 | 当前设备与质量可判读 | 通过：`rng_current=optee-rng`、`rng_quality=1024`、`rng_selected=0` |
| 4.3 | 是否固定快通路 | 决定不固定：当前选择无启动影响，且 `/dev/hwrng` 未暴露；保持 OP-TEE 高质量声明 |
| 4.4 | U-Boot 侧 RNG 是否需补时钟 | 无需：B 已生效，未出现 `No RNG device` / `Reading RNG failed` |
| 4.5 | `prng_seeder` 状态 | 通过：服务 `running`，`dmesg` 无 `Hanging forever` / `HWRNG read failed`；实际节点是 `/dev/hw_random` |
| 4.6 | `/dev/hwrng` 假设回退 | 通过：`override` 被 treble 边界拒绝，`/dev/hwrng` 不存在；三处 vendor 改动已撤销，无需重编 system |
| 5.2 | 实测数据入库 | 通过：本文件与 `tasks.md` 已更新 |

## 关于 `/dev/hwrng` 与 `prng_seeder`

- 内核 uevent 里的 `DEVNAME=hwrng`（`drivers/char/hw_random/core.c` 的
  `nodename = "hwrng"`），但 Android 的 ueventd **对 misc 设备不使用 DEVNAME**：除
  `dm-user`/`vfio`/`ublk` 等特例外，节点名取 `Basename(uevent.path)`
  （`system/core/init/devices.cpp` 的 `HandleUevent()` 末尾分支）。本设备的 sysfs
  路径是 `/devices/virtual/misc/hw_random`，所以节点是 **`/dev/hw_random`**。
- 这与 AOSP 的 `ueventd.rc`、`file_contexts`、`prng_seeder` 默认路径完全一致，
  实测节点为 `cr-------- prng_seeder prng_seeder 10, 183`。
- 旧启动日志里的失败是 **OP-TEE RNG 读取失败**（`HWRNG read failed`），不是节点
  命名问题；OP-TEE 改成软件 PRNG 后，`prng_seeder` 自动恢复正常，本次启动只有
  “started service”，没有 setup 失败。
- 尝试用 vendor init rc 的 `override` 改读取源会被 init 拒绝：
  `service 'prng_seeder' overrides another service across the treble boundary`
  （vendor rc 在 `vendor_init` 子上下文中解析，与系统服务 subcontext 不同，
  `system/core/init/service_parser.cpp`）。因此该方案不可用，也已回退。
- 结论：`prng_seeder` 不需要任何设备侧改动；本次变更只保留熵源相关修改。下次重编
  vendor 后，init 日志里的 override 报错会消失。

## 回退矩阵

| 回退项 | 操作 | 结果 |
| --- | --- | --- |
| 内核 TRNG | 移除板级 DTS 的 `&rng { status = "okay"; }` | 仍由引导种子保证 CRNG 早早就绪 |
| 引导种子 | 撤销 U-Boot 三个配置项 | 只剩内核 TRNG，CRNG 预计 1~3s 就绪 |
| 信任策略 | 内核命令行加 `random.trust_bootloader=off` | 种子只混入不记账，行为回退到仅内核熵源 |

## 待补充

- 任务 3.4：第二次冷启动复测（当前仅一次观测）。
- 任务 4.7：重新构建 vendor 镜像，确认 `/dev/hwrng`、`prng_seeder` 与日志状态。
- 任务 5.1：在板上文档记录质量偏离与产品化复评要求。