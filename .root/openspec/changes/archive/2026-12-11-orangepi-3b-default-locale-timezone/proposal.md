# Proposal

## Why

本产品面向中国市场整机出货，但当前继承的 AOSP 通用产品把 `ro.product.locale` 默认为 `en-US`、时区默认为 `GMT`，导致首次开机语言为英文、时间显示为 UTC，与产品定位不符，用户必须在设置向导中手工修改。

## What Changes

- 把 `zh_CN` 前移到继承的 `PRODUCT_LOCALES` 列表首位，保留 AOSP 默认的完整语言集合，使构建生成的 `ro.product.locale` 为 `zh-CN`，Java 运行时默认 Locale 初始化即“中文（简体，中国）”。
- 通过构建属性提供出厂默认时区 `persist.sys.timezone=Asia/Shanghai`，首个可写数据分区周期内生效。
- 时区沿用 `persist.*` 的“默认值”语义：用户或系统在 `/data/property` 中写入的值优先于 build.prop，出厂默认不会覆盖用户的显式设置。
- 全部改动限定在产品树 `vendor/6xyun/product/orangepi_3b/ProductConfig.mk`，不修改 AOSP 上游、不改 Framework 资源。

## Capabilities

### New Capabilities

（无）

### Modified Capabilities

- `device/product-definition`：新增“出厂区域默认值（语言、地区、时区）”要求——产品 MUST 以中文（中国）与 `Asia/Shanghai` 作为首启默认，且不覆盖用户后续的显式设置。

## Impact

- `vendor/6xyun/product/orangepi_3b/ProductConfig.mk`（产品配置）；
- 生成的 `system`/`product`/`vendor` 分区 `build.prop`（`ro.product.locale`、`persist.sys.timezone`）；
- 首启配置：默认 Locale 与默认时区；设置界面无新增入口；
- 不影响用户手动切换语言/时区，也不影响已持久化的用户设置。
