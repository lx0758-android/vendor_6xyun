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

#define LOG_TAG "android.hardware.bluetooth.service.6xyun"

#include "BluetoothHci.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/rfkill.h>
#include <string.h>
#include <sys/uio.h>
#include <termios.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <future>

#include <cutils/properties.h>
#include <log/log.h>

namespace {

// 单个 rfkill 开关的当前状态。
struct RfkillSwitch {
    uint32_t idx;
    bool soft_blocked;
    bool hard_blocked;
};

int SetTerminalRaw(int fd) {
    termios terminal_settings;
    int rval = tcgetattr(fd, &terminal_settings);
    if (rval < 0) {
        return rval;
    }
    cfmakeraw(&terminal_settings);
    return tcsetattr(fd, TCSANOW, &terminal_settings);
}

// O_NONBLOCK 读空当前队列；遇到 EAGAIN 表示已读到底。
std::vector<RfkillSwitch> ReadRfkillSwitches(int fd) {
    std::vector<RfkillSwitch> switches;
    struct rfkill_event event {};
    ssize_t count;

    while ((count = read(fd, &event, sizeof(event))) == static_cast<ssize_t>(sizeof(event))) {
        if (event.type != RFKILL_TYPE_BLUETOOTH) {
            continue;
        }
        auto it = std::find_if(switches.begin(), switches.end(),
                               [&event](const RfkillSwitch& s) { return s.idx == event.idx; });
        RfkillSwitch state{event.idx, event.soft != 0, event.hard != 0};
        if (it == switches.end()) {
            switches.push_back(state);
        } else {
            *it = state;
        }
    }
    if (count < 0 && errno != EAGAIN && errno != EWOULDBLOCK) {
        ALOGE("read /dev/rfkill failed: %s", strerror(errno));
    }
    return switches;
}

bool WriteRfkillSoftBlock(int fd, uint32_t idx, bool block) {
    struct rfkill_event event {};
    event.idx = idx;
    event.type = RFKILL_TYPE_BLUETOOTH;
    event.op = RFKILL_OP_CHANGE;
    event.soft = block ? 1 : 0;

    ssize_t count;
    do {
        count = write(fd, &event, sizeof(event));
    } while (count < 0 && errno == EINTR);

    if (count != static_cast<ssize_t>(sizeof(event))) {
        ALOGE("write /dev/rfkill idx=%u block=%d failed: %s", idx, block, strerror(errno));
        return false;
    }
    return true;
}

// 重新打开一次 /dev/rfkill 读取各开关的当前状态。内核在 set_block 失败时会把
// 状态回滚成原来的阻塞状态，所以这里能看到厂商初始化是否成功。
std::vector<RfkillSwitch> SnapshotRfkillState() {
    int fd = open("/dev/rfkill", O_RDONLY | O_CLOEXEC | O_NONBLOCK);
    if (fd < 0) {
        ALOGE("cannot reopen /dev/rfkill: %s", strerror(errno));
        return {};
    }
    auto switches = ReadRfkillSwitches(fd);
    ::close(fd);
    return switches;
}

}  // namespace

using namespace ::android::hardware::bluetooth::hci;
using namespace ::android::hardware::bluetooth::async;
using aidl::android::hardware::bluetooth::hal::Status;

namespace aidl::android::hardware::bluetooth::impl {

BluetoothHci::BluetoothHci(const std::string& dev_path) {
    char property_bytes[PROPERTY_VALUE_MAX] = {};
    property_get("vendor.ser.bt-uart", property_bytes, dev_path.c_str());
    mDevPath = std::string(property_bytes);
}

std::shared_ptr<hal::IBluetoothHciCallbacks> BluetoothHci::callback() const {
    std::lock_guard<std::mutex> guard(mStateMutex);
    return mCb;
}

int BluetoothHci::getFdFromDevPath() {
    int fd = open(mDevPath.c_str(), O_RDWR | O_CLOEXEC | O_NOCTTY);
    if (fd < 0) {
        ALOGE("Could not open %s: %s", mDevPath.c_str(), strerror(errno));
        return fd;
    }
    if (SetTerminalRaw(fd) < 0) {
        ALOGW("Could not make %s a raw terminal: %s", mDevPath.c_str(), strerror(errno));
    }
    return fd;
}

bool BluetoothHci::rfkillPowerOn() {
    int fd = open("/dev/rfkill", O_RDWR | O_CLOEXEC | O_NONBLOCK);
    if (fd < 0) {
        ALOGE("cannot open /dev/rfkill: %s", strerror(errno));
        return false;
    }

    auto switches = ReadRfkillSwitches(fd);
    if (switches.empty()) {
        ALOGE("no bluetooth rfkill switch found; is sprdbt_tty loaded?");
        ::close(fd);
        return false;
    }

    mRfkillIdx.clear();
    mRfkillFd = fd;
    for (const auto& sw : switches) {
        if (sw.hard_blocked) {
            ALOGE("bluetooth rfkill idx=%u is hard blocked", sw.idx);
            rfkillPowerOff();
            return false;
        }
        mRfkillIdx.push_back(sw.idx);
        if (sw.soft_blocked && !WriteRfkillSoftBlock(fd, sw.idx, false)) {
            rfkillPowerOff();
            return false;
        }
        ALOGI("bluetooth rfkill idx=%u unblocked (was soft_blocked=%d)", sw.idx, sw.soft_blocked);
    }

    // 内核的 rfkill set_block 在失败时会把软阻塞回滚，因此用一次快照确认
    // start_marlin + PSKEY/RF/ENABLE 是否成功。write() 本身只报告参数错误。
    auto after = SnapshotRfkillState();
    for (uint32_t idx : mRfkillIdx) {
        auto it = std::find_if(after.begin(), after.end(),
                               [idx](const RfkillSwitch& s) { return s.idx == idx; });
        if (it != after.end() && it->soft_blocked) {
            ALOGE("bluetooth rfkill idx=%u is still soft blocked after unblock; "
                  "check kernel logs for vendor init failure",
                  idx);
            rfkillPowerOff();
            return false;
        }
    }

    ALOGI("bluetooth rfkill powered on");
    return true;
}

void BluetoothHci::rfkillPowerOff() {
    for (uint32_t idx : mRfkillIdx) {
        if (mRfkillFd >= 0) {
            WriteRfkillSoftBlock(mRfkillFd, idx, true);
        }
    }
    mRfkillIdx.clear();
    if (mRfkillFd >= 0) {
        ::close(mRfkillFd);
        mRfkillFd = -1;
    }
}

bool BluetoothHci::filterDuplicateVendorStatus(const std::vector<uint8_t>& event) {
    constexpr uint16_t kVendorOpcodeMask = 0xfc00;
    constexpr auto kDedupWindow = std::chrono::milliseconds(100);

    if (event.empty()) return false;

    std::lock_guard<std::mutex> guard(mEventFilterMutex);
    auto now = std::chrono::steady_clock::now();

    // Command Complete: [0]=0x0e, [1]=len, [2]=num_cmds, [3..4]=opcode。
    if (event[0] == 0x0e && event.size() >= 5) {
        uint16_t opcode = static_cast<uint16_t>(event[3] | (event[4] << 8));
        if ((opcode & kVendorOpcodeMask) == kVendorOpcodeMask) {
            mLastVendorCompleteOpcode = opcode;
            mLastVendorCompleteTime = now;
        }
        return false;
    }

    // Command Status: [0]=0x0f, [1]=len, [2]=status, [3]=num_cmds, [4..5]=opcode。
    if (event[0] == 0x0f && event.size() >= 6) {
        uint16_t opcode = static_cast<uint16_t>(event[4] | (event[5] << 8));
        if (opcode == mLastVendorCompleteOpcode &&
            now - mLastVendorCompleteTime < kDedupWindow) {
            ALOGW("dropping duplicate Command Status for vendor opcode 0x%04x", opcode);
            mLastVendorCompleteOpcode = 0;
            return true;
        }
    }

    return false;
}

void BluetoothHci::trackRnrCommand(const std::vector<uint8_t>& packet) {
    constexpr uint16_t kRnrOpcode = 0x0419;
    constexpr uint16_t kRnrCancelOpcode = 0x041a;

    if (packet.size() < 2) return;
    uint16_t opcode = static_cast<uint16_t>(packet[0] | (packet[1] << 8));
    if (opcode != kRnrOpcode && opcode != kRnrCancelOpcode) return;

    std::lock_guard<std::mutex> guard(mEventFilterMutex);
    if (opcode == kRnrOpcode) {
        ++mPendingRnrStatus;
    } else if (mPendingRnrStatus > 0) {
        --mPendingRnrStatus;
    }
}

bool BluetoothHci::filterUnexpectedRnrStatus(const std::vector<uint8_t>& event) {
    constexpr uint16_t kRnrOpcode = 0x0419;

    // 个别固件用 Command Complete 直接结束 Remote Name Request（失败路径），
    // 这种情况下也要把在途计数销掉，避免后续重复 Status 被误转交。
    if (event.size() >= 5 && event[0] == 0x0e) {
        uint16_t opcode = static_cast<uint16_t>(event[3] | (event[4] << 8));
        if (opcode == kRnrOpcode) {
            std::lock_guard<std::mutex> guard(mEventFilterMutex);
            if (mPendingRnrStatus > 0) --mPendingRnrStatus;
        }
        return false;
    }

    // Command Status: [0]=0x0f, [1]=len, [2]=status, [3]=num_cmds,
    // [4..5]=opcode。事件本身不带 BD_ADDR，只能按 opcode 计数。
    if (event.size() < 6 || event[0] != 0x0f) return false;
    uint16_t opcode = static_cast<uint16_t>(event[4] | (event[5] << 8));
    if (opcode != kRnrOpcode) return false;

    std::lock_guard<std::mutex> guard(mEventFilterMutex);
    if (mPendingRnrStatus <= 0) {
        ALOGW("dropping unexpected Command Status for Remote Name Request (0x0419)");
        return true;
    }
    --mPendingRnrStatus;
    return false;
}

bool BluetoothHci::reset() {
    std::vector<uint8_t> reset_cmd = {0x03, 0x0c, 0x00};

    auto reset_promise = std::make_shared<std::promise<void>>();
    auto reset_future = reset_promise->get_future();
    auto reset_answered = std::make_shared<std::atomic<bool>>(false);

    auto h4 = std::make_shared<H4Protocol>(
            mFd,
            [](const std::vector<uint8_t>& raw) {
                ALOGI("discarding %zu bytes of command during reset", raw.size());
            },
            [](const std::vector<uint8_t>& raw) {
                ALOGI("discarding %zu bytes of acl during reset", raw.size());
            },
            [](const std::vector<uint8_t>& raw) {
                ALOGI("discarding %zu bytes of sco during reset", raw.size());
            },
            [reset_promise, reset_answered](const std::vector<uint8_t>& raw_event) {
                static const std::vector<uint8_t> expected = {0x0e, 0x04, 0x01, 0x03, 0x0c, 0x00};
                bool valid = raw_event.size() == expected.size() && raw_event[0] == expected[0] &&
                             raw_event[1] == expected[1] && raw_event[3] == expected[3] &&
                             raw_event[4] == expected[4] && raw_event[5] == expected[5];
                if (valid && !reset_answered->exchange(true)) {
                    reset_promise->set_value();
                } else if (!valid) {
                    ALOGI("discarding %zu bytes of event during reset", raw_event.size());
                }
            },
            [](const std::vector<uint8_t>& raw) {
                ALOGI("discarding %zu bytes of iso during reset", raw.size());
            },
            []() { ALOGE("tty disconnected while waiting for HCI Reset"); });

    mFdWatcher.WatchFdForNonBlockingReads(mFd, [h4](int) { h4->OnDataReady(); });

    h4->Send(PacketType::COMMAND, reset_cmd);
    auto status = reset_future.wait_for(std::chrono::seconds(2));
    mFdWatcher.StopWatchingFileDescriptors();

    if (status != std::future_status::ready) {
        ALOGE("HCI Reset response not received within 2s");
        return false;
    }
    ALOGI("HCI Reset successful");
    return true;
}

void BluetoothHci::initialize(const std::shared_ptr<hal::IBluetoothHciCallbacks>& cb) {
    ALOGI("%s", __func__);

    if (cb == nullptr) {
        ALOGE("cb == nullptr, cannot report initialization result");
        return;
    }

    {
        std::lock_guard<std::mutex> guard(mStateMutex);
        if (mState != HalState::READY) {
            ALOGE("initialize in unexpected state %d", static_cast<int>(mState));
            cb->initializationComplete(Status::ALREADY_INITIALIZED);
            return;
        }
        mState = HalState::INITIALIZING;
        mCb = cb;
    }

    if (!rfkillPowerOn()) {
        std::lock_guard<std::mutex> guard(mStateMutex);
        mState = HalState::READY;
        mCb = nullptr;
        cb->initializationComplete(Status::HARDWARE_INITIALIZATION_ERROR);
        return;
    }

    mFd = getFdFromDevPath();
    if (mFd < 0) {
        rfkillPowerOff();
        std::lock_guard<std::mutex> guard(mStateMutex);
        mState = HalState::READY;
        mCb = nullptr;
        cb->initializationComplete(Status::UNABLE_TO_OPEN_INTERFACE);
        return;
    }

    if (!reset()) {
        ::close(mFd);
        mFd = -1;
        rfkillPowerOff();
        std::lock_guard<std::mutex> guard(mStateMutex);
        mState = HalState::READY;
        mCb = nullptr;
        cb->initializationComplete(Status::HARDWARE_INITIALIZATION_ERROR);
        return;
    }

    auto h4 = std::make_shared<H4Protocol>(
            mFd,
            [](const std::vector<uint8_t>& /* raw_command */) {
                LOG_ALWAYS_FATAL("Unexpected command from controller");
            },
            [this](const std::vector<uint8_t>& raw_acl) {
                if (auto cb = callback()) cb->aclDataReceived(raw_acl);
            },
            [this](const std::vector<uint8_t>& raw_sco) {
                if (auto cb = callback()) cb->scoDataReceived(raw_sco);
            },
            [this](const std::vector<uint8_t>& raw_event) {
                if (filterDuplicateVendorStatus(raw_event)) return;
                if (filterUnexpectedRnrStatus(raw_event)) return;
                if (auto cb = callback()) cb->hciEventReceived(raw_event);
            },
            [this](const std::vector<uint8_t>& raw_iso) {
                if (auto cb = callback()) cb->isoDataReceived(raw_iso);
            },
            [this]() {
                ALOGI("tty disconnected");
                mFdWatcher.StopWatchingFileDescriptors();
            });

    {
        std::lock_guard<std::mutex> guard(mStateMutex);
        mH4 = h4;
    }
    mFdWatcher.WatchFdForNonBlockingReads(mFd, [h4](int) { h4->OnDataReady(); });

    {
        std::lock_guard<std::mutex> guard(mStateMutex);
        mState = HalState::ONE_CLIENT;
    }
    ALOGI("initialization complete");
    cb->initializationComplete(Status::SUCCESS);
}

void BluetoothHci::close() {
    ALOGI("%s", __func__);
    {
        std::lock_guard<std::mutex> guard(mStateMutex);
        if (mState != HalState::ONE_CLIENT) {
            ALOGW("close in state %d, nothing to do", static_cast<int>(mState));
            return;
        }
        mState = HalState::CLOSING;
    }

    mFdWatcher.StopWatchingFileDescriptors();

    if (mFd >= 0) {
        ::close(mFd);
        mFd = -1;
    }

    rfkillPowerOff();

    std::lock_guard<std::mutex> guard(mStateMutex);
    mH4 = nullptr;
    mCb = nullptr;
    mState = HalState::READY;
}

void BluetoothHci::clientDied() {
    ALOGI("%s", __func__);
    close();
}

void BluetoothHci::sendHciCommand(const std::vector<uint8_t>& packet) {
    trackRnrCommand(packet);
    send(PacketType::COMMAND, packet);
}

void BluetoothHci::sendAclData(const std::vector<uint8_t>& packet) {
    send(PacketType::ACL_DATA, packet);
}

void BluetoothHci::sendScoData(const std::vector<uint8_t>& packet) {
    send(PacketType::SCO_DATA, packet);
}

void BluetoothHci::sendIsoData(const std::vector<uint8_t>& packet) {
    send(PacketType::ISO_DATA, packet);
}

void BluetoothHci::send(PacketType type, const std::vector<uint8_t>& v) {
    if (v.empty()) {
        ALOGE("empty packet, dropping");
        return;
    }

    std::shared_ptr<H4Protocol> h4;
    {
        std::lock_guard<std::mutex> guard(mStateMutex);
        h4 = mH4;
    }
    if (h4 == nullptr) {
        ALOGE("send in illegal state, dropping packet");
        return;
    }
    h4->Send(type, v);
}

}  // namespace aidl::android::hardware::bluetooth::impl