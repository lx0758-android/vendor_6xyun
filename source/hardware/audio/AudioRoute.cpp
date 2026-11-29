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

// 板载音频路由初始化
//
// 用于在音频模块加载完成后设置一次板级混音器路由。路由内容全部来自产品
// 配置文件，本程序不包含任何板卡专属的控件名或取值；这样换板卡/换编解码器
// 时只需要改配置，不需要重新编译。
//
// 典型用途：某些编解码器的输出在“扬声器/耳机”之间由混音器互斥选择，而硬件
// 没有插入检测，只能靠配置指定默认通路。

#define LOG_TAG "audio_route"

#include <cerrno>
#include <cstdlib>
#include <cstring>

#include <string>
#include <vector>

#include <unistd.h>

#include <android-base/file.h>
#include <android-base/logging.h>
#include <android-base/strings.h>

extern "C" {
#include <tinyalsa/asoundlib.h>
}

namespace {

// 配置文件每行格式为 key=value；key 为 "card" 时表示声卡编号，
// 其余 key 一律视为混音器控件名。以 '#' 开头的行视为注释。
struct RouteEntry {
    std::string control;
    std::string value;
};

struct RouteConfig {
    int card = 0;
    std::vector<RouteEntry> entries;
};

bool ParseCardIndex(const std::string& text, int* card) {
    char* end = nullptr;
    errno = 0;
    const long parsed = strtol(text.c_str(), &end, 10);
    if (errno != 0 || end == text.c_str() || *end != '\0' || parsed < 0 || parsed > 1024) {
        return false;
    }
    *card = static_cast<int>(parsed);
    return true;
}

bool ParseConfig(const std::string& path, RouteConfig* config) {
    std::string content;
    if (!android::base::ReadFileToString(path, &content)) {
        PLOG(ERROR) << "failed to read route config " << path;
        return false;
    }

    for (const auto& rawLine : android::base::Split(content, "\n")) {
        const std::string line = android::base::Trim(rawLine);
        if (line.empty() || line[0] == '#') {
            continue;
        }
        const size_t separator = line.find('=');
        if (separator == std::string::npos) {
            LOG(WARNING) << "ignoring malformed route line: " << line;
            continue;
        }
        const std::string key = android::base::Trim(line.substr(0, separator));
        const std::string value = android::base::Trim(line.substr(separator + 1));
        if (key.empty() || value.empty()) {
            LOG(WARNING) << "ignoring route line with empty key or value: " << line;
            continue;
        }
        if (key == "card") {
            if (!ParseCardIndex(value, &config->card)) {
                LOG(ERROR) << "invalid card index: " << value;
                return false;
            }
            continue;
        }
        config->entries.push_back(RouteEntry{key, value});
    }
    return true;
}

// 声卡节点可能在服务启动时尚未创建，按固定间隔重试打开混音器。
struct mixer* OpenMixerWithRetry(int card, int attempts) {
    for (int attempt = 0; attempt < attempts; ++attempt) {
        struct mixer* mixer = mixer_open(card);
        if (mixer != nullptr) {
            return mixer;
        }
        usleep(250 * 1000);
    }
    return nullptr;
}

bool ApplyEntry(struct mixer* mixer, const RouteEntry& entry) {
    struct mixer_ctl* control = mixer_get_ctl_by_name(mixer, entry.control.c_str());
    if (control == nullptr) {
        LOG(ERROR) << "mixer control not found: " << entry.control;
        return false;
    }

    if (mixer_ctl_get_type(control) == MIXER_CTL_TYPE_ENUM) {
        if (int ret = mixer_ctl_set_enum_by_string(control, entry.value.c_str()); ret != 0) {
            LOG(ERROR) << "failed to set enum control " << entry.control << " to " << entry.value
                       << ": " << ret;
            return false;
        }
    } else {
        // 整数、布尔与字节控件按空格切分，逐项设置，天然支持多值控件。
        const std::vector<std::string> values = android::base::Split(entry.value, " ");
        for (size_t index = 0; index < values.size(); ++index) {
            if (values[index].empty()) {
                continue;
            }
            char* end = nullptr;
            const long parsed = strtol(values[index].c_str(), &end, 0);
            if (end == values[index].c_str() || *end != '\0') {
                LOG(ERROR) << "invalid integer value \"" << values[index] << "\" for control "
                           << entry.control;
                return false;
            }
            if (int ret = mixer_ctl_set_value(control, static_cast<unsigned int>(index),
                                             static_cast<int>(parsed));
                ret != 0) {
                LOG(ERROR) << "failed to set control " << entry.control << " value[" << index
                           << "] to " << parsed << ": " << ret;
                return false;
            }
        }
    }
    LOG(INFO) << "applied mixer route: " << entry.control << "=" << entry.value;
    return true;
}

}  // namespace

int main(int argc, char** argv) {
    // 使用 libbase 的默认 logger（logd），使日志能从 logcat 查看；
    // oneshot 服务的 stdio 会被 init 丢弃，不能只依赖 stderr。
    android::base::InitLogging(argv);

    if (argc != 2) {
        LOG(ERROR) << "usage: " << argv[0] << " <route-config>";
        return 1;
    }

    RouteConfig config;
    if (!ParseConfig(argv[1], &config)) {
        return 1;
    }
    if (config.entries.empty()) {
        LOG(INFO) << "no mixer route entries in " << argv[1];
        return 0;
    }

    // 约 10 秒重试窗口：正常开机时模块已加载，留出足够余量给较慢的探测。
    struct mixer* mixer = OpenMixerWithRetry(config.card, 40);
    if (mixer == nullptr) {
        LOG(ERROR) << "failed to open mixer for card " << config.card
                   << ", audio route is left untouched";
        return 1;
    }

    bool success = true;
    for (const auto& entry : config.entries) {
        if (!ApplyEntry(mixer, entry)) {
            success = false;
        }
    }
    mixer_close(mixer);
    return success ? 0 : 1;
}