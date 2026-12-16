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

#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#include <aidl/android/hardware/camera/common/Status.h>
#include <aidl/android/hardware/camera/device/BnCameraDeviceSession.h>
#include <aidl/android/hardware/camera/device/BufferCache.h>
#include <aidl/android/hardware/camera/device/CameraMetadata.h>
#include <aidl/android/hardware/camera/device/CaptureRequest.h>
#include <aidl/android/hardware/camera/device/HalStream.h>
#include <aidl/android/hardware/camera/device/ICameraDeviceCallback.h>
#include <aidl/android/hardware/camera/device/Stream.h>
#include <aidl/android/hardware/camera/device/StreamBuffer.h>
#include <aidl/android/hardware/camera/device/StreamConfiguration.h>
#include <aidl/android/hardware/common/fmq/MQDescriptor.h>
#include <aidl/android/hardware/common/fmq/SynchronizedReadWrite.h>

#include "common/BlockingQueue.h"
#include "device/CameraDevice.h"
#include "device/StreamBufferCache.h"
#include "hw/RkispCamera.h"

namespace sixyun {
namespace camera {

using ::aidl::android::hardware::camera::common::Status;
using ::aidl::android::hardware::camera::device::BnCameraDeviceSession;
using ::aidl::android::hardware::camera::device::BufferCache;
using ::aidl::android::hardware::camera::device::CameraMetadata;
using ::aidl::android::hardware::camera::device::CameraOfflineSessionInfo;
using ::aidl::android::hardware::camera::device::CaptureRequest;
using ::aidl::android::hardware::camera::device::CaptureResult;
using ::aidl::android::hardware::camera::device::HalStream;
using ::aidl::android::hardware::camera::device::ICameraDeviceCallback;
using ::aidl::android::hardware::camera::device::ICameraOfflineSession;
using ::aidl::android::hardware::camera::device::RequestTemplate;
using ::aidl::android::hardware::camera::device::StreamBuffer;
using ::aidl::android::hardware::camera::device::StreamConfiguration;
using ::aidl::android::hardware::common::fmq::MQDescriptor;
using ::aidl::android::hardware::common::fmq::SynchronizedReadWrite;

class CameraDeviceSession : public BnCameraDeviceSession {
  public:
    CameraDeviceSession(std::shared_ptr<CameraDevice> device,
                        std::shared_ptr<ICameraDeviceCallback> callback);
    ~CameraDeviceSession() override;

    ndk::ScopedAStatus close() override;
    ndk::ScopedAStatus configureStreams(const StreamConfiguration &cfg,
                                        std::vector<HalStream> *halStreams) override;
    ndk::ScopedAStatus constructDefaultRequestSettings(RequestTemplate tpl,
                                                       CameraMetadata *metadata) override;
    ndk::ScopedAStatus flush() override;
    ndk::ScopedAStatus getCaptureRequestMetadataQueue(
            MQDescriptor<int8_t, SynchronizedReadWrite> *desc) override;
    ndk::ScopedAStatus getCaptureResultMetadataQueue(
            MQDescriptor<int8_t, SynchronizedReadWrite> *desc) override;
    ndk::ScopedAStatus isReconfigurationRequired(const CameraMetadata &oldSessionParams,
                                                 const CameraMetadata &newSessionParams,
                                                 bool *required) override;
    ndk::ScopedAStatus processCaptureRequest(const std::vector<CaptureRequest> &requests,
                                             const std::vector<BufferCache> &cachesToRemove,
                                             int32_t *count) override;
    ndk::ScopedAStatus signalStreamFlush(const std::vector<int32_t> &streamIds,
                                         int32_t streamConfigCounter) override;
    ndk::ScopedAStatus switchToOffline(const std::vector<int32_t> &streamsToKeep,
                                       CameraOfflineSessionInfo *offlineSessionInfo,
                                       std::shared_ptr<ICameraOfflineSession> *session) override;
    ndk::ScopedAStatus repeatingRequestEnd(int32_t frameNumber,
                                           const std::vector<int32_t> &streamIds) override;

  private:
    struct PendingRequest {
        int32_t frameNumber = 0;
        CameraMetadata settings;
        std::vector<CachedStreamBuffer *> buffers;
    };

    void closeImpl();
    void captureThreadLoop();
    Status processOneRequest(const CaptureRequest &request);
    void captureOne(PendingRequest &request, CachedStreamBuffer *direct, bool directQueued);
    void disposeRequest(PendingRequest &request);
    void sendResult(int32_t frameNumber, CameraMetadata result,
                    std::vector<StreamBuffer> outputBuffers);
    void notifyShutter(int32_t frameNumber, int64_t timestampNs);
    void notifyError(int32_t frameNumber, int32_t streamId,
                     ::aidl::android::hardware::camera::device::ErrorCode code);
    CameraMetadata buildResultMetadata(const CameraMetadata &settings, int64_t timestampNs);
    void buffersReturned(size_t count);

    std::shared_ptr<CameraDevice> mDevice;
    std::shared_ptr<ICameraDeviceCallback> mCallback;
    RkispCamera mCamera;
    CameraDevice::CaptureSize mCaptureSize;
    StreamBufferCache mBufferCache;
    BlockingQueue<PendingRequest> mRequests;
    std::thread mCaptureThread;

    std::mutex mInFlightMutex;
    std::condition_variable mNoBuffersInFlight;
    size_t mInFlight = 0;

    std::atomic<bool> mFlushing{false};
    std::atomic<bool> mClosed{false};
};

}  // namespace camera
}  // namespace sixyun
