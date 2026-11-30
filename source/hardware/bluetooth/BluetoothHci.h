/*
 * Copyright (C) 2026 The Android Open Source Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#pragma once

#include <hal/ffi.h>

#include <chrono>
#include <cstdint>
#include <future>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "async_fd_watcher.h"
#include "h4_protocol.h"

namespace aidl::android::hardware::bluetooth::impl {

// UWE5622 组合芯片的蓝牙 HCI HAL。
//
// 与 AOSP 默认 HAL 的差别（见 openspec 变更 orangepi-3b-wireless-bringup
// 的 design.md D2/D3）：
//   * 不使用内核 HCI 设备 / mgmt（NetBluetoothMgmt）：内核驱动不注册 hci0；
//   * 芯片的 PSKEY/RF/核心使能由内核在 rfkill 上电路径完成，用户态只负责
//     解除/恢复 rfkill 软阻塞并直接读写 /dev/ttyBT0 的 H4 帧；
//   * initialize() 先解除阻塞（该 write 会同步等待内核完成固件下载与厂商
//     初始化），再打开 tty，最后做一次 HCI Reset 确认链路可用。
class BluetoothHci : public hal::IBluetoothHci {
  public:
    explicit BluetoothHci(const std::string& dev_path = "/dev/ttyBT0");

    void initialize(const std::shared_ptr<hal::IBluetoothHciCallbacks>& cb) override;

    void sendHciCommand(const std::vector<uint8_t>& packet) override;

    void sendAclData(const std::vector<uint8_t>& packet) override;

    void sendScoData(const std::vector<uint8_t>& packet) override;

    void sendIsoData(const std::vector<uint8_t>& packet) override;

    void close() override;

    void clientDied() override;

  private:
    int getFdFromDevPath();
    void send(::android::hardware::bluetooth::hci::PacketType type,
              const std::vector<uint8_t>& packet);

    // 射频开关管理：解除/恢复 /dev/rfkill 中蓝牙开关的软阻塞。
    bool rfkillPowerOn();
    void rfkillPowerOff();

    // 发 HCI Reset 并等待 Command Complete，用于确认 tty 链路可用。
    bool reset();

    // UWE5622 固件对不支持的 vendor 命令（例如 0xFD57 LE_ADV_FILTER）会先回
    // Command Complete，再补发一条同一 opcode 的 Command Status。协议栈在
    // Complete 时已经把命令从队列移除，随后这条多余的 Status 会触发 GD 的
    // "without a waiting command" abort。这里丢弃紧跟在 vendor Complete 后面
    // 的重复 Status。
    bool filterDuplicateVendorStatus(const std::vector<uint8_t>& event);

    // UWE5622 对 Remote Name Request(0x0419) 也可能补发多余/迟到的
    // Command Status。GD 在 rnr_multiple_name_request 打开时按地址查找在途
    // 请求，收到无人等待的 Status 会直接断言
    // requests_.contains(address) 并 abort。Status 事件不携带地址，因此这里
    // 按 opcode 维护在途计数：发送 0x0419 加一，0x041A 取消减一，收到
    // 0x0419 的 Status 时计数为 0 就丢弃。
    bool filterUnexpectedRnrStatus(const std::vector<uint8_t>& event);

    void trackRnrCommand(const std::vector<uint8_t>& packet);

    std::shared_ptr<hal::IBluetoothHciCallbacks> callback() const;

    int mFd{-1};
    int mRfkillFd{-1};
    std::vector<uint32_t> mRfkillIdx;

    mutable std::mutex mStateMutex;
    std::shared_ptr<hal::IBluetoothHciCallbacks> mCb;

    // filterDuplicateVendorStatus() 的状态；事件回调与初始化在同一线程，
    // 但仍放在互斥量里，避免以后改成多线程时出现数据竞争。
    std::mutex mEventFilterMutex;
    uint16_t mLastVendorCompleteOpcode{0};
    std::chrono::steady_clock::time_point mLastVendorCompleteTime;
    int mPendingRnrStatus{0};

    std::shared_ptr<::android::hardware::bluetooth::hci::H4Protocol> mH4;

    std::string mDevPath;

    ::android::hardware::bluetooth::async::AsyncFdWatcher mFdWatcher;

    enum class HalState {
        READY,
        INITIALIZING,
        ONE_CLIENT,
        CLOSING,
    } mState{HalState::READY};
};

}  // namespace aidl::android::hardware::bluetooth::impl