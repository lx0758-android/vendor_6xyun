# Design

## Context

动机见 `proposal.md`。这里把“为什么一行改动需要这么多背景”讲清楚。

### 改造前的配置（问题起点）

`vendor/6xyun/product/orangepi_3b/etc/fstab.orangepi_3b:15`：

```
/dev/block/by-name/userdata /data f2fs noatime,nosuid,nodev,discard,reserve_root=32768,
    resgid=1065,fsync_mode=nobarrier,checkpoint_merge \
    latemount,wait,check,fileencryption=software,
    keydirectory=/metadata/vold/metadata_encryption,quota,reservedsize=128M
```

各 flag 的实际含义：

| flag | 作用 | 出处 |
|---|---|---|
| `fileencryption=software` | 打开文件级加密（FBE），软件实现（内核 fscrypt） | `libfstab/fstab.cpp` 解析 `fileencryption=` |
| `keydirectory=...` | **隐式打开 metadata 加密**（dm-default-key） | `libfstab/fstab.cpp:338` 注释原文 “The keydirectory flag enables metadata encryption” |
| `latemount` | 在后期阶段挂载 | `fs_mgr` |
| `check` | 挂载前做文件系统检查 | `fs_mgr` |
| 缺 `formattable` | **无法自动格式化重建** | `fs_mgr.cpp:1711` 的自动格式化条件需要该 flag |

`should_use_metadata_encryption()`（`system/fs/fs_mgr/fs_mgr.cpp:991`）的判定就是两者同时存在：

```cpp
return !entry.metadata_key_dir.empty() && entry.fs_mgr_flags.file_encryption;
```

### 目标配置（满配）

在保留 AOSP 原始设计的前提下，把本硬件能做到的部分都打开：

```
/dev/block/by-name/userdata      /data          f2fs   noatime,nosuid,nodev,discard,reserve_root=32768,resgid=1065,fsync_mode=nobarrier,checkpoint_merge latemount,wait,check,fileencryption=software,keydirectory=/metadata/vold/metadata_encryption,metadata_encryption=aes-256-xts,quota,reservedsize=128M,formattable
```

与改造前相比只增加了两处：`formattable`（自愈），以及显式的 `metadata_encryption=aes-256-xts`（把默认 cipher 写清楚；`system/vold/MetadataCrypt.cpp` 的 `lookup_cipher("")` 本来就回落 `aes-256-xts`）。

本平台做不到、因此不配置的：`inlinecrypt`、`inlinecrypt_optimized`、`wrappedkey_v0`（需要存储控制器内联加密），以及 UFS 专属的 `sysfs_path` 和需要槽位/OTA 的 `checkpoint=fs`。

### metadata 加密是怎么工作的

```mermaid
flowchart TB
    subgraph META["/metadata 分区"]
        KF["/metadata/vold/metadata_encryption/key"]
        KB["keymaster_key_blob<br/>(被 KeyMint 封装的密钥)"]
    end
    subgraph DATA["/data 分区"]
        DM["dm-default-key<br/>整盘加密层"]
        FS["f2fs 文件系统"]
        FBE["FBE 文件级加密"]
    end
    subgraph SVC["密钥服务"]
        KS2["keystore2"]
        KM["KeyMint"]
    end
    KF --> KB
    KB -- "解封" --> KS2 --> KM
    KB --> DM --> FS --> FBE
```

关键代码路径：

1. **密钥存在 `/metadata` 里**：`MetadataCrypt.cpp:128` `dir = metadata_key_dir + "/key"`。
2. **密钥由密钥服务封装**：`KeyStorage.cpp` `storeKey()` 中，metadata key 使用空认证，于是 `auth.usesKeystore()` 为真 → `generateKeyStorageKey()` 生成 KeyMint 密钥 → 用 `IKeystoreService` 加解密。`Keystore.cpp:107` 还会 `AServiceManager_waitForService("android.system.keystore2.IKeystoreService/default")`。
3. **只有一条路径会创建密钥**：
   - `vdc cryptfs encryptFstab`（`fs_mgr.cpp:1678` / `1732`）→ `needs_encrypt=true` → `makeGen()`
   - `vdc cryptfs mountFstab`（`fs_mgr.cpp:1762` → `VoldNativeService.cpp:644`）**固定 `needs_encrypt=false`** → `neverGen()` → `KeyUtil.cpp:436` 打印 `No key found`
4. **自动格式化需要一个 flag**：`fs_mgr.cpp:1711`
   ```cpp
   if (mount_errno != EBUSY && mount_errno != EACCES &&
       current_entry.fs_mgr_flags.formattable && (wiped || encryption_interrupted)) {
   ```

### 现场故障链（实测）

单独擦除 `/metadata` 后：

```mermaid
sequenceDiagram
    participant F as fs_mgr
    participant V as vold
    participant K as keystore2
    F->>F: prepare_fs_for_mount(/data) → Invalid f2fs superblock
    Note over F: mount 失败，走不到自动格式化分支（缺 formattable）
    F->>V: vdc cryptfs mountFstab (needs_encrypt=false)
    V->>V: read_key → key 文件不存在 → allow_gen=false
    V-->>F: read_key failed / No key found
    F->>F: mount_all late 失败，/data 未挂载
    K->>K: 打开 /data/misc/keystore/persistent.sqlite 失败
    K-->>K: SIGABRT（critical 服务）
    Note over K: init_user0 也失败 → reboot,recovery
```

对应的日志片段（已脱敏）：

```
init: [libfs_mgr] Invalid f2fs superblock on '/dev/block/by-name/userdata'
init: Calling: /system/bin/vdc cryptfs mountFstab /dev/block/by-name/userdata /data false
vold: No key found in /metadata/vold/metadata_encryption/key
vold: read_key failed in mountFstab
init: vdc call failed with error code: 25
keystore2: Failed to open database: ... file:/data/misc/keystore/persistent.sqlite
init: Rebooting into recovery, reason: init_user0_failed
```

### 为什么 `formattable` 单独补上也不够

- 只擦 `/metadata`、`/data` 保持原样时：`/data` **没有被 wiped**（`partition_wiped()` 为假），自动格式化分支依旧进不去 → 仍然失败。这是 AOSP 的语义：metadata key 丢 = 该数据不可恢复，必须连 `/data` 一起重建。
- 补 `formattable` 只解决“**擦 `/data`** 后能自愈”，不解决“**只擦 `/metadata`** 还能开机”。

所以：只补 `formattable` 不能覆盖“单独擦 metadata”这一种，这是 AOSP 的语义，不是配置缺陷。本变更选择**接受这个语义**（保留 metadata 加密），并在规格里要求“失败必须显式、恢复方式是重建 `/data`”，而不是静默重建。

### 这不是“抄错作业”

Cuttlefish、dragonboard、hikey 的 fstab 都带 `keydirectory=/metadata/vold/metadata_encryption`（例如 `device/google/cuttlefish/shared/config/fstab.in:8`）。它是 AOSP 的默认做法，也是 CDD 对 metadata 加密要求的落点。差别只在：那些配置的 `/data` 同时带 `formattable`，并且产线整包刷写，不会出现“只擦 metadata”。

### FBE 与 dm-default-key 的区别（取舍的实质）

| 维度 | dm-default-key（metadata 加密） | FBE（`fileencryption=software`） |
|---|---|---|
| 加密范围 | 整块设备：文件内容、文件名、目录结构、空闲空间 | 文件内容 + 文件名 |
| 离线可见 | 几乎不可见 | 目录结构、文件大小等元数据可见 |
| 密钥位置 | `/metadata`，由密钥服务封装 | `/data` 内的密钥目录，由密钥服务封装 |
| 与 `/metadata` 的耦合 | 强耦合，key 丢即不可恢复 | 无耦合，`/metadata` 随便擦 |
| 自愈 | 需 `formattable` + 同时重建 `/data` | `formattable` 即可 |

### `fileencryption=` 的可选项与平台可用性

fstab 的取值最终被解析成 `contents:filenames:flags`（`system/extras/libfscrypt/fscrypt.cpp`，`ParseOptionsForApiLevel`）。

**contents 模式**（`fscrypt.cpp:50-56`）：

| 取值 | 内核 mode | 说明 |
|---|---|---|
| `aes-256-xts` | `FSCRYPT_MODE_AES_256_XTS`（1） | 默认，文件内容用 AES-256-XTS |
| `software` | 同上 | 与 `aes-256-xts` 完全等价的别名 |
| `adiantum` | `FSCRYPT_MODE_ADIANTUM`（9） | XChaCha12 + AES-Adiantum，面向无 AES 加速的 CPU |
| `ice` | `FSCRYPT_MODE_PRIVATE`（127） | 硬件 inline crypto engine；该 mode 号不在上游内核中 |

**filenames 模式**（`fscrypt.cpp:58-63`）：`aes-256-cts`（默认）、`aes-256-heh`（Android 10 前遗留）、`adiantum`（必须与 contents 同时选）、`aes-256-hctr2`。

**第三段 flags**（`fscrypt.cpp:226-243`）：

| flag | 含义 | 依赖 |
|---|---|---|
| `v1` / `v2` | 策略版本 | — |
| `inlinecrypt_optimized` | `IV_INO_LBLK_64` | 需要 inline encryption |
| `emmc_optimized` | `IV_INO_LBLK_32` | 仅允许 32-bit DUN 硬件，否则 vold 拒绝（`system/vold/FsCrypt.cpp:334`） |
| `wrappedkey_v0` / `wrappedkey` | 硬件封装密钥 | 需要 blk-crypto 的 hardware-wrapped keys |
| `dusize_4k` | 4K DUN | 配合硬件 |

`fileencryption` 不带等号也合法（`system/fs/fs_mgr/libfstab/fstab.cpp:288`），等价于空串、走默认值。

默认值推导（`first_api_level > Q`）：`aes-256-xts:aes-256-cts:v2` + 16 字节填充。本平台继承 `aosp_arm64.mk`，其 `build/make/target/product/aosp_arm64.mk:68` 继承 `gsi_release.mk`，后者把 `PRODUCT_SHIPPING_API_LEVEL` 设为 `PLATFORM_SDK_VERSION`（Android 17，远大于 30），因此走 v2 + 16 字节填充。

平台可用性判定：

| 选项 | 能否用 | 依据 |
|---|---|---|
| `software` / `aes-256-xts` | 可以（现状） | 内核 `fscrypt_modes` 有 XTS，已实测 |
| `adiantum` | 可以但不建议 | `CONFIG_CRYPTO_ADIANTUM=y`（`kernel-6.18` 的 `gki_defconfig:789`）；Cortex-A55 有 AES 指令，Adiantum 只会更慢 |
| `ice` | 不行 | 内核 UAPI 只定义到 mode 10（`common/include/uapi/linux/fscrypt.h:25-32`），无 127；`sdhci-of-dwcmshc.c` 也没有 inline crypto 的 `crypto_ops` |
| `inlinecrypt_optimized` | 无收益 | 框架有 `CONFIG_BLK_INLINE_ENCRYPTION=y`，但 MMC 控制器不提供 keyslot；且当前 fstab 未挂 `inlinecrypt`，f2fs 不会走内联路径 |
| `emmc_optimized` | 会被拒绝 | `system/vold/FsCrypt.cpp:334` 在非 32-bit DUN 硬件上直接报错 |
| `wrappedkey` / `wrappedkey_v0` | 不行 | 内核 `fs/crypto/inline_crypt.c:237` 在块设备不支持 hardware-wrapped keys 时返回 `EOPNOTSUPP` |
| `aes-256-xts:aes-256-hctr2` | 可以用 | `CONFIG_CRYPTO_HCTR2=y`（`gki_defconfig:790`）；但无 inline encryption 时收益很小 |

结论：本平台真正可用的只有 `software`（等价 `aes-256-xts`）与 `adiantum`，后者性能更差，因此维持 `software`。

## Goals / Non-Goals

**Goals:**

- 在本硬件允许的范围内做到最完整的加密形态：元数据加密（dm-default-key）+ 软件文件级加密（FBE）。
- 让 `/data` 具备自愈能力：擦除或无效时一次开机自动重建。
- 两类密钥都由密钥服务封装（后续硬件 TEE 仍有意义）。
- 把“元数据密钥丢失不可恢复”这一 AOSP 语义显式化，避免误以为是缺陷。

**Non-Goals:**

- 不实现内联加密与硬件封装密钥（平台无存储控制器 ICE）。
- 不实现 UFS 专属能力（`sysfs_path`）与需要槽位的文件系统 checkpoint。
- 不改变 AVB 与证明策略。
- 不修改上游 AOSP；只改设备 fstab。

## Decisions

### D1：保留 metadata 加密，补 `formattable`，接受 AOSP 语义

| 方案 | 只擦 `/metadata` | 擦 `/data` | 加密范围 |
|---|---|---|---|
| A：保留 `keydirectory` + `formattable`（选择） | 显式失败，需连 `/data` 一起重建 | 自动重建 | 整块设备 + 文件级 |
| B：删除 `keydirectory` + `formattable` | 能开机 | 自动重建 | 只有文件级 |

目标是复现 AOSP 的完整加密形态，因此选 A。AOSP 的语义本来就是“元数据密钥丢失 = 该数据不可恢复”，产线通过整包刷写规避；开发板接受这一点，并在规格里要求**显式失败**而不是静默重建（静默重建等于无提示地抹掉用户数据）。

如果将来要求“单擦 metadata 也能开机”，只能在 `vendor/6xyun/source/patches/` 里给 `fs_mgr`/`vold` 增加“密钥缺失即重建 + 明确确认”的逻辑，属于独立变更。

### D2：保留 `fileencryption=software`

不切 `ice`/`inlinecrypt`：已在 Context 的「`fileencryption=` 的可选项与平台可用性」中逐项核对——内核没有 `FSCRYPT_MODE_PRIVATE`（127），MMC 控制器（`sdhci-of-dwcmshc`）也没有 inline crypto 的 `crypto_ops`，`wrappedkey` 在块设备不支持时直接 `EOPNOTSUPP`。切过去只会把一个问题换成另一个问题。软件 FBE 在本平台已验证可用，先保住“有加密且不砖”。

metadata 加密沿用默认的 `aes-256-xts`（raw key），不启用 `wrappedkey`。

### D3：两类密钥都由密钥服务封装

`fileencryption=software` 的 FBE 密钥与 metadata 密钥都走 `KeyStorage` → `IKeystoreService`（`system/vold/KeyStorage.cpp`）。这意味着：

- 两类密钥都不会明文落盘；
- 后续把 KeyMint 切到 TEE（`orangepi-3b-optee-bringup`）时，两类密钥的封装一起获得硬件保护，**不需要再改 fstab**；
- metadata 密钥的解封发生在 `/data` 挂载之前，因此密钥服务必须在早启阶段可用——这是启动链上的硬约束（现有实现由 `class early_hal` 满足）。

### D4：迁移必须重建 `/data`

启用 metadata 加密后，不能把已有的明文 `/data` 直接套上 dm-default-key：dm-default-key 会按新密钥去解旧内容，结果是乱码。因此无论从“明文”还是“FBE-only”切过来，都必须重建 `/data`：

```bash
# 方式一（推荐）：刷有效空镜像
fastboot flash userdata out/target/product/orangepi_3b/userdata.img

# 方式二：清零后由 formattable 自愈
fastboot erase userdata
```

```mermaid
flowchart LR
    A["旧 /data<br/>明文或 FBE-only"] --> B{"如何重建"}
    B -- "flash userdata.img" --> C["有效空 f2fs"]
    B -- "erase userdata" --> D["全 0 → wiped"]
    C --> E["挂载 → encryptFstab 生成 metadata key → 建 dm 设备"]
    D --> F["formattable 命中 → encryptFstab 格式化并生成 metadata key"]
    E --> G["启用 FBE → 开机完成"]
    F --> G
```

### D5：满配的边界由平台能力决定

本平台不具备存储控制器内联加密，因此 `inlinecrypt`、`inlinecrypt_optimized`、`wrappedkey_v0` 一律不配置；`sysfs_path` 是 UFS 专属，`checkpoint=fs` 需要槽位与 OTA 语义，也不配置。规格要求“声明必须与实测一致”，避免写出平台做不到的加密能力。

## Risks / Trade-offs

| 风险 | 缓解 |
|---|---|
| 元数据密钥丢失后数据不可恢复 | 已在规格中显式化：失败要可诊断，恢复方式是重建 `/data`；**不**静默重建，避免无提示抹数据 |
| 一次性重建 `/data` 会丢数据 | 迁移步骤中明确；开发板默认接受 |
| 有人只改 fstab 不重建，导致起不来 | 在 tasks 中把“重建”作为同一组任务，并写进回滚说明 |
| 迁移期的失败签名不可预期（可能不是 recovery） | 以 `/data` 挂载与加密属性为判据，不以具体重启 reason 判断 |
| 平台不支持内联加密/硬件封装密钥 | 不声明、不配置；规格要求声明与实测一致 |
| 不满足 GMS 对 verified boot / 证明的要求 | 与本变更无关；本设备不启用 GMS/AVB，单独评估 |

## Migration Plan

1. 修改 fstab：补 `formattable`，显式写 `metadata_encryption=aes-256-xts`，保留 `keydirectory` 与 `fileencryption=software`。
2. 构建并刷写 vendor（fstab 在 vendor 分区）。
3. 重建 `/data`（D4）。未完成这一步时，首次启动的失败表现**不可预期**：本次观察到的是 `reboot,netbpfload-missing`（tethering APEX 未激活，`bpfloader` 占位服务触发重启），但也可能表现为其它启动期失败，**不保证进入 recovery**。判断迁移是否成功应以 `/data` 是否挂载和加密属性为准，不要把某个具体重启 reason 当作判据。
4. 首次开机验证：`/data` 挂载、`ro.crypto.state=encrypted`、`ro.crypto.type=file`、`ro.crypto.metadata.enabled=true`、密钥服务正常。
5. **回滚**：恢复 fstab 原行并重刷 vendor；`/data` 需要再次重建（因为旧内容与新策略不兼容）。

## Open Questions

- 是否引入 `vendor/6xyun/source/patches/` 补丁，实现“元数据密钥缺失即重建 + 明确确认”，以换取单擦 metadata 也能开机？
- f2fs 增强（`gc_merge`、`atgc`、`age_extent_cache`、压缩）是否作为后续独立变更引入？它们与加密正交，但不属于本变更的范围。
- 是否引入 `inlinecrypt` + `wrappedkey` 以获得更好的性能与密钥绑定？需要先验证块设备能力。