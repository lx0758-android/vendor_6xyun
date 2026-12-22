# Spec Delta

## MODIFIED Requirements

### Requirement: 基于 64 位通用产品与通用 Ramdisk 继承

产品 MUST 继承 LineageOS 24.0 面向无蜂窝、WiFi-only 平板形态的公共产品配置与 64 位基础配置，并以 arm64 为主架构、arm 为辅助架构；继承调整 MUST NOT 改变产品标识、出厂区域默认值与既有硬件能力。

#### Scenario: 双架构构建

- **WHEN** 构建系统属性镜像
- **THEN** 主架构为 arm64、辅助架构为 arm，且均能产出可用的二进制

#### Scenario: 使用 LineageOS 公共产品配置

- **WHEN** 解析产品配置
- **THEN** 产品已继承 LineageOS 24.0 的公共产品配置，不再依赖 AOSP 通用整机产品作为最终产品骨架

#### Scenario: 产品身份保持

- **WHEN** 检查构建产物中的产品属性
- **THEN** 产品标识、设备代号、品牌、型号与制造商仍与 OrangePi-3B 定义一致
