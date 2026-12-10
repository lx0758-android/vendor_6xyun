# Design

## Context

- 产品目前继承 `aosp_arm64` → `generic_system` → `languages_default`，`PRODUCT_LOCALES` 是完整语言列表且以 `en_US` 开头；AOSP 构建脚本把首项写成 `ro.product.locale`。AOSP 官方文档 “Add a new device” 也说明 `ro.product.locale` 初始取 `PRODUCT_LOCALES` 的第一项。
- Java 运行时在 `frameworks/base/core/jni/AndroidRuntime.cpp:462-511` 的 `readLocale()` 中按 `persist.sys.locale` → `persist.sys.language/country/localevar` → `ro.product.locale` → `ro.product.locale.language/region` 的顺序确定默认 Locale。`ro.product.locale.language/region` 已废弃，不再使用。
- 时区由 `frameworks/base/services/core/java/com/android/server/SystemTimeZone.java:89-98` 在启动时校验 `persist.sys.timezone`，非法才回落 `GMT`。
- `system/core/init/property_service.cpp:1148-1248` 先加载各分区 build.prop，随后 `:1447-1455` 再加载 `/data/property` 中的持久化属性；持久化值后写入、优先生效。
- 项目约束：不修改 AOSP 上游，产品级配置集中在 `vendor/6xyun/product/<board>/`。

## Goals / Non-Goals

**Goals:**

- 首启即中文（中国）、`Asia/Shanghai`，无需设置向导干预；
- 默认值可被用户设置覆盖，恢复出厂设置后回到默认；
- 只改产品树，构建产物通过标准 AOSP 机制生成。

**Non-Goals:**

- 不引入新的语言/时区设置界面；
- 不关闭 AOSP 的时区自动探测（本机无电话与位置时区 provider，实际不会覆盖默认值）；
- 不改变 AOSP 默认语言集合，只调整顺序。

## Decisions

### D1：用 `PRODUCT_LOCALES` 第一位决定默认 Locale

`build/soong/scripts/gen_build_prop.py:239-240` 会把 `ProductLocales[0]` 写成 `ro.product.locale`，`build/make/core/soong_config.mk:355` 负责 `_` 到 `-` 的转换。`build/make/target/product/languages_default.mk` 的注释也明确 “en_US set as the default language”，即首项就是默认语言。因此：

```make
# 保留 AOSP 完整语言列表，仅把 zh_CN 移到首位作为默认
PRODUCT_LOCALES := zh_CN $(filter-out zh_CN,$(PRODUCT_LOCALES))
```

即可生成 `ro.product.locale=zh-CN`，同时不缩减系统可选语言集合。备选方案有两个：

1. 直接写 `PRODUCT_LOCALES := zh_CN en_US`：会丢弃继承来的完整语言列表，不符合本设计“只调整顺序”的目标，不采用；
2. 直接覆盖 `PRODUCT_PROPERTY_OVERRIDES += ro.product.locale=zh-CN`：官方文档允许覆盖该属性，但会让 `ro.product.locale` 与 `PRODUCT_LOCALES` 的顺序不一致，且 `PRODUCT_LOCALES` 还会进入 `PRODUCT_AAPT_CONFIG`（`build/make/core/product_config.mk:353-358`），两处语义分离，不采用。

不显式设置 `persist.sys.locale`：该属性表示“用户选择”，留给用户与系统写入；若写在 build.prop 中，会与“用户设置优先”的语义混淆。`ro.product.locale` 是 AOSP 规定的无用户设置时的回退值。

### D2：时区用 `persist.sys.timezone` 的默认值语义

```make
PRODUCT_PROPERTY_OVERRIDES += \
    persist.sys.timezone=Asia/Shanghai
```

写入 build.prop 后，init 在无持久化值时采用它；一旦用户或系统写入 `/data/property/persist.sys.timezone`，后续启动以持久化值为准。备选方案是新增 overlay 资源或修改 Framework 默认常量，前者 AOSP 没有对应的 overlayable 资源，后者违反“不改上游”的约束。

`persist.sys.timezone_confidence` 保持默认低置信度：它只影响时区探测的确认策略，不改变实际生效时区；本机没有可用的时区探测 provider。

### D3：不设置 NITZ/网络时区覆盖开关

系统默认按网络/位置信号校准时区；本机未配置位置时区 provider，且无电话模块，故默认值不会被自动探测覆盖。若后续引入时区 provider，属于新的能力变更，不在本 change 内处理。

## Risks / Trade-offs

| 风险 | 说明 | 缓解 |
| --- | --- | --- |
| 已开机设备看不到新默认值 | `/data/property` 已有旧值时优先 | 首次量产或恢复出厂设置后生效；验收使用擦除 data 的设备 |
| 默认语言依赖列表顺序 | `ro.product.locale` 取 `PRODUCT_LOCALES` 首项，后续若有人在该赋值前后追加语言，可能改变顺序 | 赋值使用 `:=` 并在同一行前移 `zh_CN`；验收任务断言首项为 `zh_CN` 且 `ro.product.locale=zh-CN` |
| 时区自动探测未来覆盖默认值 | AOSP 可能按信号调整时区 | 当前无可用 provider；若后续启用，需要重新评估默认值策略 |
| 构建属性写入分区差异 | `ro.product.locale` 由 build.prop 生成，`persist.sys.timezone` 在 system build.prop | 统一从 `ProductConfig.mk` 配置，构建系统负责分发 |
