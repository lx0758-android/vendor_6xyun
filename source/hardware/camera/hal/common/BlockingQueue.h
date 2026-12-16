/*
 * Copyright (C) 2023 The Android Open Source Project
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

#include <condition_variable>
#include <deque>
#include <mutex>
#include <optional>

namespace sixyun {
namespace camera {

// 简易线程安全队列。cancel() 之后 get() 立即返回 nullopt，用于关闭采集线程。
template <class T>
struct BlockingQueue {
    BlockingQueue() = default;

    bool put(T *x) {
        std::lock_guard<std::mutex> lock(mMutex);
        if (mCancelled) {
            return false;
        }
        mQueue.push_back(std::move(*x));
        mAvailable.notify_one();
        return true;
    }

    std::optional<T> get() {
        std::unique_lock<std::mutex> lock(mMutex);
        while (true) {
            if (!mQueue.empty()) {
                T x = std::move(mQueue.front());
                mQueue.pop_front();
                return x;
            }
            if (mCancelled) {
                return std::nullopt;
            }
            mAvailable.wait(lock);
        }
    }

    // 非阻塞取一个元素；队列为空或已取消时返回 nullopt。
    std::optional<T> tryGet() {
        std::lock_guard<std::mutex> lock(mMutex);
        if (mQueue.empty()) {
            return std::nullopt;
        }
        T x = std::move(mQueue.front());
        mQueue.pop_front();
        return x;
    }

    void cancel() {
        std::lock_guard<std::mutex> lock(mMutex);
        mCancelled = true;
        mAvailable.notify_one();
    }

    BlockingQueue(const BlockingQueue &) = delete;
    BlockingQueue(BlockingQueue &&) = delete;
    BlockingQueue &operator=(const BlockingQueue &) = delete;
    BlockingQueue &operator=(BlockingQueue &&) = delete;

private:
    std::mutex mMutex;
    std::condition_variable mAvailable;
    std::deque<T> mQueue;
    bool mCancelled = false;
};

}  // namespace camera
}  // namespace sixyun
