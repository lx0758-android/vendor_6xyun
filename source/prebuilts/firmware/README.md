# UWE5622 固件与板级参数

本目录存放 OrangePi-3B v1.1 板载 UNISOC UWE5622（CDW-20U5622）组合芯片所需的
闭源固件与射频参数文件，由 `vendor/6xyun/product/orangepi_3b/ProductConfig.mk`
安装到 `/vendor/firmware/`。

内核侧的两个入口都指向该目录：

- 内核命令行 `firmware_class.path=/vendor/firmware`（`BoardConfig.mk`），供
  `request_firmware()` 查找蓝牙 INI；
- 设备树 `uwe-bsp` 的 `unisoc,btwf-file-name = "/vendor/firmware/wcnmodem.bin"`，
  供 WCN 核直接按绝对路径读取 WiFi/蓝牙共用固件。

## 文件清单

| 文件 | 用途 | 大小 | SHA-256 |
|---|---|---|---|
| `wcnmodem.bin` | WCN 核固件（WiFi + 蓝牙共用），驱动下载到芯片 | 947120 | `119b87ce30875734a67462f7293fb8fe85acf3270fe8b78c978ae24be7715a80` |
| `bt_configure_pskey.ini` | 蓝牙 PSKEY 参数，内核在 rfkill 上电时经 HCI 厂商命令下发 | 5284 | `dea8104861a7ad104b3d6686e073f821cb0250b1b9d52fcc2ef7e69e8249b5dc` |
| `bt_configure_rf.ini` | 蓝牙射频参数，同上 | 3050 | `4044252baefdfa0e884b61d4c42f4d07f74a8f3121ba1923e782968d013d617d` |
| `wifi_2355b001_1ant.ini` | WiFi 板级射频参数（UWE5622，单天线） | 6703 | `1f3c40ec245a8d0b99ad1c23706597d6dd5008ab80cefb7bcc1956efc4e938f7` |

文件名中的 `2355b001` 是芯片 ID，`1ant` 表示单天线；驱动运行时按
`wifi_<chipid>_<ant>ant.ini` 拼出该文件名（`unisocwifi/rf_marlin3.c`），
改名或换天线数时必须同步修改固件文件名与 `ProductConfig.mk` 的拷贝规则。

## 来源与许可限制

- 这些是**厂商闭源二进制**，无法从 AOSP 或内核源码重新构建。
- `wcnmodem.bin` 取自主线 kernel 移植环境中的
  `/lib/firmware/uwe5622/wcnmodem.bin`（`~/projects/linux/buildfs/debian_rootfs`
  下的同版本文件）。它是**裸镜像**，直接下载到 CP2 的 `CP_START_ADDR`，
  首字节不是 `WCNM`，因此 `marlin_firmware_parse_image()` 会跳过镜像表解析。
  不要换成 `armbian/firmware` 里的 `wcnmodem-38222.bin`（`WCNM` 容器，
  含 `3EAB`/`3LAB`）或驱动仓库自带的 `wcnmodem.bin.hex`（`3EAA`/`30AC`）：
  这两种是带镜像表的分发包，与本板主线验证过的裸镜像不是同一形态。
- `bt_configure_pskey.ini`、`bt_configure_rf.ini`、`wifi_2355b001_1ant.ini`
  取自社区维护的 `armbian/firmware` 仓库（`uwe5622/` 与仓库根目录）。
- 再分发受厂商许可限制：仅用于本板开发调试，不构成任何明示或暗示的授权；
  对外发布镜像前需要确认上游许可条款。固件不包含在本仓库的源码许可范围内。
- 若拿到板卡厂商镜像中的同版本文件，应以厂商文件替换并同步更新本文档的
  SHA-256。

## 替换方法

1. 把新文件放到本目录，保持上表中的文件名；
2. 更新本文档的 SHA-256 与来源说明；
3. 重新构建 `vendorimage` 并烧写，启动后确认：

   ```bash
   ls -l /vendor/firmware
   dmesg | grep -iE 'wcnmodem|btwf|bt_configure|firmware'
   ```

4. 固件不匹配时典型表现：`uwe5622_bsp_sdio` 下载失败、`start_marlin` 返回
   错误、蓝牙 rfkill 保持 soft-blocked（HAL 报 `TRANSPORT_ERROR`）。

## 形态说明

本板固件是裸镜像（947120 字节），不是 `WCNM` 容器：

```text
50 0f 1a 00 19 03 10 00 7b 03 10 00 9d 03 10 00 ...
```

驱动侧行为对应 `marlin_firmware_parse_image()`：既不是 `WCNM` 也不是
`WCNE` 时不做镜像表解析，`marlin_firmware_write()` 直接把整份数据写到
`CP_START_ADDR`。如果换成带 `WCNM` 头的容器，驱动会先按芯片 ID 选 tag
（本板 `2355B001` 选 `3LAB`），选不中时就会报
`marlin_firmware_parse_image imginfo is NULL`。

## 运行期校验

```bash
# 主机端
adb shell ls -l /vendor/firmware

# 设备端
ls -l /vendor/firmware
dmesg | grep -iE 'wcnmodem|btwf|bt_configure|firmware'
```

## BD_ADDR 配置

蓝牙地址来自 `bt_configure_pskey.ini` 的 `device_addr`，由内核在 rfkill 上电时
随 PSKEY 下发给控制器。取值规则（按打印顺序，MSB 在前）：

- **必须单播**：最后一个字节的 bit0 为 0；
- **建议本地管理**：最后一个字节的 bit1 为 1，避免冒用 IEEE 分配的 OUI；
- 当前默认值 `02:00:00:00:00:02` 满足上述两条，仅用于单板 bring-up。

量产时不能所有单板共用同一地址。驱动 `tty-sdio/bt_init.c` 的地址优先级是：

1. `bdaddr=` 模块参数（形如 `bdaddr=02:00:00:00:00:02`）；
2. `CONFIG_SUNXI_ADDR_MGT` 下由 SoC chip id 派生的 `bt` 地址（本板未启用）；
3. ini 中的 `device_addr`（当前默认）。

因此量产可以在加载 `sprdbt_tty.ko` 时传入按单板唯一 ID 派生的地址，或在后续
改动中把单板唯一 ID 读取接到优先级 2。验证：

```bash
dmesg | grep -i 'BD address'
# 预期：BD address 02:00:00:00:00:02 from ...
dumpsys bluetooth_manager | head -5
```