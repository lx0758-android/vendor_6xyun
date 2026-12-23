#
# OrangePi-3B (RK3566) 单板构建钩子
#
# 平台需要的额外镜像：分区参数表、设备树叠加、元数据分区、userdata 占位镜像。
#

-include vendor/6xyun/product/common/build/BuildParameterTxt.mk
-include vendor/6xyun/product/common/build/BuildDtboImage.mk
-include vendor/6xyun/product/common/build/BuildMetadataImage.mk
-include vendor/6xyun/product/common/build/BuildUserdataImage.mk
