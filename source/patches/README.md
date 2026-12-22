# vendor/6xyun/source/patches

本目录保存**不得已修改 AOSP / 内核上游**时使用的补丁。原则是能用设备侧配置
（`vendor/6xyun/product`、`vendor/6xyun/source`）解决的就不打补丁；必须改上游时，改动以补丁
形式落在这里，`repo sync` 之后可幂等重放。

## 目录结构

```text
patches/
├── aosp/<仓库路径>/              # AOSP / LineageOS 仓库补丁，路径与代码树一致
│   ├── external/drm_hwcomposer/
│   ├── external/minigbm/
│   ├── external/v4l2_codec2/
│   ├── hardware/interfaces/
│   └── system/cros-codecs/
├── kernel/<主题>/                # 内核补丁（来源、基线等见各自 README）
│   ├── hdmi-hotplug/
│   ├── rkvenc-v1/
│   └── v4l2-afbc-fourcc/
└── optee_os/                     # OP-TEE 平台/性能补丁（留档 + 重建）
```

## 命名约定

```text
<序号>-<组件>-<动作>.patch
```

例如：

- `0001-cros-gralloc-drop-drm-master.patch`
- `0001-drmhwc-drop-unusable-displays.patch`
- `0001-v4l2-encoder-rgba-input.patch`
- `0003-v4l2-encoder-plane-size.patch`
- `0007-rkvenc-rgba-input.patch`

同一目录内按序号顺序应用，后面的补丁可以基于前面补丁应用后的上下文。
**每个补丁自带 `From` / `Subject` 和中文说明**，改了什么、为什么改、验证方式
都写在补丁头部，不依赖本 README。

## 应用方式

```bash
python3 vendor/6xyun/.hook/patches.py            # 手动重放/检查补丁，幂等
```

日常同步流程中由 `repo post-sync` 钩子自动执行 `links.py` 与 `patches.py`；
`vendorsetup.sh` 只负责环境初始化，不重复执行补丁（避免每次打开 shell 都触发
git 检查）。若未经过 `repo sync` 而直接恢复工作区，可手动执行上面的命令。

`repo sync` 需要带 `--force-checkout`：它会把上次应用的补丁当作未提交修改丢弃，
随后由 `post-sync.py` 钩子自动重放补丁。

```bash
repo sync -c -d --force-checkout
```

> `repo` 没有 `pre-sync` 钩子；同步前「回退补丁」由 `--force-checkout` 完成。
> 该选项会丢弃所有未提交修改，上游改动必须走补丁流程。

钩子入口固定为 `vendor/6xyun/post-sync.py`（repo 要求钩子文件名为 `post-sync.py`），
它只负责编排；实现拆分为 `.hook/links.py`（软链接）和 `.hook/patches.py`
（补丁重放），两者都可以独立执行。

`.hook/patches.py` 会遍历 `aosp/` 下的所有 `*.patch`，对每个仓库执行：

- 全部已应用（每个补丁 `git apply --reverse --check` 通过）→ 跳过；
- 全部未应用（每个补丁 `git apply --check` 通过）→ 依次应用；
- 补丁新建的未跟踪文件残留 → 先清理，再应用；
- 混合状态，或某个补丁因后续补丁改了同一文件的上下文而两种检查都失败：
  用临时 index 从最后一个补丁开始反向应用，判断整栈的真实应用状态。临时
  index 只写 `GIT_INDEX_FILE`，不改工作区、不刷新文件时间；确认后只补装
  未应用的补丁；
- 临时 index 也无法判定 → 报错退出，需要人工处理冲突。

同一批补丁尽量避免多个补丁修改同一文件的相邻区域；确实需要分开时，上面的
临时 index 逻辑可以处理幂等判定，但 `repo sync` 后的首次顺序应用仍要求每个
补丁按序号能独立应用。

新补丁必须以**上一轮补丁应用后的状态**为蓝本生成，只包含本轮新增的修改。
不要从干净上游另生成一份“覆盖旧补丁”的版本，否则会出现两个补丁各自包含
同一批改动、按序重放必然冲突。

### LineageOS 24.0 基线说明

- `external/drm_hwcomposer`、`external/minigbm` 与现有 AOSP 26Q2 提交一致，补丁可直接按序应用。
- `hardware/interfaces` 使用 LineageOS fork，当前补丁基于其工作区 HEAD 验证通过。
- `external/v4l2_codec2` 使用 LineageOS fork（已包含 AIDL 迁移、RGBA 格式支持、HEVC level
  转换与 AV1/P010 等提交），设备补丁已据此重基：`0002` 的组件商店注册沿用
  `ro.vendor.v4l2_codec2.encoder.supported.hevc` 属性门控，`0005` 的 AFBC Fourcc 修改与
  Lineage 新增的 P010 声明合并，其余补丁按新基线顺序重新生成。
- `system/cros-codecs` 由本地 manifest 引入 AOSP `main` 分支，14 个补丁在
  `5ff6d693ffae0b36935b8fc13092c733b4c2646f` 上验证通过；若上游漂移导致补丁上下文变化，
  需重新验证补丁或固定提交后再更新本说明。

### 验证：临时工作区重放 + diff

验证补丁是否完整覆盖当前工作区，不要依赖单补丁的 reverse-check，直接重放：

```bash
repo_root=$(pwd)
for repo in external/drm_hwcomposer external/minigbm external/v4l2_codec2 \
            hardware/interfaces system/cros-codecs; do
    patch_dir="$repo_root/vendor/6xyun/source/patches/aosp/$repo"
    tmp=$(mktemp -d "/tmp/opencode/patch-verify-XXXXXX")
    git -C "$repo" worktree add --detach "$tmp" HEAD >/dev/null
    for patch in "$patch_dir"/*.patch; do
        git -C "$tmp" apply "$patch" || echo "APPLY FAIL: $repo/$(basename "$patch")"
    done
    diff -ru --no-dereference --exclude=.git "$tmp" "$repo" && echo "MATCH: $repo"
    git -C "$repo" worktree remove --force "$tmp"
done
```

`diff` 无输出即表示补丁从干净上游完整复现了工作区。当前五个仓库均已通过。

`kernel/` 下的补丁不参与 Android 构建，由维护者在内核仓库按各自 README 说明处理。

## 新增补丁

1. 在对应仓库里完成修改并验证；
2. 生成补丁：

   ```bash
   git -C <repo> diff > /path/to/vendor/6xyun/source/patches/aosp/<repo>/<序号>-<组件>-<动作>.patch
   ```

3. 在补丁头部补上 `From`、`Subject` 和中文说明（改动、原因、验证方式）；
4. 用 `git -C <repo> apply --reverse --check <patch>` 确认与当前工作树一致；
5. 确认 `python3 vendor/6xyun/.hook/patches.py` 可以幂等执行。

> 上游更新后，优先采用上游实现；确认仍需要保留时再重新生成补丁。