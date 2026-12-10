// Copyright 2026 6xyun
//
// c2.rkvdec.avc.decoder / c2.rkvdec.hevc.decoder
//
// 数据路径：C2 input buffer（Annex-B） -> rkvdec_shim -> cros-codecs
// stateless V4L2 解码 -> NV12/NV15 -> RGA2 或 CPU 写入 C2 GraphicBlock。
//
// 10bit（HEVC Main10）源为 packed NV15：优先由 RGA2 硬件做 10bit unpack +
// 10→8 舍入；RGA 不可用/失败时回退 CPU 顺序位流解包。解码与拷贝在不同线程
// 并行，拷贝 worker 通过帧句柄持有解码输出。

//#define LOG_NDEBUG 0
#define LOG_TAG "RkvdecC2Decoder"
#include <log/log.h>

#include <media/stagefright/foundation/MediaDefs.h>

#include <C2AllocatorGralloc.h>
#include <C2Buffer.h>
#include <C2Config.h>
#include <C2PlatformSupport.h>
#include <SimpleC2Interface.h>

#include <fcntl.h>
#include <errno.h>
#include <inttypes.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cutils/properties.h>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <utility>
#include <vector>

#include "RkvdecC2Decoder.h"
#include "rkvdec_shim.h"

namespace android {

namespace {

constexpr uint32_t kMaxWidth = 4096;
constexpr uint32_t kMaxHeight = 2304;
constexpr uint32_t kMinInputBytes = 4;
constexpr uint32_t kDefaultOutputDelay = 8;
// 与 minigbm 补丁 0003 的 HAL_PIXEL_FORMAT_YUV420_10BIT_NV15 保持一致。
constexpr uint32_t kHalPixelFormatNv15 = 0x15F;
// 与 minigbm 补丁 0006 的 AFBC 解码输出格式保持一致（vendor 范围）。
constexpr uint32_t kHalPixelFormatAfbc8 = 0x160;   // DRM_FORMAT_YUV420_8BIT
constexpr uint32_t kHalPixelFormatAfbc10 = 0x161;  // DRM_FORMAT_YUV420_10BIT

// /dev/dma_heap/system 的 ioctl。直接本地定义，避免依赖内核 uapi 头版本。
struct DmaHeapAllocationData {
    uint64_t len;
    uint32_t fd;
    uint32_t fd_flags;
    uint64_t heap_flags;
};
constexpr unsigned long kDmaHeapIoctlAlloc =
        _IOWR('H', 0x0, struct DmaHeapAllocationData);

}  // namespace

class RkvdecC2Decoder::IntfImpl : public SimpleInterface<void>::BaseParams {
public:
    IntfImpl(const std::shared_ptr<C2ReflectorHelper>& helper, const char* name, bool hevc,
             bool main10)
        : SimpleInterface<void>::BaseParams(helper, name, C2Component::KIND_DECODER,
                                            C2Component::DOMAIN_VIDEO,
                                            hevc ? MEDIA_MIMETYPE_VIDEO_HEVC
                                                 : MEDIA_MIMETYPE_VIDEO_AVC),
          mHevc(hevc),
          mMain10(main10) {
        noPrivateBuffers();
        noInputReferences();
        noOutputReferences();
        noInputLatency();
        noTimeStretch();
        setDerivedInstance(this);

        addParameter(DefineParam(mAttrib, C2_PARAMKEY_COMPONENT_ATTRIBUTES)
                             .withConstValue(new C2ComponentAttributesSetting(
                                     C2Component::ATTRIB_IS_TEMPORAL))
                             .build());

        addParameter(DefineParam(mActualOutputDelay, C2_PARAMKEY_OUTPUT_DELAY)
                             .withDefault(new C2PortActualDelayTuning::output(
                                     kDefaultOutputDelay))
                             .withFields({C2F(mActualOutputDelay, value).inRange(0, 16)})
                             .withSetter(Setter<decltype(*mActualOutputDelay)>::
                                                 StrictValueWithNoDeps)
                             .build());

        addParameter(DefineParam(mSize, C2_PARAMKEY_PICTURE_SIZE)
                             .withDefault(new C2StreamPictureSizeInfo::output(0u, 1920, 1080))
                             .withFields({C2F(mSize, width).inRange(16, kMaxWidth, 2),
                                          C2F(mSize, height).inRange(16, kMaxHeight, 2)})
                             .withSetter(SizeSetter)
                             .build());

        addParameter(DefineParam(mMaxSize, C2_PARAMKEY_MAX_PICTURE_SIZE)
                             .withDefault(new C2StreamMaxPictureSizeTuning::output(
                                     0u, kMaxWidth, kMaxHeight))
                             .withFields({C2F(mMaxSize, width).inRange(16, kMaxWidth, 2),
                                          C2F(mMaxSize, height).inRange(16, kMaxHeight, 2)})
                             .withSetter(MaxSizeSetter, mSize)
                             .build());

        // profile/level 必须是可枚举的 oneOf：如果只写 any()，
        // Codec2InfoBuilder 拿不到能力列表，MediaCodecList 会认为组件
        // 不支持请求的 profile/level，从而回退到软件解码器。
        if (hevc && main10) {
            addParameter(DefineParam(mProfileLevel, C2_PARAMKEY_PROFILE_LEVEL)
                                 .withDefault(new C2StreamProfileLevelInfo::input(
                                         0u, C2Config::PROFILE_HEVC_MAIN_10,
                                         C2Config::LEVEL_HEVC_MAIN_5_1))
                                 .withFields(
                                         {C2F(mProfileLevel, profile).oneOf(
                                                  {C2Config::PROFILE_HEVC_MAIN_10}),
                                          C2F(mProfileLevel, level).oneOf(
                                                  {C2Config::LEVEL_HEVC_MAIN_1,
                                                   C2Config::LEVEL_HEVC_MAIN_2,
                                                   C2Config::LEVEL_HEVC_MAIN_2_1,
                                                   C2Config::LEVEL_HEVC_MAIN_3,
                                                   C2Config::LEVEL_HEVC_MAIN_3_1,
                                                   C2Config::LEVEL_HEVC_MAIN_4,
                                                   C2Config::LEVEL_HEVC_MAIN_4_1,
                                                   C2Config::LEVEL_HEVC_MAIN_5,
                                                   C2Config::LEVEL_HEVC_MAIN_5_1})})
                                 .withSetter(ProfileLevelSetter, mSize)
                                 .build());
        } else if (hevc) {
            addParameter(DefineParam(mProfileLevel, C2_PARAMKEY_PROFILE_LEVEL)
                                 .withDefault(new C2StreamProfileLevelInfo::input(
                                         0u, C2Config::PROFILE_HEVC_MAIN,
                                         C2Config::LEVEL_HEVC_MAIN_5_1))
                                 .withFields(
                                         {C2F(mProfileLevel, profile).oneOf(
                                                  {C2Config::PROFILE_HEVC_MAIN,
                                                   C2Config::PROFILE_HEVC_MAIN_STILL}),
                                          C2F(mProfileLevel, level).oneOf(
                                                  {C2Config::LEVEL_HEVC_MAIN_1,
                                                   C2Config::LEVEL_HEVC_MAIN_2,
                                                   C2Config::LEVEL_HEVC_MAIN_2_1,
                                                   C2Config::LEVEL_HEVC_MAIN_3,
                                                   C2Config::LEVEL_HEVC_MAIN_3_1,
                                                   C2Config::LEVEL_HEVC_MAIN_4,
                                                   C2Config::LEVEL_HEVC_MAIN_4_1,
                                                   C2Config::LEVEL_HEVC_MAIN_5,
                                                   C2Config::LEVEL_HEVC_MAIN_5_1})})
                                 .withSetter(ProfileLevelSetter, mSize)
                                 .build());
        } else {
            addParameter(DefineParam(mProfileLevel, C2_PARAMKEY_PROFILE_LEVEL)
                                 .withDefault(new C2StreamProfileLevelInfo::input(
                                         0u, C2Config::PROFILE_AVC_HIGH,
                                         C2Config::LEVEL_AVC_5_1))
                                 .withFields(
                                         {C2F(mProfileLevel, profile).oneOf(
                                                  {C2Config::PROFILE_AVC_CONSTRAINED_BASELINE,
                                                   C2Config::PROFILE_AVC_BASELINE,
                                                   C2Config::PROFILE_AVC_MAIN,
                                                   C2Config::PROFILE_AVC_CONSTRAINED_HIGH,
                                                   C2Config::PROFILE_AVC_PROGRESSIVE_HIGH,
                                                   C2Config::PROFILE_AVC_HIGH}),
                                          C2F(mProfileLevel, level).oneOf(
                                                  {C2Config::LEVEL_AVC_1,
                                                   C2Config::LEVEL_AVC_1B,
                                                   C2Config::LEVEL_AVC_1_1,
                                                   C2Config::LEVEL_AVC_1_2,
                                                   C2Config::LEVEL_AVC_1_3,
                                                   C2Config::LEVEL_AVC_2,
                                                   C2Config::LEVEL_AVC_2_1,
                                                   C2Config::LEVEL_AVC_2_2,
                                                   C2Config::LEVEL_AVC_3,
                                                   C2Config::LEVEL_AVC_3_1,
                                                   C2Config::LEVEL_AVC_3_2,
                                                   C2Config::LEVEL_AVC_4,
                                                   C2Config::LEVEL_AVC_4_1,
                                                   C2Config::LEVEL_AVC_4_2,
                                                   C2Config::LEVEL_AVC_5,
                                                   C2Config::LEVEL_AVC_5_1,
                                                   C2Config::LEVEL_AVC_5_2})})
                                 .withSetter(ProfileLevelSetter, mSize)
                                 .build());
        }

        addParameter(DefineParam(mMaxInputSize, C2_PARAMKEY_INPUT_MAX_BUFFER_SIZE)
                             .withDefault(new C2StreamMaxBufferSizeInfo::input(
                                     0u, 2 * 1024 * 1024))
                             .withFields({C2F(mMaxInputSize, value).any()})
                             .calculatedAs(MaxInputSizeSetter, mMaxSize)
                             .build());

        addParameter(DefineParam(mPixelFormat, C2_PARAMKEY_PIXEL_FORMAT)
                             .withConstValue(new C2StreamPixelFormatInfo::output(
                                     0u, main10 ? kHalPixelFormatNv15
                                                : HAL_PIXEL_FORMAT_YCbCr_420_888))
                             .build());
    }

    bool isHevc() const { return mHevc; }
    bool isMain10() const { return mMain10; }

    static C2R SizeSetter(bool /*mayBlock*/,
                          const C2P<C2StreamPictureSizeInfo::output>& oldMe,
                          C2P<C2StreamPictureSizeInfo::output>& me) {
        C2R res = C2R::Ok();
        if (!me.F(me.v.width).supportsAtAll(me.v.width)) {
            res = res.plus(C2SettingResultBuilder::BadValue(me.F(me.v.width)));
            me.set().width = oldMe.v.width;
        }
        if (!me.F(me.v.height).supportsAtAll(me.v.height)) {
            res = res.plus(C2SettingResultBuilder::BadValue(me.F(me.v.height)));
            me.set().height = oldMe.v.height;
        }
        return res;
    }

    static C2R MaxSizeSetter(bool /*mayBlock*/,
                             C2P<C2StreamMaxPictureSizeTuning::output>& me,
                             const C2P<C2StreamPictureSizeInfo::output>& size) {
        me.set().width = c2_min(c2_max(me.v.width, size.v.width), kMaxWidth);
        me.set().height = c2_min(c2_max(me.v.height, size.v.height), kMaxHeight);
        return C2R::Ok();
    }

    static C2R ProfileLevelSetter(bool /*mayBlock*/,
                                  C2P<C2StreamProfileLevelInfo::input>& /*me*/,
                                  const C2P<C2StreamPictureSizeInfo::output>& /*size*/) {
        return C2R::Ok();
    }

    static C2R MaxInputSizeSetter(bool /*mayBlock*/,
                                  C2P<C2StreamMaxBufferSizeInfo::input>& me,
                                  const C2P<C2StreamMaxPictureSizeTuning::output>& maxSize) {
        me.set().value = c2_max((((maxSize.v.width + 15) / 16) *
                                 ((maxSize.v.height + 15) / 16) * 192),
                                kMinInputBytes);
        return C2R::Ok();
    }

    bool mHevc;
    bool mMain10;
    std::shared_ptr<C2StreamPictureSizeInfo::output> mSize;
    std::shared_ptr<C2StreamMaxPictureSizeTuning::output> mMaxSize;
    std::shared_ptr<C2StreamProfileLevelInfo::input> mProfileLevel;
    std::shared_ptr<C2StreamMaxBufferSizeInfo::input> mMaxInputSize;
    std::shared_ptr<C2StreamPixelFormatInfo::output> mPixelFormat;
};

RkvdecC2Decoder::RkvdecC2Decoder(const char* name, c2_node_id_t id,
                                 const std::shared_ptr<IntfImpl>& intfImpl)
    : SimpleC2Component(std::make_shared<SimpleInterface<IntfImpl>>(name, id, intfImpl)),
      mIntf(intfImpl),
      mDecoder(nullptr),
      mIsHevc(intfImpl->isHevc()),
      mMain10(intfImpl->isMain10()),
      mAfbc(property_get_bool("debug.rkvdec.c2.afbc", true)),
      mDirectHalFormat(mAfbc ? (intfImpl->isMain10() ? kHalPixelFormatAfbc10
                                                    : kHalPixelFormatAfbc8)
                             : (intfImpl->isMain10() ? kHalPixelFormatNv15
                                                     : HAL_PIXEL_FORMAT_YCbCr_420_888)),
      mSignalledError(false),
      mSignalledEos(false),
      mCurrentIndex(0),
      mCurrentEos(false),
      mProfileEnabled(false),
      mProfileFrames(0),
      mProfileSubmitNs(0),
      mProfileNextNs(0),
      mProfileFetchNs(0),
      mProfileCopyNs(0),
      mProfileMapNs(0),
      mProfileCopyMaxNs(0),
      mProfileWaitNs(0),
      mProfileLatencyNs(0),
      mProfileLatencyMaxNs(0),
      mOutCount(0),
      mFinishCount(0),
      mFinishApplied(0),
      mDeferCount(0),
      mProfileWindowStartNs(0),
      mLayoutLogged(false),
      mBackendLogged(false),
      mCopyInFlight(0),
      mCopyStop(false),
      mCopyAbort(false),
      mDmaHeapFd(-1),
      mDirect(property_get_bool("debug.rkvdec.c2.direct", true)),
      mNextExternalToken(1),
      mDirectFrames(0),
      mDirectSizeLogged(false),
      mDirectLayoutLogged(false) {}

RkvdecC2Decoder::~RkvdecC2Decoder() {
    destroyDecoder();
    if (mDmaHeapFd >= 0) {
        close(mDmaHeapFd);
        mDmaHeapFd = -1;
    }
}

int RkvdecC2Decoder::AllocDmabufThunk(void* user, uint32_t width, uint32_t height,
                                      uint32_t size) {
    return static_cast<RkvdecC2Decoder*>(user)->allocDmabuf(width, height, size);
}

int RkvdecC2Decoder::AllocExternalThunk(void* user, uint32_t width, uint32_t height,
                                        uint32_t size, uint64_t* token) {
    return static_cast<RkvdecC2Decoder*>(user)->allocExternal(width, height, size, token);
}

void RkvdecC2Decoder::FreeExternalThunk(void* user, uint64_t token) {
    static_cast<RkvdecC2Decoder*>(user)->freeExternal(token);
}

int RkvdecC2Decoder::allocExternal(uint32_t width, uint32_t height, uint32_t size,
                                   uint64_t* token) {
    if (!mPool) {
        return -1;
    }
    // AFBC 缓冲不能被 CPU 映射，不能申请 CPU 读写用途；线性路径保持原样。
    C2MemoryUsage usage = mAfbc ? C2MemoryUsage(0)
                                : C2MemoryUsage(C2MemoryUsage::CPU_READ,
                                                C2MemoryUsage::CPU_WRITE);
    std::shared_ptr<C2GraphicBlock> block;
    if (mProfileEnabled) {
        ALOGI("allocExternal enter %ux%u size=%u fmt=0x%x", width, height, size,
              mDirectHalFormat);
    }
    c2_status_t err =
            mPool->fetchGraphicBlock(width, height, mDirectHalFormat, usage, &block);
    if (mProfileEnabled) {
        ALOGI("allocExternal fetch rc=%d block=%d", err, block != nullptr);
    }
    if (err != C2_OK || !block) {
        ALOGW("direct fetchGraphicBlock(%ux%u fmt=0x%x) failed: %d", width, height,
              mDirectHalFormat, err);
        return -1;
    }

    uint32_t bw = 0, bh = 0, fmt = 0, stride = 0;
    uint64_t blockUsage = 0;
    if (!ExtractMetadataFromCodec2GrallocHandle(block->handle(), &bw, &bh, &fmt, &blockUsage,
                                                &stride) ||
        fmt != mDirectHalFormat) {
        ALOGW("direct block format mismatch: fmt=0x%x (want 0x%x)", fmt, mDirectHalFormat);
        return -1;
    }

    native_handle_t* nh = UnwrapNativeCodec2GrallocHandle(block->handle());
    if (nh == nullptr || nh->numFds < 1) {
        ALOGW("direct block has no gralloc fd");
        if (nh != nullptr) {
            native_handle_delete(nh);
        }
        return -1;
    }
    const int dmabufFd = dup(nh->data[0]);
    native_handle_delete(nh);
    if (dmabufFd < 0) {
        ALOGE("dup direct block fd failed: %s", strerror(errno));
        return -1;
    }

    // 注意：allocator 的 size 参数带 256KB 余量，minigbm 按 CTB/colmv 精确
    // 分配后可能比它小；vb2 校验用的是 dma-buf 真实大小，shim 会自行 lseek。
    // 这里只做日志，不按提示值拒绝。actual < hint 是常态，只在首帧打一次，
    // 否则每帧 ALOGI 会刷屏并掩盖真实错误。
    const off_t actual = lseek(dmabufFd, 0, SEEK_END);
    if (!mDirectSizeLogged && actual > 0) {
        mDirectSizeLogged = true;
        ALOGI("direct block size: actual=%lld hint=%u fmt=0x%x", (long long)actual, size,
              mDirectHalFormat);
    }

    const uint64_t id = mNextExternalToken++;
    {
        std::lock_guard<std::mutex> lk(mExternalLock);
        mExternalBlocks[id] = block;
    }
    *token = id;
    return dmabufFd;
}

void RkvdecC2Decoder::freeExternal(uint64_t token) {
    std::lock_guard<std::mutex> lk(mExternalLock);
    mExternalBlocks.erase(token);
}

std::shared_ptr<C2GraphicBlock> RkvdecC2Decoder::takeExternalBlock(uint64_t token) {
    std::lock_guard<std::mutex> lk(mExternalLock);
    auto it = mExternalBlocks.find(token);
    return it == mExternalBlocks.end() ? nullptr : it->second;
}

void RkvdecC2Decoder::finishDirectFrame(uint64_t frameIndex, uint64_t timestamp,
                                        const std::shared_ptr<C2GraphicBlock>& block,
                                        uint32_t width, uint32_t height, uint32_t cropTop) {
    mDirectFrames++;
    finishPendingWork(frameIndex, timestamp, block, width, height, cropTop);
}

int RkvdecC2Decoder::allocDmabuf(uint32_t width, uint32_t height, uint32_t size) {
    if (mDmaHeapFd < 0) {
        mDmaHeapFd = open("/dev/dma_heap/default_cma_region", O_RDONLY | O_CLOEXEC);
        if (mDmaHeapFd < 0) {
            ALOGE("open /dev/dma_heap/default_cma_region failed: %s", strerror(errno));
            return -1;
        }
    }
    DmaHeapAllocationData data = {};
    data.len = size;
    data.fd_flags = O_RDWR | O_CLOEXEC;
    if (ioctl(mDmaHeapFd, kDmaHeapIoctlAlloc, &data) < 0) {
        ALOGE("DMA_HEAP_IOCTL_ALLOC(%u) failed: %s", size, strerror(errno));
        return -1;
    }
    (void)width;
    (void)height;
    return (int)data.fd;
}

c2_status_t RkvdecC2Decoder::createDecoder() {
    destroyDecoder();
    // AFBC 必须走外部 CAPTURE（Surface GraphicBlock）零拷贝；否则退回 NV15/NV12。
    if (mAfbc && !mDirect) {
        ALOGW("AFBC requires debug.rkvdec.c2.direct=1; disabling AFBC");
        mAfbc = false;
        mDirectHalFormat = mMain10 ? kHalPixelFormatNv15 : HAL_PIXEL_FORMAT_YCbCr_420_888;
    }
    // cros-codecs 在创建解码器时读取该变量决定 CAPTURE 覆盖格式（必须在
    // STREAMON 之前）；AFBC 关闭时必须清掉，避免影响其它实例。
    if (mAfbc) {
        setenv("CROS_CODECS_CAPTURE_FOURCC", mMain10 ? "YU10" : "YU08", 1);
    } else {
        unsetenv("CROS_CODECS_CAPTURE_FOURCC");
    }
    mDecoder = rkvdec_create(mIsHevc ? RKVDEC_CODEC_HEVC : RKVDEC_CODEC_H264);
    if (!mDecoder) {
        ALOGE("rkvdec_create failed");
        return C2_NO_MEMORY;
    }
    // capture buffer 由 dma-heap(system) 分配：用户态拿到 cached 映射，
    // 避免 vb2 MMAP 的 non-cacheable 映射（1080p 每帧读 3MB 要 24ms）。
    rkvdec_set_dmabuf_allocator(mDecoder, &RkvdecC2Decoder::AllocDmabufThunk, this);
    if (mDirect) {
        rkvdec_set_external_allocator(mDecoder, &RkvdecC2Decoder::AllocExternalThunk,
                                      &RkvdecC2Decoder::FreeExternalThunk, this);
        ALOGI("zero-copy direct scanout enabled (external C2 blocks, fmt=0x%x, afbc=%d)",
              mDirectHalFormat, mAfbc);
    }
    const int skipVerify = property_get_bool("debug.rkvdec.c2.skip_verify", 0);
    rkvdec_set_skip_verify(mDecoder, skipVerify);
    if (skipVerify) {
        ALOGI("RGA verify disabled by debug.rkvdec.c2.skip_verify");
    }
    // 调试开关：debug.rkvdec.c2.rga=0 强制 CPU 拷贝，用于 RGA/CPU 对照。
    const int rgaDisabled = !property_get_bool("debug.rkvdec.c2.rga", true);
    rkvdec_set_rga_disabled(mDecoder, rgaDisabled);
    if (rgaDisabled) {
        ALOGI("RGA copy disabled by debug.rkvdec.c2.rga");
    }
    if (!mDirect) {
        startCopyWorker();
    }
    return C2_OK;
}

void RkvdecC2Decoder::destroyDecoder() {
    // 拷贝线程持有帧句柄并引用解码器，必须先停。
    stopCopyWorker(/*abort=*/true);
    if (mDecoder) {
        rkvdec_destroy(mDecoder);
        mDecoder = nullptr;
    }
    {
        std::lock_guard<std::mutex> lk(mExternalLock);
        mExternalBlocks.clear();
    }
}

c2_status_t RkvdecC2Decoder::onInit() {
    mSignalledError = false;
    mSignalledEos = false;
    mPending.clear();
    mProfileEnabled = property_get_bool("debug.rkvdec.c2.profile", false);
    mProfileFrames = 0;
    mProfileSubmitNs = 0;
    mProfileNextNs = 0;
    mProfileFetchNs = 0;
    mProfileCopyNs = 0;
    mProfileMapNs = 0;
    mProfileCopyMaxNs = 0;
    mProfileWaitNs = 0;
    mProfileLatencyNs = 0;
    mProfileLatencyMaxNs = 0;
    mOutCount = 0;
    mFinishCount = 0;
    mFinishApplied = 0;
    mDeferCount = 0;
    mProfileWindowStartNs = 0;
    return createDecoder();
}

c2_status_t RkvdecC2Decoder::onStop() {
    destroyDecoder();
    return C2_OK;
}

void RkvdecC2Decoder::onReset() {
    mDstLayout.valid = false;
    destroyDecoder();
    mPending.clear();
    mSignalledError = false;
    mSignalledEos = false;
    createDecoder();
}

void RkvdecC2Decoder::onRelease() {
    destroyDecoder();
}

c2_status_t RkvdecC2Decoder::onFlush_sm() {
    mPending.clear();
    mSignalledError = false;
    mSignalledEos = false;
    return createDecoder();
}

void RkvdecC2Decoder::finishPendingWork(uint64_t frameIndex, uint64_t timestamp,
                                        const std::shared_ptr<C2GraphicBlock>& block,
                                        uint32_t width, uint32_t height, uint32_t cropTop) {
    mFinishCount++;
    if (mProfileEnabled && mFinishCount <= 5) {
        ALOGI("finish idx=%" PRIu64 " ts=%" PRIu64, frameIndex, timestamp);
    }
    (void)width;
    (void)height;
    finish(frameIndex, [this, block, timestamp, width, height, cropTop](const std::unique_ptr<C2Work>& work) {
        mFinishApplied++;
        work->worklets.front()->output.flags = (C2FrameData::flags_t)0;
        work->worklets.front()->output.buffers.clear();
        if (block) {
            // AFBC 帧的 coded 高度比显示高度多出的行在顶部/底部各一半，
            // cropTop 由调用方按 (coded_h - display_h)/2 计算；线性路径为 0。
            C2Rect crop = C2Rect(width, height).at(0, cropTop);
            work->worklets.front()->output.buffers.push_back(
                    C2Buffer::CreateGraphicBuffer(block->share(crop, C2Fence())));
        }
        work->worklets.front()->output.ordinal = work->input.ordinal;
        work->worklets.front()->output.ordinal.timestamp = timestamp;
        work->workletsProcessed = 1u;
    });
}

namespace {

inline uint64_t nowNs() {
    return (uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(
                   std::chrono::steady_clock::now().time_since_epoch())
            .count();
}

}  // namespace

bool RkvdecC2Decoder::buildDstPlanes(const std::shared_ptr<C2GraphicBlock>& block,
                                     C2GraphicView& view, RkvdecPlane* planes) {
    if (view.error() != C2_OK) {
        ALOGE("map output block failed: %d", view.error());
        return false;
    }
    const C2PlanarLayout layout = view.layout();
    uint8_t* const* dst = view.data();
    if (!mLayoutLogged) {
        mLayoutLogged = true;
        const C2PlaneInfo& py = layout.planes[C2PlanarLayout::PLANE_Y];
        const C2PlaneInfo& pu = layout.planes[C2PlanarLayout::PLANE_U];
        const C2PlaneInfo& pv = layout.planes[C2PlanarLayout::PLANE_V];
        ALOGI("dst layout %ux%u type=0x%x planes=%u roots=%u "
              "Y{off=%u row=%d col=%d} U{off=%u row=%d col=%d} V{off=%u row=%d col=%d} "
              "ptr_off{U=%td V=%td}",
              (uint32_t)block->width(), (uint32_t)block->height(), layout.type,
              layout.numPlanes, layout.rootPlanes, py.offset, py.rowInc, py.colInc, pu.offset,
              pu.rowInc, pu.colInc, pv.offset, pv.rowInc, pv.colInc,
              dst[C2PlanarLayout::PLANE_U] - dst[C2PlanarLayout::PLANE_Y],
              dst[C2PlanarLayout::PLANE_V] - dst[C2PlanarLayout::PLANE_Y]);
        native_handle_t* nh = UnwrapNativeCodec2GrallocHandle(block->handle());
        if (nh != nullptr) {
            off_t sizes[4] = {-1, -1, -1, -1};
            for (int i = 0; i < nh->numFds && i < 4; i++) {
                struct stat st;
                if (fstat(nh->data[i], &st) == 0) {
                    sizes[i] = st.st_size;
                }
            }
            ALOGI("dst handle fds=%d ints=%d fd0=%d fd1=%d fd2=%d sizes=%lld,%lld,%lld,%lld",
                  nh->numFds, nh->numInts, nh->numFds > 0 ? nh->data[0] : -1,
                  nh->numFds > 1 ? nh->data[1] : -1, nh->numFds > 2 ? nh->data[2] : -1,
                  (long long)sizes[0], (long long)sizes[1], (long long)sizes[2],
                  (long long)sizes[3]);
            uint32_t w = 0, h = 0, fmt = 0, stride = 0;
            uint64_t usage = 0;
            if (ExtractMetadataFromCodec2GrallocHandle(block->handle(), &w, &h, &fmt, &usage,
                                                       &stride)) {
                ALOGI("dst meta %ux%u fmt=0x%x usage=0x%" PRIx64 " stride=%u", w, h, fmt, usage,
                      stride);
            }
            native_handle_delete(nh);
        } else {
            ALOGI("dst handle is not c2 compatible, allocator=%u", block->getAllocatorId());
        }
    }

    // 直接把解码帧写进 GraphicBlock 的三个平面：不再经过中间的紧凑 NV12 缓冲。
    planes[0] = RkvdecPlane{dst[C2PlanarLayout::PLANE_Y],
                            (uint32_t)layout.planes[C2PlanarLayout::PLANE_Y].rowInc,
                            (uint32_t)layout.planes[C2PlanarLayout::PLANE_Y].colInc, -1, 0};
    planes[1] = RkvdecPlane{dst[C2PlanarLayout::PLANE_U],
                            (uint32_t)layout.planes[C2PlanarLayout::PLANE_U].rowInc,
                            (uint32_t)layout.planes[C2PlanarLayout::PLANE_U].colInc, -1, 0};
    planes[2] = RkvdecPlane{dst[C2PlanarLayout::PLANE_V],
                            (uint32_t)layout.planes[C2PlanarLayout::PLANE_V].rowInc,
                            (uint32_t)layout.planes[C2PlanarLayout::PLANE_V].colInc, -1, 0};

    // minigbm 的 YV12 三个平面 fd 是同一个 bo 的导出，平面偏移由 GetPlaneLayouts
    // 给出（指针差值）。把这些交给 shim，RGA 就能直接把 NV12 写进 GraphicBlock。
    const ptrdiff_t kYU = dst[C2PlanarLayout::PLANE_U] - dst[C2PlanarLayout::PLANE_Y];
    const ptrdiff_t kYV = dst[C2PlanarLayout::PLANE_V] - dst[C2PlanarLayout::PLANE_Y];
    native_handle_t* dstHandle = UnwrapNativeCodec2GrallocHandle(block->handle());
    // cros_gralloc/minigbm 的 YV12：numFds = 3 个平面 + 1 个 metadata fd，
    // 三个平面 fd 是同一个 bo 的导出，所以只需 fd0。单 fd 布局同样安全；
    // 若将来换成“每平面独立 bo”（numFds == 3），偏移公式不再成立，回退 CPU。
    const bool singleBo =
            dstHandle != nullptr && (dstHandle->numFds == 1 || dstHandle->numFds == 4);
    if (singleBo && kYU >= 0 && kYV >= 0) {
        const int dmabufFd = dstHandle->data[0];
        planes[0].fd = dmabufFd;
        planes[1].fd = dmabufFd;
        planes[2].fd = dmabufFd;
        planes[1].offset = (uint32_t)kYU;
        planes[2].offset = (uint32_t)kYV;
    }
    if (dstHandle != nullptr) {
        native_handle_delete(dstHandle);
    }
    return true;
}

bool RkvdecC2Decoder::buildFdPlanes(const std::shared_ptr<C2GraphicBlock>& block,
                                    RkvdecPlane* planes) {
    native_handle_t* nh = UnwrapNativeCodec2GrallocHandle(block->handle());
    if (nh == nullptr) {
        return false;
    }
    // 三个平面必须是同一个 bo 的导出，偏移才能用指针差值表示。
    const bool singleBo = (nh->numFds == 1 || nh->numFds == 4);
    if (!singleBo) {
        native_handle_delete(nh);
        return false;
    }

    const uint32_t w = block->width();
    const uint32_t h = block->height();
    if (!mDstLayout.valid || mDstLayout.width != w || mDstLayout.height != h) {
        // 每种分辨率只 map 一次，取平面几何后缓存；之后每帧只用 fd。
        C2GraphicView view = block->map().get();
        if (view.error() != C2_OK) {
            native_handle_delete(nh);
            return false;
        }
        const C2PlanarLayout layout = view.layout();
        uint8_t* const* dst = view.data();
        const ptrdiff_t kYU =
                dst[C2PlanarLayout::PLANE_U] - dst[C2PlanarLayout::PLANE_Y];
        const ptrdiff_t kYV =
                dst[C2PlanarLayout::PLANE_V] - dst[C2PlanarLayout::PLANE_Y];
        if (kYU < 0 || kYV < 0) {
            native_handle_delete(nh);
            return false;
        }
        const int order[3] = {C2PlanarLayout::PLANE_Y, C2PlanarLayout::PLANE_U,
                              C2PlanarLayout::PLANE_V};
        for (int i = 0; i < 3; i++) {
            mDstLayout.rowInc[i] = (uint32_t)layout.planes[order[i]].rowInc;
            mDstLayout.colInc[i] = (uint32_t)layout.planes[order[i]].colInc;
        }
        mDstLayout.offset[0] = 0;
        mDstLayout.offset[1] = (uint32_t)kYU;
        mDstLayout.offset[2] = (uint32_t)kYV;
        mDstLayout.width = w;
        mDstLayout.height = h;
        mDstLayout.valid = true;
        ALOGI("cached dst layout %ux%u Y{row=%u col=%u} U{off=%u row=%u} V{off=%u row=%u}", w, h,
              mDstLayout.rowInc[0], mDstLayout.colInc[0], mDstLayout.offset[1],
              mDstLayout.rowInc[1], mDstLayout.offset[2], mDstLayout.rowInc[2]);
    }

    const int fd = nh->data[0];
    native_handle_delete(nh);
    for (int i = 0; i < 3; i++) {
        planes[i].data = nullptr;
        planes[i].row_inc = mDstLayout.rowInc[i];
        planes[i].col_inc = mDstLayout.colInc[i];
        planes[i].fd = fd;
        planes[i].offset = mDstLayout.offset[i];
    }
    return true;
}

void RkvdecC2Decoder::startCopyWorker() {
    std::lock_guard<std::mutex> lk(mCopyLock);
    if (mCopyThread.joinable()) {
        return;
    }
    mCopyStop = false;
    mCopyAbort = false;
    mCopyInFlight = 0;
    mCopyQueue.clear();
    mCopyThread = std::thread(&RkvdecC2Decoder::copyWorkerLoop, this);
    ALOGI("async copy worker started");
}

void RkvdecC2Decoder::stopCopyWorker(bool abort) {
    {
        std::lock_guard<std::mutex> lk(mCopyLock);
        if (!mCopyThread.joinable()) {
            return;
        }
        mCopyStop = true;
        mCopyAbort = abort;
        if (abort) {
            for (auto& job : mCopyQueue) {
                if (job.handle != nullptr) {
                    rkvdec_frame_drop(job.handle);
                    job.handle = nullptr;
                }
            }
            mCopyQueue.clear();
            mCopyInFlight = 0;
        }
    }
    mCopyCv.notify_all();
    mCopyIdleCv.notify_all();
    mCopyThread.join();
    {
        std::lock_guard<std::mutex> lk(mCopyLock);
        mCopyStop = false;
        mCopyAbort = false;
        mCopyInFlight = 0;
    }
}

bool RkvdecC2Decoder::enqueueCopy(CopyJob&& job) {
    std::unique_lock<std::mutex> lk(mCopyLock);
    mCopyIdleCv.wait(lk, [this] { return mCopyStop || mCopyInFlight < kMaxCopyInFlight; });
    if (mCopyStop) {
        return false;
    }
    mCopyInFlight++;
    mCopyQueue.push_back(std::move(job));
    mCopyCv.notify_one();
    return true;
}

void RkvdecC2Decoder::waitCopyIdle() {
    std::unique_lock<std::mutex> lk(mCopyLock);
    mCopyIdleCv.wait(lk, [this] { return mCopyStop || mCopyInFlight == 0; });
}

void RkvdecC2Decoder::copyWorkerLoop() {
    bool backendLogged = false;
    for (;;) {
        CopyJob job;
        {
            std::unique_lock<std::mutex> lk(mCopyLock);
            mCopyCv.wait(lk, [this] { return mCopyStop || !mCopyQueue.empty(); });
            if (mCopyStop) {
                break;
            }
            job = std::move(mCopyQueue.front());
            mCopyQueue.pop_front();
        }

        const uint64_t t0 = mProfileEnabled ? nowNs() : 0;
        RkvdecPlane planes[3];
        int rc = RKVDEC_ERROR;
        if (buildFdPlanes(job.block, planes)) {
            // RGA 只需要 fd + 偏移 + stride，不需要把 12MB 映射到 CPU。
            rc = rkvdec_frame_copy(mDecoder, job.handle, planes, 3);
            if (rc == RKVDEC_NEED_CPU) {
                // 首帧校准或 RGA 不可用：这时才 map 目标块。
                const uint64_t tm0 = mProfileEnabled ? nowNs() : 0;
                C2GraphicView view = job.block->map().get();
                if (mProfileEnabled) {
                    mProfileMapNs.fetch_add(nowNs() - tm0, std::memory_order_relaxed);
                }
                if (buildDstPlanes(job.block, view, planes)) {
                    rc = rkvdec_frame_copy(mDecoder, job.handle, planes, 3);
                } else {
                    ALOGE("unsupported output block layout");
                    rkvdec_frame_drop(job.handle);
                    rc = RKVDEC_ERROR;
                }
            }
        } else {
            const uint64_t tm0 = mProfileEnabled ? nowNs() : 0;
            C2GraphicView view = job.block->map().get();
            if (mProfileEnabled) {
                mProfileMapNs.fetch_add(nowNs() - tm0, std::memory_order_relaxed);
            }
            if (buildDstPlanes(job.block, view, planes)) {
                rc = rkvdec_frame_copy(mDecoder, job.handle, planes, 3);
            } else {
                ALOGE("unsupported output block layout");
                rkvdec_frame_drop(job.handle);
                rc = RKVDEC_ERROR;
            }
        }
        job.handle = nullptr;  // 所有权已转交给 shim
        if (mProfileEnabled) {
            const uint64_t copyNs = nowNs() - t0;
            mProfileCopyNs.fetch_add(copyNs, std::memory_order_relaxed);
            uint64_t cur = mProfileCopyMaxNs.load(std::memory_order_relaxed);
            while (cur < copyNs &&
                   !mProfileCopyMaxNs.compare_exchange_weak(cur, copyNs,
                                                            std::memory_order_relaxed)) {
            }
        }

        if (!backendLogged) {
            backendLogged = true;
            uint32_t d[24] = {};
            rkvdec_get_rga_debug(mDecoder, d);
            ALOGI("copy backend: %s (rga status %d) "
                  "try1{y_mism=%d uv_mism=%d ysrc=0x%02x ydst=0x%02x src=%02x/%02x "
                  "p1=%02x p2=%02x fdmapped=%d fd=%02x/%02x/%02x} "
                  "try2{y_mism=%d uv_mism=%d ysrc=0x%02x ydst=0x%02x src=%02x/%02x "
                  "p1=%02x p2=%02x fdmapped=%d fd=%02x/%02x/%02x}",
                  rkvdec_copy_backend(mDecoder) == 1   ? "RGA"
                  : rkvdec_copy_backend(mDecoder) == 2 ? "CPU-NV15"
                                                       : "CPU",
                  rkvdec_get_rga_status(mDecoder), (int)d[0], (int)d[1], d[6], d[7], d[2], d[3],
                  d[4], d[5], (int)d[11], d[8], d[9], d[10], (int)d[12], (int)d[13], d[18],
                  d[19], d[14], d[15], d[16], d[17], (int)d[23], d[20], d[21], d[22]);
        }

        if (rc != RKVDEC_OK) {
            ALOGE("rkvdec_frame_copy failed: %d (idx=%" PRIu64 ")", rc, job.frameIndex);
        }

        if (job.currentWork) {
            // process() 返回之后 work 才进入 pending 表；小分辨率下拷贝可能
            // 只花几十微秒，这里补一个安全余量，避免 finish() 找不到 work。
            constexpr uint64_t kMinAgeNs = 2ull * 1000 * 1000;
            const uint64_t age = nowNs() - job.enqueueNs;
            if (age < kMinAgeNs) {
                std::this_thread::sleep_for(std::chrono::nanoseconds(kMinAgeNs - age));
            }
        }

        bool abort;
        {
            std::lock_guard<std::mutex> lk(mCopyLock);
            abort = mCopyAbort;
            if (mCopyInFlight > 0) {
                mCopyInFlight--;
            }
            mCopyIdleCv.notify_all();
        }

        if (abort) {
            continue;
        }
        if (rc != RKVDEC_OK) {
            finish(job.frameIndex, [](const std::unique_ptr<C2Work>& work) {
                work->result = C2_CORRUPTED;
                work->workletsProcessed = 1u;
            });
            continue;
        }
        finishPendingWork(job.frameIndex, job.timestamp, job.block, job.width, job.height, 0);
    }
}

void RkvdecC2Decoder::pumpOutput(const std::shared_ptr<C2BlockPool>& pool) {
    if (!mDecoder || !pool) {
        return;
    }
    mPool = pool;

    for (;;) {
        RkvdecFrameInfo info;
        const uint64_t tNext0 = mProfileEnabled ? nowNs() : 0;
        int rc = rkvdec_next_frame(mDecoder, &info);
        const uint64_t tNext1 = mProfileEnabled ? nowNs() : 0;
        if (rc == RKVDEC_TRY_AGAIN) {
            break;
        }
        if (rc != RKVDEC_OK) {
            ALOGE("rkvdec_next_frame failed: %d", rc);
            mSignalledError = true;
            break;
        }
        // NV12（8bit）与 NV15（HEVC Main10，4×10bit 打包成 5 字节）。
        // 两者都由 shim 落到 YV12 输出；NV15 只取高 8 位，不走 RGA。
        const uint32_t fourccNv12 = (uint32_t)('N' | ('V' << 8) | ('1' << 16) | ('2' << 24));
        const uint32_t fourccNv15 = (uint32_t)('N' | ('V' << 8) | ('1' << 16) | ('5' << 24));
        const uint32_t fourccYu08 = (uint32_t)('Y' | ('U' << 8) | ('0' << 16) | ('8' << 24));
        const uint32_t fourccYu10 = (uint32_t)('Y' | ('U' << 8) | ('1' << 16) | ('0' << 24));
        const bool afbcFrame = info.fourcc == fourccYu08 || info.fourcc == fourccYu10;
        if (afbcFrame != mAfbc) {
            ALOGE("output fourcc 0x%x unexpected (afbc=%d)", info.fourcc, mAfbc);
            rkvdec_drop_frame(mDecoder);
            mSignalledError = true;
            break;
        }
        if (!afbcFrame && info.fourcc != fourccNv12 && info.fourcc != fourccNv15) {
            ALOGE("unsupported output fourcc 0x%x", info.fourcc);
            rkvdec_drop_frame(mDecoder);
            mSignalledError = true;
            break;
        }

        // AFBC 的 coded 高度比显示高度多出的行上下各一半（1088/1080 → 4）。
        const uint32_t cropTop =
                afbcFrame && info.coded_height > info.height
                        ? (info.coded_height - info.height) / 2
                        : 0;

        // Phase 2 零拷贝：CAPTURE 块就是 Surface 的 GraphicBlock，直接交付。
        if (mDirect && info.buffer_token != 0) {
            auto it = mPending.find(info.timestamp);
            if (it == mPending.end()) {
                ALOGW("no pending work for direct timestamp %" PRIu64, info.timestamp);
                rkvdec_drop_frame(mDecoder);
                continue;
            }
            PendingWork pending = it->second;
            mPending.erase(it);
            std::shared_ptr<C2GraphicBlock> block = takeExternalBlock(info.buffer_token);
            if (!block) {
                ALOGE("direct frame token %" PRIu64 " has no block", info.buffer_token);
                rkvdec_drop_frame(mDecoder);
                mSignalledError = true;
                break;
            }
            if (!mDirectLayoutLogged) {
                mDirectLayoutLogged = true;
                ALOGI("direct frame layout: bytesperline=%u coded_height=%u block=%ux%u",
                      info.bytesperline, info.coded_height, (uint32_t)block->width(),
                      (uint32_t)block->height());
            }
            if (afbcFrame && mDirectFrames == 0) {
                ALOGI("afbc direct frame: %ux%u cropTop=%u block=%ux%u fourcc=0x%x",
                      info.width, info.height, cropTop, (uint32_t)block->width(),
                      (uint32_t)block->height(), info.fourcc);
            }
            // 释放解码器的显示引用；DPB 若仍引用同一缓冲，free 回调不会触发。
            rkvdec_drop_frame(mDecoder);
            finishDirectFrame(pending.frameIndex, info.timestamp, block, info.width, info.height,
                              cropTop);
            if (mProfileEnabled) {
                mProfileFrames++;
                mOutCount++;
                mProfileNextNs += tNext1 - tNext0;
                mProfileWaitNs += info.wait_ns;
                const uint64_t latency = nowNs() - pending.enqueueNs;
                mProfileLatencyNs += latency;
                if (latency > mProfileLatencyMaxNs) {
                    mProfileLatencyMaxNs = latency;
                }
                const uint64_t now = nowNs();
                if (mProfileWindowStartNs == 0) {
                    mProfileWindowStartNs = now;
                } else if (mProfileFrames % 60 == 0) {
                    const double n = (double)mProfileFrames;
                    const double fps = n * 1e9 / (double)(now - mProfileWindowStartNs);
                    uint64_t queueDecodeNs = 0;
                    uint64_t queuePumpNs = 0;
                    rkvdec_get_queue_timing(mDecoder, &queueDecodeNs, &queuePumpNs);
                    rkvdec_reset_queue_timing(mDecoder);
                    ALOGI("profile direct %ux%u fmt=0x%x frames=%" PRIu64
                          " fps=%.1f submit=%.2fms pump=%.2fms next=%.2fms wait=%.2fms "
                          "latency=%.2f/%.2fms",
                          info.width, info.height, info.fourcc, mProfileFrames, fps,
                          (double)queueDecodeNs / n / 1e6, (double)queuePumpNs / n / 1e6,
                          (double)mProfileNextNs / n / 1e6, (double)mProfileWaitNs / n / 1e6,
                          (double)mProfileLatencyNs / n / 1e6,
                          (double)mProfileLatencyMaxNs / 1e6);
                    mProfileFrames = 0;
                    mProfileNextNs = 0;
                    mProfileWaitNs = 0;
                    mProfileLatencyNs = 0;
                    mProfileLatencyMaxNs = 0;
                    mProfileWindowStartNs = now;
                }
            }
            continue;
        }

        if (mDirect) {
            ALOGE("direct mode but frame has no external token (fourcc=0x%x)", info.fourcc);
            rkvdec_drop_frame(mDecoder);
            mSignalledError = true;
            break;
        }

        std::shared_ptr<C2GraphicBlock> block;
        C2MemoryUsage usage = {C2MemoryUsage::CPU_READ, C2MemoryUsage::CPU_WRITE};
        c2_status_t err = pool->fetchGraphicBlock(info.width, info.height, HAL_PIXEL_FORMAT_YV12,
                                                  usage, &block);
        const uint64_t tFetch1 = mProfileEnabled ? nowNs() : 0;
        if (err != C2_OK || !block) {
            ALOGE("fetchGraphicBlock(%ux%u) failed: %d", info.width, info.height, err);
            rkvdec_drop_frame(mDecoder);
            mSignalledError = true;
            break;
        }

        const uint32_t w = info.width;
        const uint32_t h = info.height;

        auto it = mPending.find(info.timestamp);
        if (it == mPending.end()) {
            ALOGW("no pending work for timestamp %" PRIu64, info.timestamp);
            rkvdec_drop_frame(mDecoder);
            continue;
        }
        PendingWork pending = it->second;
        mPending.erase(it);

        // 帧从解码器移出，拷贝在 worker 线程完成：解码线程立刻回去解下一帧。
        RkvdecFrameHandle* handle = nullptr;
        const int takeRc = rkvdec_take_frame(mDecoder, &handle);
        if (takeRc != RKVDEC_OK) {
            ALOGE("rkvdec_take_frame failed: %d", takeRc);
            rkvdec_drop_frame(mDecoder);
            mSignalledError = true;
            break;
        }
        CopyJob job;
        job.handle = handle;
        job.block = block;
        job.width = w;
        job.height = h;
        job.frameIndex = pending.frameIndex;
        job.timestamp = info.timestamp;
        job.currentWork = (pending.frameIndex == mCurrentIndex);
        job.enqueueNs = nowNs();
        if (!enqueueCopy(std::move(job))) {
            // 线程正在停止：句柄尚未被消费，必须显式释放。
            rkvdec_frame_drop(handle);
            break;
        }

        if (mProfileEnabled) {
            mProfileFrames++;
            mProfileNextNs += tNext1 - tNext0;
            mProfileWaitNs += info.wait_ns;
            mProfileFetchNs += tFetch1 - tNext1;
            const uint64_t now = nowNs();
            if (mProfileWindowStartNs == 0) {
                mProfileWindowStartNs = now;
            } else if (mProfileFrames % 60 == 0) {
                const double n = (double)mProfileFrames;
                const double fps = n * 1e9 / (double)(now - mProfileWindowStartNs);
                uint64_t queueDecodeNs = 0;
                uint64_t queuePumpNs = 0;
                rkvdec_get_queue_timing(mDecoder, &queueDecodeNs, &queuePumpNs);
                rkvdec_reset_queue_timing(mDecoder);
                const uint64_t allocs = rkvdec_get_alloc_count(mDecoder);
                uint64_t rt[4] = {};
                rkvdec_get_rga_timing(mDecoder, rt);
                uint64_t rtm[4] = {};
                rkvdec_get_rga_timing_max(mDecoder, rtm);
                uint64_t slots[4] = {};
                rkvdec_get_rga_slot_stats(mDecoder, slots);
                const double copyMs = (double)mProfileCopyNs.exchange(0) / n / 1e6;
                const double mapMs = (double)mProfileMapNs.exchange(0) / n / 1e6;
                const double copyMaxMs =
                        (double)mProfileCopyMaxNs.exchange(0) / 1e6;
                ALOGI("profile %ux%u frames=%" PRIu64 " fps=%.1f allocs=%" PRIu64
                      " submit=%.2fms pend=%.2fms pump=%.2fms next=%.2fms wait=%.2fms "
                      "fetch=%.2fms copy=%.2f/%.2fms map=%.2fms "
                      "rga{qb_src=%.2f/%.2f qb_dst=%.2f/%.2f wait=%.2f/%.2f "
                      "back=%.2fms} slots{s=%" PRIu64 "/%" PRIu64 " d=%" PRIu64 "/%" PRIu64 "}",
                      w, h, mProfileFrames, fps, allocs, (double)mProfileSubmitNs / n / 1e6,
                      (double)queueDecodeNs / n / 1e6, (double)queuePumpNs / n / 1e6,
                      (double)mProfileNextNs / n / 1e6, (double)mProfileWaitNs / n / 1e6,
                      (double)mProfileFetchNs / n / 1e6, copyMs, copyMaxMs, mapMs,
                      (double)rt[0] / n / 1e6, (double)rtm[0] / 1e6,
                      (double)rt[1] / n / 1e6, (double)rtm[1] / 1e6,
                      (double)rt[2] / n / 1e6, (double)rtm[2] / 1e6,
                      (double)rt[3] / n / 1e6, slots[0], slots[1], slots[2], slots[3]);
                mProfileFrames = 0;
                mProfileSubmitNs = 0;
                mProfileNextNs = 0;
                mProfileFetchNs = 0;
                mProfileWaitNs = 0;
                mProfileWindowStartNs = now;
            }
        }

        if (mProfileEnabled) {
            mOutCount++;
            if (mOutCount % 30 == 0) {
                ALOGI("output frames=%" PRIu64 " finish=%" PRIu64
                      " applied=%" PRIu64 " deferred=%" PRIu64 " pending=%zu",
                      mOutCount, mFinishCount, mFinishApplied, mDeferCount, mPending.size());
            }
        }
    }
}

void RkvdecC2Decoder::process(const std::unique_ptr<C2Work>& work,
                              const std::shared_ptr<C2BlockPool>& pool) {
    work->result = C2_OK;
    work->workletsProcessed = 0u;
    work->worklets.front()->output.flags = work->input.flags;
    // direct 模式下 allocator 在 rkvdec_queue() 内部取块，必须先有 pool。
    if (pool) {
        mPool = pool;
    }

    if (mSignalledError) {
        work->result = C2_CORRUPTED;
        work->workletsProcessed = 1u;
        return;
    }

    const uint64_t frameIndex = work->input.ordinal.frameIndex.peeku();
    const uint64_t timestamp = work->input.ordinal.timestamp.peeku();
    const bool eos = (work->input.flags & C2FrameData::FLAG_END_OF_STREAM) != 0;
    const bool codecConfig = (work->input.flags & C2FrameData::FLAG_CODEC_CONFIG) != 0;
    mCurrentIndex = frameIndex;
    mCurrentEos = eos;
    if (mProfileEnabled) {
        ALOGI("process enter idx=%" PRIu64 " ts=%" PRIu64 " eos=%d cc=%d bufs=%zu",
              frameIndex, timestamp, eos, codecConfig, work->input.buffers.size());
    }

    size_t inSize = 0;
    const uint8_t* inData = nullptr;
    std::unique_ptr<C2ReadView> rView;
    if (!work->input.buffers.empty()) {
        rView = std::make_unique<C2ReadView>(
                work->input.buffers[0]->data().linearBlocks().front().map().get());
        if (rView->error() != C2_OK) {
            ALOGE("input map failed: %d", rView->error());
            work->result = C2_CORRUPTED;
            work->workletsProcessed = 1u;
            return;
        }
        inSize = rView->capacity();
        inData = rView->data();
    }
    if (mProfileEnabled) {
        ALOGI("process input size=%zu mapped=%d", inSize, inData != nullptr);
    }

    if (inSize >= kMinInputBytes && inData) {
        const uint64_t tSubmit0 = mProfileEnabled ? nowNs() : 0;
        int rc = rkvdec_queue(mDecoder, inData, inSize, timestamp);
        if (mProfileEnabled) {
            mProfileSubmitNs += nowNs() - tSubmit0;
            ALOGI("process queue rc=%d size=%zu", rc, inSize);
        }
        if (rc != RKVDEC_OK) {
            ALOGE("rkvdec_queue failed: %d", rc);
            mSignalledError = true;
            work->result = C2_CORRUPTED;
            work->workletsProcessed = 1u;
            return;
        }
    }

    if (codecConfig) {
        // CSD 帧只用来把 SPS/PPS 交给解码器，本身不产生输出帧。
        //
        // 关键是不能把它登记进 mPending：CSD 的 timestamp 往往和首帧相同
        // （都是 0），按 timestamp 索引会把首帧的条目覆盖掉，那个 work
        // 就永远完不成，CCodec 的输出队列停在那里——表现为只显示 1~2 帧
        // 后卡住，但组件仍在继续解码（finish/applied 一路增长）。
        work->worklets.front()->output.flags = (C2FrameData::flags_t)0;
        work->worklets.front()->output.buffers.clear();
        work->worklets.front()->output.ordinal = work->input.ordinal;
        work->workletsProcessed = 1u;
        return;
    }

    if (mProfileEnabled && mPending.find(timestamp) != mPending.end()) {
        ALOGW("duplicate pending timestamp %" PRIu64, timestamp);
    }
    // 不覆盖：重复 timestamp 的 work 也要保留，否则先登记的 work 永远
    // 等不到输出，CCodec 输出队列会停住。
    mPending.emplace(timestamp, PendingWork{frameIndex, eos, nowNs()});

    pumpOutput(pool);

    if (eos) {
        int rc = rkvdec_flush(mDecoder);
        if (rc == RKVDEC_ERROR) {
            ALOGE("rkvdec_flush failed");
            mSignalledError = true;
            work->result = C2_CORRUPTED;
            work->workletsProcessed = 1u;
            return;
        }
        pumpOutput(pool);
        // 流结束：等拷贝线程把前面所有帧都交付，再交 EOS worklet，
        // 保证 EOS 一定排在最后一帧之后。
        waitCopyIdle();
        // multimap::erase(key) 会删掉所有同 timestamp 的 work，这里只删
        // EOS work 自己那一个。
        auto eos_it = mPending.find(timestamp);
        if (eos_it != mPending.end())
            mPending.erase(eos_it);
        work->worklets.front()->output.flags = C2FrameData::FLAG_END_OF_STREAM;
        work->worklets.front()->output.buffers.clear();
        work->worklets.front()->output.ordinal = work->input.ordinal;
        work->workletsProcessed = 1u;
        mSignalledEos = true;
        return;
    }

    // 非 EOS：输出块已经交给拷贝线程，work 保持 pending，
    // 由拷贝线程完成后调用 finish() 交付（与这里的 process() 解耦）。
    if (mProfileEnabled && mDeferCount < 5) {
        ALOGI("defer idx=%" PRIu64 " ts=%" PRIu64, frameIndex, timestamp);
    }
    mDeferCount++;
}

c2_status_t RkvdecC2Decoder::drain(uint32_t drainMode,
                                   const std::shared_ptr<C2BlockPool>& pool) {
    if (drainMode == NO_DRAIN) {
        return C2_OK;
    }
    if (!mDecoder) {
        return C2_BAD_STATE;
    }
    int rc = rkvdec_flush(mDecoder);
    if (rc == RKVDEC_ERROR) {
        return C2_CORRUPTED;
    }
    pumpOutput(pool);
    // drain 的语义是"所有待输出帧都已交付"，所以要等拷贝线程排空。
    waitCopyIdle();
    return C2_OK;
}

namespace {

class RkvdecC2DecoderFactory : public C2ComponentFactory {
public:
    RkvdecC2DecoderFactory(const std::string& name,
                           std::shared_ptr<C2ReflectorHelper> helper, bool hevc,
                           bool main10)
        : mName(name), mHelper(std::move(helper)), mHevc(hevc), mMain10(main10) {}

    c2_status_t createComponent(c2_node_id_t id,
                                std::shared_ptr<C2Component>* const component,
                                std::function<void(C2Component*)> deleter) override {
        *component = std::shared_ptr<C2Component>(
                new RkvdecC2Decoder(mName.c_str(), id,
                                    std::make_shared<RkvdecC2Decoder::IntfImpl>(
                                            mHelper, mName.c_str(), mHevc, mMain10)),
                deleter);
        return C2_OK;
    }

    c2_status_t createInterface(c2_node_id_t id,
                                std::shared_ptr<C2ComponentInterface>* const intf,
                                std::function<void(C2ComponentInterface*)> deleter) override {
        *intf = std::shared_ptr<C2ComponentInterface>(
                new SimpleInterface<RkvdecC2Decoder::IntfImpl>(
                        mName.c_str(), id,
                        std::make_shared<RkvdecC2Decoder::IntfImpl>(
                                mHelper, mName.c_str(), mHevc, mMain10)),
                deleter);
        return C2_OK;
    }

    virtual ~RkvdecC2DecoderFactory() override = default;

private:
    std::string mName;
    std::shared_ptr<C2ReflectorHelper> mHelper;
    bool mHevc;
    bool mMain10;
};

}  // namespace

std::unique_ptr<C2ComponentFactory> CreateRkvdecAvcDecoderFactory(
        const std::string& name, std::shared_ptr<C2ReflectorHelper> helper) {
    return std::make_unique<RkvdecC2DecoderFactory>(name, std::move(helper), false, false);
}

std::unique_ptr<C2ComponentFactory> CreateRkvdecHevcDecoderFactory(
        const std::string& name, std::shared_ptr<C2ReflectorHelper> helper) {
    return std::make_unique<RkvdecC2DecoderFactory>(name, std::move(helper), true, false);
}

std::unique_ptr<C2ComponentFactory> CreateRkvdecHevcMain10DecoderFactory(
        const std::string& name, std::shared_ptr<C2ReflectorHelper> helper) {
    return std::make_unique<RkvdecC2DecoderFactory>(name, std::move(helper), true, true);
}

}  // namespace android
