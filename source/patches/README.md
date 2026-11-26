# vendor/6xyun/source/patches

本目录保存**不得已修改 AOSP / 内核上游**时使用的补丁。原则是能用设备侧配置
（`vendor/6xyun/product`、`vendor/6xyun/source`）解决的就不打补丁；必须改上游时，改动以补丁
形式落在这里，`repo sync` 之后可幂等重放。

## 目录结构

```text
patches/
├── aosp/<仓库路径>/              # AOSP 仓库补丁，路径与代码树一致
│   ├── external/drm_hwcomposer/
│   ├── external/minigbm/
│   └── external/v4l2_codec2/
├── kernel/<主题>/                # 内核补丁（来源、基线等见各自 README）
│   ├── hdmi-hotplug/
│   └── rkvenc-v1/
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
python3 vendor/6xyun/.hook/patches.py            # 手动重放补丁，幂等
source build/envsetup.sh                          # vendorsetup.sh 会自动调用
```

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

- 已应用（`git apply --reverse --check` 通过）→ 跳过；
- 补丁新建的未跟踪文件残留 → 先清理，再应用；
- 未应用（`git apply --check` 通过）→ 应用；
- 都不通过 → 报错退出，需要人工处理冲突。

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