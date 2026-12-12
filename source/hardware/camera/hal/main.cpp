/*
 * Copyright (C) 2026 The 6xyun Project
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

#define LOG_TAG "6xyun-camera-main"

#include <android/binder_manager.h>
#include <android/binder_process.h>
#include <log/log.h>

#include <string>

#include "provider/CameraProvider.h"

int main() {
    ABinderProcess_setThreadPoolMaxThreadCount(8);
    ABinderProcess_startThreadPool();

    auto provider = ndk::SharedRefBase::make<sixyun::camera::CameraProvider>();
    const std::string instance =
            std::string(sixyun::camera::CameraProvider::descriptor) + "/internal/0";

    const binder_exception_t status =
            AServiceManager_addService(provider->asBinder().get(), instance.c_str());
    if (status != EX_NONE) {
        ALOGE("Failed to register '%s': %d", instance.c_str(), status);
        return 1;
    }

    ALOGI("Camera provider registered as '%s'", instance.c_str());
    ABinderProcess_joinThreadPool();
    return 0;
}
