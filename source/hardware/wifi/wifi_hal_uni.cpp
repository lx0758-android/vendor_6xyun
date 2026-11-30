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

// UNISOC UWE5622 WiFi legacy HAL。
//
// 分工边界（见 openspec 变更 orangepi-3b-wireless-bringup 的 design.md D5）：
//   * 扫描、关联、认证、wpa_supplicant 控制全部由框架经 nl80211/wificond 完成；
//   * 本 HAL 只回答“有哪些接口、支持哪些能力、有哪些合法信道、国家码”，
//     以及提供 legacy HAL 要求的初始化/清理/事件循环骨架；
//   * 其余入口保留 initHalFuncTableWithStubs() 的 NOT_SUPPORTED 实现，
//     不声明未实现的能力。

#include <hardware_legacy/wifi_hal.h>

#define LOG_TAG "wifi_hal_uni"

#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>

#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include <cutils/properties.h>

#include <android-base/logging.h>

namespace {

constexpr const char kInterfaceProperty[] = "wifi.interface";
constexpr const char kDefaultInterface[] = "wlan0";
constexpr int kDriverReadyTimeoutMs = 5000;
constexpr int kDriverReadyPollMs = 100;

// 2.4 GHz 信道频率（MHz）：CH1..CH13 以 5 MHz 步进，CH14 为 2484 MHz。
constexpr wifi_channel kChannels24Ghz[] = {
        2412, 2417, 2422, 2427, 2432, 2437, 2442, 2447,
        2452, 2457, 2462, 2467, 2472, 2484,
};
constexpr int kChannel24GhzCount = sizeof(kChannels24Ghz) / sizeof(kChannels24Ghz[0]);

// AIDL WifiBand / legacy HAL 的 band 位图：bit0 = 2.4 GHz。
constexpr int kBand24Ghz = 0x1;

struct UnisocInterface {
    explicit UnisocInterface(std::string iface_name) : name(std::move(iface_name)) {}
    std::string name;
};

struct UnisocHandle {
    std::mutex lock;
    std::condition_variable cv;
    bool cleanup_requested = false;
    bool loop_exited = false;
    std::vector<std::unique_ptr<UnisocInterface>> interfaces;
    std::vector<wifi_interface_handle> interface_handles;
};

UnisocHandle* AsHandle(wifi_handle handle) {
    return reinterpret_cast<UnisocHandle*>(handle);
}

UnisocInterface* AsInterface(wifi_interface_handle handle) {
    return reinterpret_cast<UnisocInterface*>(handle);
}

bool InterfaceExists(const std::string& name) {
    if (name.empty()) {
        return false;
    }
    return access(("/sys/class/net/" + name).c_str(), F_OK) == 0;
}

bool HasPhy80211(const std::string& name) {
    struct stat st {};
    return stat(("/sys/class/net/" + name + "/phy80211").c_str(), &st) == 0;
}

// 优先使用产品声明的 wifi.interface；若它当时还没注册，再按 phy80211 找第一个
// 真实无线接口。整个过程不依赖某个固定网卡名。
std::string FindWirelessInterface() {
    char value[PROPERTY_VALUE_MAX] = {};
    if (property_get(kInterfaceProperty, value, "") > 0 && InterfaceExists(value)) {
        return value;
    }

    DIR* dir = opendir("/sys/class/net");
    if (dir != nullptr) {
        while (dirent* entry = readdir(dir)) {
            if (entry->d_name[0] == '.') {
                continue;
            }
            std::string name(entry->d_name);
            if (HasPhy80211(name)) {
                closedir(dir);
                return name;
            }
        }
        closedir(dir);
    }

    if (value[0] != '\0') {
        return value;
    }
    return kDefaultInterface;
}

void CopyChannels(int max_channels, wifi_channel* channels, int* num_channels) {
    if (channels == nullptr || num_channels == nullptr) {
        return;
    }
    int count = max_channels < kChannel24GhzCount ? max_channels : kChannel24GhzCount;
    if (count > 0) {
        memcpy(channels, kChannels24Ghz, sizeof(wifi_channel) * count);
    }
    *num_channels = count > 0 ? count : 0;
}

wifi_error WifiInitialize(wifi_handle* handle) {
    if (handle == nullptr) {
        return WIFI_ERROR_INVALID_ARGS;
    }
    auto state = std::make_unique<UnisocHandle>();
    *handle = reinterpret_cast<wifi_handle>(state.release());
    return WIFI_SUCCESS;
}

wifi_error WifiWaitForDriverReady() {
    // 驱动模块在第一阶段随 vendor ramdisk 加载，HAL 启动时接口通常已存在；
    // 这里仍留出等待窗口，避免模块加载与 HAL 启动的竞态。
    for (int waited_ms = 0; waited_ms <= kDriverReadyTimeoutMs; waited_ms += kDriverReadyPollMs) {
        if (InterfaceExists(FindWirelessInterface())) {
            return WIFI_SUCCESS;
        }
        usleep(kDriverReadyPollMs * 1000);
    }
    LOG(ERROR) << "wireless interface did not appear within " << kDriverReadyTimeoutMs << " ms";
    return WIFI_ERROR_TIMED_OUT;
}

void WifiCleanup(wifi_handle handle, wifi_cleaned_up_handler handler) {
    UnisocHandle* state = AsHandle(handle);
    if (state == nullptr) {
        return;
    }

    bool loop_exited = false;
    {
        std::unique_lock<std::mutex> guard(state->lock);
        state->cleanup_requested = true;
        state->cv.notify_all();
        // 事件循环线程退出后才会回调，避免回调期间 loop 仍在运行。
        loop_exited = state->cv.wait_for(guard, std::chrono::seconds(3),
                                         [state] { return state->loop_exited; });
    }

    if (handler != nullptr) {
        handler(handle);
    }

    if (loop_exited) {
        delete state;
    } else {
        // 事件循环没有按预期退出（例如启动失败后未创建线程）。这里不释放
        // 内存，避免随后被唤醒的线程访问已释放对象；泄漏量以句柄为界。
        LOG(WARNING) << "event loop did not exit; leaking HAL handle to stay safe";
    }
}

void WifiEventLoop(wifi_handle handle) {
    UnisocHandle* state = AsHandle(handle);
    if (state == nullptr) {
        return;
    }
    std::unique_lock<std::mutex> guard(state->lock);
    state->cv.wait(guard, [state] { return state->cleanup_requested; });
    state->loop_exited = true;
    state->cv.notify_all();
}

void WifiGetErrorInfo(wifi_error err, const char** msg) {
    if (msg == nullptr) {
        return;
    }
    switch (err) {
        case WIFI_SUCCESS:
            *msg = "WIFI_SUCCESS";
            break;
        case WIFI_ERROR_UNKNOWN:
            *msg = "WIFI_ERROR_UNKNOWN";
            break;
        case WIFI_ERROR_UNINITIALIZED:
            *msg = "WIFI_ERROR_UNINITIALIZED";
            break;
        case WIFI_ERROR_NOT_SUPPORTED:
            *msg = "WIFI_ERROR_NOT_SUPPORTED";
            break;
        case WIFI_ERROR_NOT_AVAILABLE:
            *msg = "WIFI_ERROR_NOT_AVAILABLE";
            break;
        case WIFI_ERROR_INVALID_ARGS:
            *msg = "WIFI_ERROR_INVALID_ARGS";
            break;
        case WIFI_ERROR_INVALID_REQUEST_ID:
            *msg = "WIFI_ERROR_INVALID_REQUEST_ID";
            break;
        case WIFI_ERROR_TIMED_OUT:
            *msg = "WIFI_ERROR_TIMED_OUT";
            break;
        case WIFI_ERROR_TOO_MANY_REQUESTS:
            *msg = "WIFI_ERROR_TOO_MANY_REQUESTS";
            break;
        case WIFI_ERROR_OUT_OF_MEMORY:
            *msg = "WIFI_ERROR_OUT_OF_MEMORY";
            break;
        case WIFI_ERROR_BUSY:
            *msg = "WIFI_ERROR_BUSY";
            break;
        default:
            *msg = "WIFI_ERROR_UNRECOGNIZED";
            break;
    }
}

wifi_error WifiGetSupportedFeatureSet(wifi_interface_handle handle, feature_set* set) {
    if (handle == nullptr || set == nullptr) {
        return WIFI_ERROR_INVALID_ARGS;
    }
    // 只声明真实具备的 STA 基础能力：P2P/NAN/RTT/offload/gscan 均未实现，
    // 声明了会让框架走空转路径。
    *set = WIFI_FEATURE_INFRA;
    return WIFI_SUCCESS;
}

wifi_error WifiGetConcurrencyMatrix(wifi_interface_handle handle, int max_size, feature_set* set,
                                    int* size) {
    if (handle == nullptr || set == nullptr || size == nullptr) {
        return WIFI_ERROR_INVALID_ARGS;
    }
    if (max_size < 1) {
        return WIFI_ERROR_INVALID_ARGS;
    }
    set[0] = WIFI_FEATURE_INFRA;
    *size = 1;
    return WIFI_SUCCESS;
}

wifi_error WifiGetSupportedChannels(wifi_handle handle, int* num_channels,
                                    wifi_channel* channels) {
    if (handle == nullptr || num_channels == nullptr || channels == nullptr) {
        return WIFI_ERROR_INVALID_ARGS;
    }
    CopyChannels(kChannel24GhzCount, channels, num_channels);
    return WIFI_SUCCESS;
}

wifi_error WifiGetIfaces(wifi_handle handle, int* num_ifaces, wifi_interface_handle** ifaces) {
    if (handle == nullptr || num_ifaces == nullptr || ifaces == nullptr) {
        return WIFI_ERROR_INVALID_ARGS;
    }
    UnisocHandle* state = AsHandle(handle);
    std::string name = FindWirelessInterface();
    if (name.empty() || !InterfaceExists(name)) {
        return WIFI_ERROR_NOT_AVAILABLE;
    }

    std::lock_guard<std::mutex> guard(state->lock);
    state->interface_handles.clear();
    state->interfaces.clear();
    state->interfaces.push_back(std::make_unique<UnisocInterface>(name));
    state->interface_handles.push_back(
            reinterpret_cast<wifi_interface_handle>(state->interfaces.back().get()));

    *num_ifaces = static_cast<int>(state->interface_handles.size());
    *ifaces = state->interface_handles.data();
    return WIFI_SUCCESS;
}

wifi_error WifiGetIfaceName(wifi_interface_handle iface, char* name, size_t size) {
    UnisocInterface* info = AsInterface(iface);
    if (info == nullptr || name == nullptr || size == 0) {
        return WIFI_ERROR_INVALID_ARGS;
    }
    if (snprintf(name, size, "%s", info->name.c_str()) < 0) {
        return WIFI_ERROR_UNKNOWN;
    }
    return WIFI_SUCCESS;
}

wifi_error WifiGetValidChannels(wifi_interface_handle iface, int band, int max_channels,
                                wifi_channel* channels, int* num_channels) {
    if (iface == nullptr || channels == nullptr || num_channels == nullptr) {
        return WIFI_ERROR_INVALID_ARGS;
    }
    if ((band & kBand24Ghz) == 0) {
        *num_channels = 0;
        return WIFI_ERROR_NOT_SUPPORTED;
    }
    CopyChannels(max_channels, channels, num_channels);
    return WIFI_SUCCESS;
}

wifi_error WifiSetCountryCode(wifi_interface_handle iface, const char* code) {
    if (iface == nullptr || code == nullptr || strlen(code) != 2) {
        return WIFI_ERROR_INVALID_ARGS;
    }
    // 驱动侧由 nl80211 的 regulatory hint 处理；这里只记录框架下发的国家码。
    LOG(INFO) << "country code " << code;
    return WIFI_SUCCESS;
}

}  // namespace

// 由 libwifi-hal 通过 dlsym(RTLD_DEFAULT) / 直接链接调用。
// 函数表进入本函数前已由 initHalFuncTableWithStubs() 填满 stub，这里只覆盖
// 真实实现的入口。
extern "C" wifi_error init_wifi_vendor_hal_func_table(wifi_hal_fn* hal_fn) {
    if (hal_fn == nullptr) {
        return WIFI_ERROR_INVALID_ARGS;
    }

    hal_fn->wifi_initialize = WifiInitialize;
    hal_fn->wifi_wait_for_driver_ready = WifiWaitForDriverReady;
    hal_fn->wifi_cleanup = WifiCleanup;
    hal_fn->wifi_event_loop = WifiEventLoop;
    hal_fn->wifi_get_error_info = WifiGetErrorInfo;
    hal_fn->wifi_get_supported_feature_set = WifiGetSupportedFeatureSet;
    hal_fn->wifi_get_concurrency_matrix = WifiGetConcurrencyMatrix;
    hal_fn->wifi_get_supported_channels = WifiGetSupportedChannels;
    hal_fn->wifi_get_ifaces = WifiGetIfaces;
    hal_fn->wifi_get_iface_name = WifiGetIfaceName;
    hal_fn->wifi_get_valid_channels = WifiGetValidChannels;
    hal_fn->wifi_set_country_code = WifiSetCountryCode;

    return WIFI_SUCCESS;
}