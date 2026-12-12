/*
 * Copyright (C) 2014-2017 Intel Corporation
 * Copyright (c) 2017, Fuzhou Rockchip Electronics Co., Ltd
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
#define LOG_TAG "Metadata2Str"

#include <string>
#include "Metadata2Str.h"

namespace XCam {
const char *metaId2String(const metadata_value_t array[], int size, int value)
{
    for (int i = 0; i < size; i++) {
        if (array[i].value == value)
            return array[i].name;
    }

    /* 注意：调用方只把返回值当临时字符串使用，这里用 thread_local 缓冲，
     * 避免返回已销毁的栈对象（旧 clang 只警告，新 clang 视为错误）。 */
    static thread_local std::string out;
    out = "id not found " + std::to_string(value);
    return out.c_str();
}
}

