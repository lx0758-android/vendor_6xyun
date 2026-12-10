# Tasks

## 1. 产品默认值配置

- [x] 1.1 在 `vendor/6xyun/product/orangepi_3b/ProductConfig.mk` 用 `PRODUCT_LOCALES := zh_CN $(filter-out zh_CN,$(PRODUCT_LOCALES))` 把 `zh_CN` 前移到继承列表首位（保留完整语言集合），使生成的 `ro.product.locale` 为 `zh-CN`；验证：`get_build_var PRODUCT_LOCALES` 首项为 `zh_CN`，构建产物 `system/etc/build.prop` / `product/etc/build.prop` 中存在 `ro.product.locale=zh-CN`，且配置中未把语言列表缩减为固定两项
- [x] 1.2 在同一文件添加 `PRODUCT_PROPERTY_OVERRIDES += persist.sys.timezone=Asia/Shanghai`；验证：配置中存在该属性，且注释说明 `persist.*` 的默认值语义

## 2. 构建验证

- [x] 2.1 构建受影响镜像 `m systemimage productimage vendorimage`；验证：构建成功，生成的各分区 `build.prop` 中 `ro.product.locale` 与 `persist.sys.timezone` 取值符合预期

## 3. 首启与用户设置验证

- [x] 3.1 在擦除 data 的设备上首次开机；验证：`getprop ro.product.locale` 返回 `zh-CN`，设置界面的系统语言显示“中文（简体）”，系统 UI 为中文
- [x] 3.2 同一台设备检查时区；验证：`getprop persist.sys.timezone` 返回 `Asia/Shanghai`，`date` 显示 CST（UTC+8）时间，设置中的时区为“中国标准时间（北京）”
- [x] 3.3 验证用户设置优先；验证：在设置中切换语言为英文并修改时区，重启后 `getprop persist.sys.locale` 与 `getprop persist.sys.timezone` 保持用户值，系统语言/时间不回退
- [x] 3.4 验证恢复出厂设置；验证：恢复出厂设置后重新开机，语言与时区回到 `zh-CN`、`Asia/Shanghai`
- [x] 3.5 验证语言列表未被裁剪；验证：设置 → 系统 → 语言和输入法 → 语言 中仍能看到 AOSP 默认语言集合（如 English、日本語、Deutsch 等），且当前默认项为“中文（简体）”

## 4. 收口

- [x] 4.1 运行 `openspec validate orangepi-3b-default-locale-timezone --strict` 并核对 spec 与实际配置一致；验证：校验通过，无未覆盖的验收场景

## Workflow follow-up

- 按项目评审要求确认后归档本 change。
- 归档后确认 `openspec/specs/device/product-definition/spec.md` 已包含“出厂区域默认值”要求。
