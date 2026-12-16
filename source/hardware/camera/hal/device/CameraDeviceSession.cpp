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

#define LOG_TAG "6xyun-camera-session"

#include <algorithm>
#include <chrono>
#include <deque>
#include <inttypes.h>

#include <log/log.h>
#include <system/camera_metadata.h>
#include <system/graphics.h>

#include <aidl/android/hardware/camera/device/ErrorCode.h>
#include <aidl/android/hardware/camera/device/ErrorMsg.h>
#include <aidl/android/hardware/camera/device/NotifyMsg.h>
#include <aidl/android/hardware/camera/device/ShutterMsg.h>
#include <aidl/android/hardware/graphics/common/PixelFormat.h>

#include "device/CameraDeviceSession.h"
#include "metadata/MetadataUtils.h"

namespace sixyun {
namespace camera {

using ::aidl::android::hardware::camera::common::Status;
using ::aidl::android::hardware::camera::device::ErrorCode;
using ::aidl::android::hardware::camera::device::ErrorMsg;
using ::aidl::android::hardware::camera::device::NotifyMsg;
using ::aidl::android::hardware::camera::device::ShutterMsg;
using ::aidl::android::hardware::camera::device::StreamRotation;
using ::aidl::android::hardware::camera::device::StreamType;
using ::aidl::android::hardware::graphics::common::BufferUsage;
using ::aidl::android::hardware::graphics::common::Dataspace;
using ::aidl::android::hardware::graphics::common::PixelFormat;

namespace {

ndk::ScopedAStatus serviceStatus(const Status s) {
    return ndk::ScopedAStatus::fromServiceSpecificError(static_cast<int32_t>(s));
}

bool isNativeHandleEmpty(const ::aidl::android::hardware::common::NativeHandle &nh) {
    return nh.fds.empty() && nh.ints.empty();
}

CameraMetadata emptyMetadata() { return CameraMetadata{}; }

}  // namespace

CameraDeviceSession::CameraDeviceSession(std::shared_ptr<CameraDevice> device,
                                         std::shared_ptr<ICameraDeviceCallback> callback)
    : mDevice(std::move(device)), mCallback(std::move(callback)) {
    mCaptureThread = std::thread(&CameraDeviceSession::captureThreadLoop, this);
}

CameraDeviceSession::~CameraDeviceSession() { closeImpl(); }

ndk::ScopedAStatus CameraDeviceSession::close() {
    closeImpl();
    return ndk::ScopedAStatus::ok();
}

void CameraDeviceSession::closeImpl() {
    bool expected = false;
    if (!mClosed.compare_exchange_strong(expected, true)) {
        return;
    }

    mFlushing = true;
    mCamera.requestStop();
    mRequests.cancel();
    if (mCaptureThread.joinable()) {
        mCaptureThread.join();
    }
    mCamera.close();
    mBufferCache.clear();
}

ndk::ScopedAStatus CameraDeviceSession::configureStreams(const StreamConfiguration &cfg,
                                                         std::vector<HalStream> *halStreams) {
    if (halStreams == nullptr) {
        return serviceStatus(Status::ILLEGAL_ARGUMENT);
    }
    if (mClosed) {
        return serviceStatus(Status::INTERNAL_ERROR);
    }

    for (const auto &s : cfg.streams) {
        ALOGI("%s: request id=%d type=%d %dx%d fmt=0x%x usage=0x%" PRIx64 " rotation=%d",
              __func__, s.id, static_cast<int>(s.streamType), s.width, s.height,
              static_cast<int>(s.format), static_cast<uint64_t>(s.usage),
              static_cast<int>(s.rotation));
    }

    if (!CameraDevice::isStreamCombinationSupportedImpl(cfg)) {
        // P1：最多两路同尺寸 YUV 输出；JPEG 在 P3 支持。
        return serviceStatus(Status::ILLEGAL_ARGUMENT);
    }

    const auto &first = cfg.streams.front();
    const int requestedFormat = static_cast<int>(first.format);

    std::vector<StreamTarget> targets;
    targets.reserve(cfg.streams.size());
    for (const auto &stream : cfg.streams) {
        targets.push_back(StreamTarget{stream.id, stream.width, stream.height,
                                       static_cast<int>(stream.format)});
    }

    mBufferCache.clear();
    int64_t maxArea = 0;
    for (const auto &stream : cfg.streams) {
        if (static_cast<int>(stream.format) == HAL_PIXEL_FORMAT_BLOB) {
            continue;
        }
        const int64_t area = static_cast<int64_t>(stream.width) * stream.height;
        if (area > maxArea) {
            maxArea = area;
        }
    }
    // A 的 direct 流选择：
    // 1) 只要存在显式 YUV 同尺寸流（录像编码流），就选它；没有则选同尺寸非 BLOB 流（预览）。
    // 2) 会话内流变化时只在原有配置上就地切换 direct id，不 STREAMOFF，避免 rkaiq
    //    server 丢掉 STREAM_START 事件后不再出帧。
    // 这样录像时 ISP 直接写编码 buffer，预览从该 buffer 拷贝/缩放。
    int32_t directStreamId = -1;
    for (const auto &stream : cfg.streams) {
        if (static_cast<int>(stream.format) == HAL_PIXEL_FORMAT_BLOB) {
            continue;
        }
        if (static_cast<int64_t>(stream.width) * stream.height != maxArea) {
            continue;
        }
        if (static_cast<int>(stream.format) ==
            static_cast<int>(PixelFormat::IMPLEMENTATION_DEFINED)) {
            continue;
        }
        directStreamId = stream.id;
        break;
    }
    if (directStreamId < 0) {
        for (const auto &stream : cfg.streams) {
            if (static_cast<int>(stream.format) == HAL_PIXEL_FORMAT_BLOB) {
                continue;
            }
            if (static_cast<int64_t>(stream.width) * stream.height != maxArea) {
                continue;
            }
            directStreamId = stream.id;
            break;
        }
    }
    if (!mCamera.configure(targets, directStreamId)) {
        ALOGE("%s: failed to configure rkisp", __func__);
        return serviceStatus(Status::INTERNAL_ERROR);
    }
    mCaptureSize = {mCamera.width(), mCamera.height()};

    const uint64_t extraUsage = static_cast<uint64_t>(BufferUsage::CAMERA_OUTPUT) |
                                static_cast<uint64_t>(BufferUsage::CPU_WRITE_OFTEN);
    halStreams->clear();
    for (const auto &stream : cfg.streams) {
        HalStream hs;
        hs.id = stream.id;
        const bool implDefined =
                static_cast<int>(stream.format) ==
                static_cast<int>(PixelFormat::IMPLEMENTATION_DEFINED);
        hs.overrideFormat = implDefined ? PixelFormat::YCBCR_420_888 : stream.format;
        hs.producerUsage =
                static_cast<BufferUsage>(static_cast<uint64_t>(stream.usage) | extraUsage);
        hs.consumerUsage = static_cast<BufferUsage>(0);
        hs.maxBuffers = CameraDevice::kMaxBuffers;
        // 只有 IMPLEMENTATION_DEFINED 允许 HAL 覆盖 dataSpace；
        // 显式 YUV/JPEG 流必须保持 framework 请求值。
        hs.overrideDataSpace = implDefined ? Dataspace::JFIF : stream.dataSpace;
        hs.physicalCameraId = stream.physicalCameraId;
        hs.supportOffline = false;
        halStreams->push_back(std::move(hs));
    }

    ALOGI("%s: %zu streams, %dx%d format=0x%x buffers=%d", __func__, cfg.streams.size(),
          first.width, first.height, requestedFormat, CameraDevice::kMaxBuffers);
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus CameraDeviceSession::constructDefaultRequestSettings(
        const RequestTemplate tpl, CameraMetadata *metadata) {
    if (metadata == nullptr || mDevice == nullptr) {
        return serviceStatus(Status::ILLEGAL_ARGUMENT);
    }
    *metadata = mDevice->constructDefaultRequestSettingsImpl(tpl, mCaptureSize);
    if (metadata->metadata.empty()) {
        return serviceStatus(Status::INTERNAL_ERROR);
    }
    const bool is1080p = (mCaptureSize.width == 1920 && mCaptureSize.height == 1080);
    const int32_t fps = (tpl == RequestTemplate::VIDEO_RECORD || is1080p) ? 30 : 15;
    ALOGI("%s: tpl=%d capture=%dx%d fps=%d", __func__, static_cast<int>(tpl),
          mCaptureSize.width, mCaptureSize.height, fps);
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus CameraDeviceSession::flush() {
    mFlushing = true;
    {
        std::unique_lock<std::mutex> lock(mInFlightMutex);
        mNoBuffersInFlight.wait_for(lock, std::chrono::seconds(1),
                                    [this]() { return mInFlight == 0; });
    }
    mFlushing = false;
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus CameraDeviceSession::getCaptureRequestMetadataQueue(
        MQDescriptor<int8_t, SynchronizedReadWrite> *desc) {
    if (desc == nullptr) {
        return serviceStatus(Status::ILLEGAL_ARGUMENT);
    }
    *desc = MQDescriptor<int8_t, SynchronizedReadWrite>();
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus CameraDeviceSession::getCaptureResultMetadataQueue(
        MQDescriptor<int8_t, SynchronizedReadWrite> *desc) {
    if (desc == nullptr) {
        return serviceStatus(Status::ILLEGAL_ARGUMENT);
    }
    *desc = MQDescriptor<int8_t, SynchronizedReadWrite>();
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus CameraDeviceSession::isReconfigurationRequired(
        const CameraMetadata & /*oldSessionParams*/, const CameraMetadata & /*newSessionParams*/,
        bool *required) {
    if (required == nullptr) {
        return serviceStatus(Status::ILLEGAL_ARGUMENT);
    }
    *required = false;
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus CameraDeviceSession::processCaptureRequest(
        const std::vector<CaptureRequest> &requests,
        const std::vector<BufferCache> &cachesToRemove, int32_t *count) {
    if (count == nullptr) {
        return serviceStatus(Status::ILLEGAL_ARGUMENT);
    }
    for (const auto &cache : cachesToRemove) {
        mBufferCache.remove(cache.bufferId);
    }

    int32_t processed = 0;
    for (const auto &request : requests) {
        const Status s = processOneRequest(request);
        if (s != Status::OK) {
            *count = processed;
            return serviceStatus(s);
        }
        ++processed;
    }
    *count = processed;
    return ndk::ScopedAStatus::ok();
}

Status CameraDeviceSession::processOneRequest(const CaptureRequest &request) {
    if (!isNativeHandleEmpty(request.inputBuffer.buffer) || request.inputWidth != 0 ||
        request.inputHeight != 0 || !request.physicalCameraSettings.empty()) {
        return Status::OPERATION_NOT_SUPPORTED;
    }
    if (request.outputBuffers.empty()) {
        return Status::ILLEGAL_ARGUMENT;
    }
    if (request.fmqSettingsSize > 0) {
        // 未提供有效 FMQ，framework 不应走到这里。
        return Status::INTERNAL_ERROR;
    }
    if (mClosed || !mCamera.isStreaming()) {
        return Status::INTERNAL_ERROR;
    }

    PendingRequest pending;
    pending.frameNumber = request.frameNumber;
    pending.settings = request.settings;
    pending.buffers.reserve(request.outputBuffers.size());
    for (const auto &sb : request.outputBuffers) {
        pending.buffers.push_back(mBufferCache.update(sb));
    }

    {
        std::lock_guard<std::mutex> lock(mInFlightMutex);
        mInFlight += pending.buffers.size();
    }

    if (!mRequests.put(&pending)) {
        disposeRequest(pending);
        return Status::INTERNAL_ERROR;
    }
    return Status::OK;
}

void CameraDeviceSession::captureThreadLoop() {
    // DMABUF 直写时 ISP 流水线需要至少 3 个在飞 buffer 才能跑满 30fps；
    // MMAP 模式驱动自带 4 个预排队 buffer，保持单请求串行即可。
    static constexpr size_t kDirectPipelineDepth = 3;
    struct ReadyRequest {
        PendingRequest request;
        CachedStreamBuffer *direct = nullptr;
        bool directQueued = false;
    };
    std::deque<ReadyRequest> ready;

    const auto queueDirectIfNeeded = [this](ReadyRequest *slot) -> bool {
        if (!mCamera.isDmabufMode()) {
            return true;
        }
        CachedStreamBuffer *direct = nullptr;
        for (CachedStreamBuffer *csb : slot->request.buffers) {
            if (csb != nullptr && csb->getStreamId() == mCamera.directStreamId()) {
                direct = csb;
                break;
            }
        }
        if (direct == nullptr) {
            ALOGE("%s: no direct buffer in request (frame=%d)", __func__,
                  slot->request.frameNumber);
            notifyError(slot->request.frameNumber, -1, ErrorCode::ERROR_REQUEST);
            disposeRequest(slot->request);
            return false;
        }
        if (!mCamera.queueDirect(direct)) {
            ALOGE("%s: queueDirect failed (frame=%d)", __func__, slot->request.frameNumber);
            notifyError(slot->request.frameNumber, direct->getStreamId(),
                        ErrorCode::ERROR_BUFFER);
            disposeRequest(slot->request);
            return false;
        }
        slot->direct = direct;
        slot->directQueued = true;
        return true;
    };
    const auto pushPending = [&](PendingRequest &&pending) {
        if (mFlushing) {
            disposeRequest(pending);
            return;
        }
        ReadyRequest slot;
        slot.request = std::move(pending);
        if (queueDirectIfNeeded(&slot)) {
            ready.push_back(std::move(slot));
        }
    };

    while (true) {
        if (ready.empty()) {
            std::optional<PendingRequest> first = mRequests.get();
            if (!first.has_value()) {
                break;
            }
            pushPending(std::move(*first));
            if (ready.empty()) {
                continue;
            }
        }
        const size_t depth = mCamera.isDmabufMode() ? kDirectPipelineDepth : 1;
        while (ready.size() < depth) {
            std::optional<PendingRequest> next = mRequests.tryGet();
            if (!next.has_value()) {
                break;
            }
            pushPending(std::move(*next));
        }
        ReadyRequest slot = std::move(ready.front());
        ready.pop_front();
        if (mFlushing && !slot.directQueued) {
            disposeRequest(slot.request);
        } else {
            // 已经排入 ISP 的 direct buffer 必须等该帧出完再归还，避免 framework 提前复用。
            captureOne(slot.request, slot.direct, slot.directQueued);
        }
    }
    while (!ready.empty()) {
        ReadyRequest slot = std::move(ready.front());
        ready.pop_front();
        if (slot.directQueued) {
            captureOne(slot.request, slot.direct, true);
        } else {
            disposeRequest(slot.request);
        }
    }
}

void CameraDeviceSession::captureOne(PendingRequest &request, CachedStreamBuffer *direct,
                                     const bool directQueued) {
    if (mCamera.isDmabufMode() && !directQueued) {
        for (CachedStreamBuffer *csb : request.buffers) {
            if (csb != nullptr && csb->getStreamId() == mCamera.directStreamId()) {
                direct = csb;
                break;
            }
        }
        if (direct == nullptr) {
            ALOGE("%s: no direct buffer in request (frame=%d)", __func__, request.frameNumber);
            notifyError(request.frameNumber, -1, ErrorCode::ERROR_REQUEST);
            disposeRequest(request);
            return;
        }
        if (!mCamera.queueDirect(direct)) {
            ALOGE("%s: queueDirect failed (frame=%d)", __func__, request.frameNumber);
            notifyError(request.frameNumber, direct->getStreamId(), ErrorCode::ERROR_BUFFER);
            disposeRequest(request);
            return;
        }
    }

    RkispFrame frame;
    if (!mCamera.waitFrame(&frame)) {
        ALOGE("%s: waitFrame failed (frame=%d)", __func__, request.frameNumber);
        notifyError(request.frameNumber, -1, ErrorCode::ERROR_DEVICE);
        disposeRequest(request);
        return;
    }

    bool mapped = false;
    bool needCpu = false;
    for (CachedStreamBuffer *csb : request.buffers) {
        if (mCamera.needsCpu(csb, direct)) {
            needCpu = true;
            break;
        }
    }
    if (needCpu && frame.data == nullptr && direct != nullptr) {
        mapped = mCamera.mapDirectFrame(direct, &frame);
    }

    std::vector<StreamBuffer> outputBuffers;
    outputBuffers.reserve(request.buffers.size());
    bool allOk = true;
    for (CachedStreamBuffer *csb : request.buffers) {
        bool ok = false;
        if (csb != nullptr) {
            // A 路径的 direct buffer 已由 ISP 直接写入，其余流由 RGA 或 CPU 填充。
            ok = (csb == direct) ? mCamera.finishDirect(csb) : mCamera.fill(csb, frame);
        }
        allOk = allOk && ok;
        if (csb != nullptr) {
            outputBuffers.push_back(csb->finish(ok));
        }
    }
    if (mapped) {
        mCamera.unmapDirectFrame();
    }
    mCamera.releaseFrame(frame.index);

    if (!allOk) {
        notifyError(request.frameNumber, request.buffers.empty() ? -1
                                                               : request.buffers.front()->getStreamId(),
                    ErrorCode::ERROR_BUFFER);
    }

    CameraMetadata result = buildResultMetadata(request.settings, frame.timestampNs);
    notifyShutter(request.frameNumber, frame.timestampNs);
    sendResult(request.frameNumber, std::move(result), std::move(outputBuffers));
}

void CameraDeviceSession::disposeRequest(PendingRequest &request) {
    notifyError(request.frameNumber, -1, ErrorCode::ERROR_REQUEST);

    std::vector<StreamBuffer> outputBuffers;
    outputBuffers.reserve(request.buffers.size());
    for (CachedStreamBuffer *csb : request.buffers) {
        if (csb != nullptr) {
            outputBuffers.push_back(csb->finish(false));
        }
    }
    sendResult(request.frameNumber, emptyMetadata(), std::move(outputBuffers));
}

void CameraDeviceSession::sendResult(const int32_t frameNumber, CameraMetadata result,
                                     std::vector<StreamBuffer> outputBuffers) {
    CaptureResult cr;
    cr.frameNumber = frameNumber;
    cr.result = std::move(result);
    cr.outputBuffers = std::move(outputBuffers);
    cr.inputBuffer.streamId = -1;
    cr.inputBuffer.bufferId = 0;
    cr.partialResult = cr.result.metadata.empty() ? 0 : 1;

    const size_t returned = cr.outputBuffers.size();
    if (mCallback != nullptr) {
        std::vector<CaptureResult> results;
        results.push_back(std::move(cr));
        mCallback->processCaptureResult(results);
    }
    buffersReturned(returned);
}

void CameraDeviceSession::notifyShutter(const int32_t frameNumber, const int64_t timestampNs) {
    if (mCallback == nullptr) {
        return;
    }
    NotifyMsg msg;
    ShutterMsg shutter;
    shutter.frameNumber = frameNumber;
    shutter.timestamp = timestampNs;
    shutter.readoutTimestamp = timestampNs;
    msg.set<NotifyMsg::Tag::shutter>(shutter);
    std::vector<NotifyMsg> msgs;
    msgs.push_back(std::move(msg));
    mCallback->notify(msgs);
}

void CameraDeviceSession::notifyError(const int32_t frameNumber, const int32_t streamId,
                                      const ErrorCode code) {
    if (mCallback == nullptr) {
        return;
    }
    NotifyMsg msg;
    ErrorMsg error;
    error.frameNumber = frameNumber;
    error.errorStreamId = streamId;
    error.errorCode = code;
    msg.set<NotifyMsg::Tag::error>(error);
    std::vector<NotifyMsg> msgs;
    msgs.push_back(std::move(msg));
    mCallback->notify(msgs);
}

CameraMetadata CameraDeviceSession::buildResultMetadata(const CameraMetadata &settings,
                                                        const int64_t timestampNs) {
    CameraMetadataMap m = parseCameraMetadataMap(settings);
    if (m.empty() && mDevice != nullptr) {
        m = parseCameraMetadataMap(mDevice->constructDefaultRequestSettingsImpl(
                RequestTemplate::PREVIEW, mCaptureSize));
    }

    m[ANDROID_SENSOR_TIMESTAMP] = int64_t(timestampNs);
    m[ANDROID_SENSOR_ROLLING_SHUTTER_SKEW] = int64_t(0);
    m[ANDROID_CONTROL_AE_STATE] = uint8_t(ANDROID_CONTROL_AE_STATE_CONVERGED);
    m[ANDROID_CONTROL_AF_STATE] = uint8_t(ANDROID_CONTROL_AF_STATE_INACTIVE);
    m[ANDROID_CONTROL_AWB_STATE] = uint8_t(ANDROID_CONTROL_AWB_STATE_CONVERGED);
    m[ANDROID_FLASH_STATE] = uint8_t(ANDROID_FLASH_STATE_UNAVAILABLE);
    m[ANDROID_LENS_FOCUS_DISTANCE] = float(0.0);
    m[ANDROID_LENS_STATE] = uint8_t(ANDROID_LENS_STATE_STATIONARY);
    m[ANDROID_REQUEST_PIPELINE_DEPTH] = uint8_t(4);

    m[ANDROID_COLOR_CORRECTION_GAINS]
            .add<float>(1.0f)
            .add<float>(1.0f)
            .add<float>(1.0f)
            .add<float>(1.0f);
    {
        const camera_metadata_rational_t zero{0, 1};
        const camera_metadata_rational_t one{1, 1};
        m[ANDROID_COLOR_CORRECTION_TRANSFORM]
                .add(one)
                .add(zero)
                .add(zero)
                .add(zero)
                .add(one)
                .add(zero)
                .add(zero)
                .add(zero)
                .add(one);
    }
    {
        const camera_metadata_rational_t one{1, 1};
        m[ANDROID_SENSOR_NEUTRAL_COLOR_POINT].add(one).add(one).add(one);
    }

    auto maybe = serializeCameraMetadataMap(m);
    if (!maybe) {
        ALOGE("%s: failed to serialize result metadata", __func__);
        return emptyMetadata();
    }
    return std::move(maybe.value());
}

void CameraDeviceSession::buffersReturned(const size_t count) {
    std::lock_guard<std::mutex> lock(mInFlightMutex);
    if (mInFlight >= count) {
        mInFlight -= count;
    } else {
        mInFlight = 0;
    }
    if (mInFlight == 0) {
        mNoBuffersInFlight.notify_all();
    }
}

ndk::ScopedAStatus CameraDeviceSession::signalStreamFlush(
        const std::vector<int32_t> & /*streamIds*/, const int32_t /*streamConfigCounter*/) {
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus CameraDeviceSession::switchToOffline(
        const std::vector<int32_t> & /*streamsToKeep*/,
        CameraOfflineSessionInfo * /*offlineSessionInfo*/,
        std::shared_ptr<ICameraOfflineSession> * /*session*/) {
    return serviceStatus(Status::OPERATION_NOT_SUPPORTED);
}

ndk::ScopedAStatus CameraDeviceSession::repeatingRequestEnd(
        const int32_t /*frameNumber*/, const std::vector<int32_t> & /*streamIds*/) {
    return ndk::ScopedAStatus::ok();
}

}  // namespace camera
}  // namespace sixyun
