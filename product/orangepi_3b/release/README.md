# vendor/6xyun/product/orangepi_3b/release

本目录是本产品的**发布配置扩展点**，AOSP 原生支持，不需要修改 `build/release/`。

## 结构

```text
release/
├── release_config_map.textproto                    # map 必填项：default_containers
├── release_configs/
│   └── cp2a.textproto                              # 与 AOSP 同名，贡献合并
└── aconfig/
    └── cp2a/
        ├── Android.bp                              # aconfig_value_set 模块
        └── com.android.wm.shell/
            ├── Android.bp                          # aconfig_values 模块
            ├── enable_taskbar_on_phones_flag_values.textproto
            └── enable_tiny_taskbar_flag_values.textproto
```

## 机制

1. 本产品树位于 `vendor/6xyun/product/orangepi_3b/release`，超出
   `build/make/core/release_config.mk` 中 `device/*/*/release`、
   `vendor/*/*/release` 的通配深度，因此由 `ProductConfig.mk` 显式登记：

   ```make
   PRODUCT_RELEASE_CONFIG_MAPS += \
       $(wildcard vendor/6xyun/product/orangepi_3b/release/release_config_map.textproto)
   ```

   未登记时 map 不会参与构建，值集会静默失效。AOSP 内置的 `device/`、`vendor/`
   通配列表仍会照常合并，无需改动上游。

   map 列表顺序为：`build/release` 在前，`device/`、`vendor/` 在后。

2. `build/soong/cmd/release_config/release_config_lib/release_configs.go` 允许多个
   map 对**同名** release config 各自贡献内容（`Finalize()` 按 map 顺序合并
   `Inherits` 与 `Contributions`），所以 `release_configs/cp2a.textproto` 只需写
   自己要追加的部分。

3. `AconfigValueSets` 会按贡献顺序拼进 `RELEASE_ACONFIG_VALUE_SETS`
   （`release_config.go:283-291`，并去重保序），因此本目录的值集排在 AOSP 的
   `...-bp1a` 之后。

4. aconfig 工具按 `--values` 传入顺序解析，后出现的值覆盖先出现的值
   （`build/make/tools/aconfig/aconfig/src/commands.rs:285-325`，同名 flag 的
   `set_state()` 直接覆盖并追加 trace）。所以同名 flag 的覆盖是确定性的。

## 当前内容

本机使用**全手势导航 + Tiny Taskbar（手机形态 Taskbar）**，两个 flag 必须成对出现：

| flag | 值 | 作用 |
| --- | --- | --- |
| `com.android.wm.shell.enable_taskbar_on_phones` | `ENABLED` | 让 SystemUI 的 `supportsTaskbar()` 在手机上成立，移除导航栏、把位置让给 Launcher 的 Taskbar |
| `com.android.wm.shell.enable_tiny_taskbar` | `ENABLED` | 让 Launcher 的 `isTaskbarPresent` 在手机 + 手势模式下成立，真正创建并绘制 Taskbar |

只开前者会导致"D11 现象"（导航栏被移除、Taskbar 没人画）；只开后者则两个栏同时出现。
判定链与代码依据见 `design.md` 的 D11。

配套的设备侧配置：`vendor/6xyun/product/orangepi_3b/overlay/frameworks/base/core/res/res/values/config.xml`
把 `config_navBarInteractionMode` 覆盖为 `2`（全手势）。SystemUI 的
`NavigationModeController` 与 Launcher 的 `NavigationMode`/`DeviceConfiguration.isGestureMode`
读的都是这个资源，因此一处覆盖即可同时生效。

## 约束

- `.textproto` 文件里**不要写注释**（尤其不要以 `//` 开头）。本树里的
  `release-config` 工具（`build/soong/cmd/release_config/release_config_lib/util.go`
  的 `LoadMessage()`）在 `ReleaseConfigMapFactory()` 里忽略了 `prototext.Unmarshal`
  的错误：以 `//` 开头的首行会让整个文件解析失败，最终表现为
  `Release config map ... lacks default_containers`。说明一律写在本 README 或
  相邻的 `Android.bp`（Soong 支持 `//` 注释）里。
- 这里**只能**写 `aconfig_value_sets`，不能声明 build flag：build flag 值必须在
  全树唯一，重复声明会直接报错。
- 新增值集时，子目录名必须是 aconfig 包名，`aconfig_values` 模块名必须符合
  `build/soong/aconfig/aconfig_value_set.go` 的
  `<aconfig_value_set 名替换前缀>-<包名>-all` 规则。
- 换 release（例如以后从 cp2a 升到新 release）时，需要把 `release_configs/` 与
  `aconfig/` 下的目录名同步改成新的 release 名，否则该值集不会生效。

## 系统栏形态切换

三种形态都只改这两处，改完重建 `systemimage productimage` 并两个分区都刷（aconfig 常量在 `system`，导航模式 RRO 在 `product`），随时可切回：

| 形态 | `config_navBarInteractionMode`（overlay） | `enable_taskbar_on_phones` | `enable_tiny_taskbar` |
| --- | --- | --- | --- |
| 手势 + Taskbar（**当前**） | `2` | `ENABLED` | `ENABLED` |
| 手势 + 经典手势条（无 Taskbar） | `2` | `DISABLED` | `DISABLED` |
| 三键 + 经典导航栏 | `0` | `DISABLED` | `DISABLED` |

注意事项：

- 第一行两个 flag 必须成对，只开其一会出现"D11 现象"（导航栏被移除但 Taskbar 没人画）或两个栏叠加；
- 第三行 `enable_taskbar_on_phones` 必须为 `DISABLED`：三键模式下 `isGestureMode=false`，Launcher 不会画 Taskbar，若 SystemUI 仍按该 flag 移除导航栏，屏幕就没有任何系统栏；
- `config_showNavigationBar` 三种形态都保持 `true`，它是导航栏能否被创建的总开关；
- 切换后建议重启一次，让 `Settings.Secure.navigation_mode` 由 `NavigationModeController` 重新写入。

验证：

```sh
cmd overlay lookup android android:integer/config_navBarInteractionMode
settings get secure navigation_mode
dumpsys window | grep -E "mNavigationBar=|NavigationBar0"
```

期望第一行与表格一致，且 `mNavigationBar` 在形态 1 指向 `Taskbar`、形态 2/3 指向 `NavigationBar0`。

## 自检

不编译，只用已构建的 host 工具验证解析与值集顺序：

```bash
./out/release-config --quiet \
    --map build/release/release_config_map.textproto \
    --map vendor/6xyun/product/orangepi_3b/release/release_config_map.textproto \
    --release cp2a --product orangepi_3b --variant userdebug \
    --top . --out_dir /tmp/opencode/rc
grep '^RELEASE_ACONFIG_VALUE_SETS' /tmp/opencode/rc/release_config-orangepi_3b-cp2a.varmk
```

预期输出的末尾是 `... aconfig_value_set-platform_build_release-cp2a aconfig_value_set-6xyun-cp2a`。
