# userdata 占位/擦除镜像
#
# 设备端 userdata 由 parameter.txt 的 `userdata:grow` 从固定位置延伸到存储末尾，
# 实际容量取决于存储介质，构建期无法得知，因此不生成真实文件系统镜像。
#
# 这里生成一个逻辑大小为 BOARD_USERDATAIMAGE_PARTITION_SIZE 的全零稀疏镜像，
# 用于刷机时覆盖 userdata 开头。首次启动时 fs_mgr 的 partition_wiped() 判定分区
# 已擦除，配合 fstab 中 /data 的 formattable，由 vold 按实际分区容量重新格式化
# f2fs 并启用 metadata encryption，从而自动得到满容量 /data。
#
# 注意：
#   * BOARD_USERDATAIMAGE_FILE_SYSTEM_TYPE 仅保留给 misc_info/上层工具描述 /data
#     的目标文件系统，本镜像不包含 f2fs 文件系统；
#   * 不能用真实 ext4/f2fs 文件系统镜像替代：partition_wiped() 要求分区前 4KB
#     全为 0x00 或全为 0xFF（system/core/libcutils/partition_utils.cpp），而
#     ext4/f2fs 的 superblock 位于偏移 1024 字节处，合法文件系统镜像永远不满足
#     该条件；Android sparse 头部只存在于镜像文件中，fastboot 刷入时会展开为
#     实际内容，也不会写入设备。

USERDATA_IMG := $(PRODUCT_OUT)/userdata.img
USERDATA_WIPE_DIR := $(call intermediates-dir-for,PACKAGING,userdata_wipe)
USERDATA_WIPE_RAW := $(USERDATA_WIPE_DIR)/userdata.$(BOARD_USERDATAIMAGE_PARTITION_SIZE).raw
IMG2SIMG := $(HOST_OUT_EXECUTABLES)/img2simg

$(USERDATA_WIPE_RAW):
	@echo "Generate wipe raw image: $@ ($(BOARD_USERDATAIMAGE_PARTITION_SIZE) bytes)"
	$(hide) mkdir -p $(dir $@)
	$(hide) truncate -s $(BOARD_USERDATAIMAGE_PARTITION_SIZE) $@

$(USERDATA_IMG): $(USERDATA_WIPE_RAW) $(IMG2SIMG)
	@echo "Target userdata wipe image: $@"
	$(hide) $(IMG2SIMG) $(USERDATA_WIPE_RAW) $@

# main.mk 的 `userdataimage` 目标与 droidcore 都通过该变量引用它。
INSTALLED_USERDATAIMAGE_TARGET := $(USERDATA_IMG)

# 镜像内容不依赖具体硬件容量，仅作为构建产物注册到构建图中。
$(call declare-1p-target,$(USERDATA_IMG),)

droidcore: $(INSTALLED_USERDATAIMAGE_TARGET)
