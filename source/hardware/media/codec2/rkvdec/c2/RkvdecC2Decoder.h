// Copyright 2026 6xyun
//
// c2.rkvdec.avc.decoder / c2.rkvdec.hevc.decoder
// 基于 cros-codecs stateless V4L2 后端（rkvdec）的 Codec2 解码组件。

#ifndef RKVDEC_C2_DECODER_H_
#define RKVDEC_C2_DECODER_H_

#include <SimpleC2Component.h>
#include <util/C2InterfaceHelper.h>

#include <atomic>
#include <condition_variable>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

// 只保存指针，具体定义在 RkvdecC2Decoder.cpp 中引入，避免把 shim 的
// 私有头文件暴露给 service.cpp。
struct RkvdecDecoder;
struct RkvdecFrameHandle;
struct RkvdecPlane;

namespace android {

class RkvdecC2Decoder : public SimpleC2Component {
public:
    class IntfImpl;

    RkvdecC2Decoder(const char* name, c2_node_id_t id,
                    const std::shared_ptr<IntfImpl>& intfImpl);
    virtual ~RkvdecC2Decoder();

    // From SimpleC2Component
    c2_status_t onInit() override;
    c2_status_t onStop() override;
    void onReset() override;
    void onRelease() override;
    c2_status_t onFlush_sm() override;
    void process(const std::unique_ptr<C2Work>& work,
                 const std::shared_ptr<C2BlockPool>& pool) override;
    c2_status_t drain(uint32_t drainMode, const std::shared_ptr<C2BlockPool>& pool) override;

private:
    struct PendingWork {
        uint64_t frameIndex;
        bool eos;
        uint64_t enqueueNs;  // 提交时间，用于统计端到端解码时延
    };

    c2_status_t createDecoder();
    void destroyDecoder();
    void pumpOutput(const std::shared_ptr<C2BlockPool>& pool);

    // 异步拷贝：解码线程只负责取帧和取输出块，RGA/CPU 拷贝在独立线程完成，
    // 与下一帧的解码并行。job 持有帧句柄和 GraphicBlock 直到拷贝结束。
    struct CopyJob {
        RkvdecFrameHandle* handle;
        std::shared_ptr<C2GraphicBlock> block;
        uint32_t width;
        uint32_t height;
        uint64_t frameIndex;
        uint64_t timestamp;
        // 该 job 是否属于当前 process() 提交的 work：SimpleC2Component 要等
        // process() 返回后才把 work 放进 pending 表，拷贝太快时留一点余量。
        bool currentWork;
        uint64_t enqueueNs;
    };
    void startCopyWorker();
    void stopCopyWorker(bool abort);
    void copyWorkerLoop();
    bool enqueueCopy(CopyJob&& job);
    void waitCopyIdle();
    // |view| 必须由调用方持有到拷贝结束：C2GraphicView 内部持有映射的
    // shared_ptr，view 一析构映射就释放，平面指针会变成野指针。
    bool buildDstPlanes(const std::shared_ptr<C2GraphicBlock>& block, C2GraphicView& view,
                        RkvdecPlane* planes);
    // 只用 gralloc fd + 缓存的平面布局组 planes（data = nullptr），供 RGA 使用；
    // 返回 false 表示布局未知/不支持，需要走 map 路径。
    bool buildFdPlanes(const std::shared_ptr<C2GraphicBlock>& block, RkvdecPlane* planes);

    // 同一分辨率下输出池的平面布局一致，缓存一次即可，避免每帧 map 12MB。
    struct DstLayout {
        bool valid = false;
        uint32_t width = 0;
        uint32_t height = 0;
        uint32_t rowInc[3] = {};
        uint32_t colInc[3] = {};
        uint32_t offset[3] = {};
    };
    void finishPendingWork(uint64_t frameIndex, uint64_t timestamp,
                           const std::shared_ptr<C2GraphicBlock>& block, uint32_t width,
                           uint32_t height, uint32_t cropTop);

    DstLayout mDstLayout;
    std::shared_ptr<IntfImpl> mIntf;
    RkvdecDecoder* mDecoder;
    bool mIsHevc;
    bool mMain10;
    // 解码 AFBC 输出（debug.rkvdec.c2.afbc）：C2 直接申请 YU08/YU10 的
    // Surface GraphicBlock，按 crop 交付，不经过 RGA/CPU。
    bool mAfbc;
    uint32_t mDirectHalFormat;
    bool mSignalledError;
    bool mSignalledEos;

    std::shared_ptr<C2BlockPool> mPool;
    // timestamp -> work。必须允许重复 timestamp：播放器/容器时间戳可能
    // 重复，用 map 会让后一个 work 覆盖前一个，被覆盖的 work 永不完成，
    // CCodec 输出队列停住（表现为画面卡死、音频继续）。multimap 对等价
    // key 保持插入顺序，输出时 find() 取最早登记的那个。
    std::multimap<uint64_t, PendingWork> mPending;

    uint64_t mCurrentIndex;
    bool mCurrentEos;

    // 每阶段耗时统计，只在 debug.rkvdec.c2.profile=1 时开启。
    // 用来定位 1080p 下的 CPU 瓶颈（dequeue 里的 mmap、取块、YUV 拷贝）。
    bool mProfileEnabled;
    uint64_t mProfileFrames;
    uint64_t mProfileSubmitNs;
    uint64_t mProfileNextNs;
    uint64_t mProfileFetchNs;
    std::atomic<uint64_t> mProfileCopyNs;  // 由拷贝线程累加
    std::atomic<uint64_t> mProfileMapNs;   // 目标块 map + 平面布局
    std::atomic<uint64_t> mProfileCopyMaxNs;  // 单帧拷贝耗时的最大值
    uint64_t mProfileWaitNs;
    // 直出路径的端到端解码时延（提交 work -> 交付 Surface 块）。
    uint64_t mProfileLatencyNs;
    uint64_t mProfileLatencyMaxNs;
    // 输出侧计数：出帧 / 异步完成 / 未能立即出帧的 work。
    uint64_t mOutCount;
    uint64_t mFinishCount;   // finish() 调用次数
    uint64_t mFinishApplied; // finish() 回调真正执行的次数
    uint64_t mDeferCount;
    uint64_t mProfileWindowStartNs;

    // 输出 GraphicBlock 的平面布局只打印一次，用于确认 RGA 能否直接写入。
    bool mLayoutLogged;
    bool mBackendLogged;

    // 异步拷贝线程状态。
    std::thread mCopyThread;
    std::mutex mCopyLock;
    std::condition_variable mCopyCv;      // 有新 job 或需要停止
    std::condition_variable mCopyIdleCv;  // job 完成、可入队
    std::deque<CopyJob> mCopyQueue;
    size_t mCopyInFlight;  // 已入队 + 正在处理（背压用）
    bool mCopyStop;        // 停止线程
    bool mCopyAbort;       // 丢弃结果（flush/reset）
    // 在途 job 上限：2 帧足够覆盖 RGA 与解码的重叠，又不会把解码池吃空。
    static constexpr size_t kMaxCopyInFlight = 3;

    // /dev/dma_heap/system 的 fd，用于给解码器分配 capture buffer。
    int mDmaHeapFd;
    static int AllocDmabufThunk(void* user, uint32_t width, uint32_t height, uint32_t size);
    int allocDmabuf(uint32_t width, uint32_t height, uint32_t size);

    // Phase 2：NV15 零拷贝直出。开启时 C2 把 Surface GraphicBlock 的 dma-buf
    // 直接交给解码器作为 CAPTURE，并按 token 保持块的持有权直到解码器释放。
    bool mDirect;
    std::mutex mExternalLock;
    std::map<uint64_t, std::shared_ptr<C2GraphicBlock>> mExternalBlocks;
    uint64_t mNextExternalToken;
    std::atomic<uint64_t> mDirectFrames;
    bool mDirectSizeLogged;
    bool mDirectLayoutLogged;
    static int AllocExternalThunk(void* user, uint32_t width, uint32_t height, uint32_t size,
                                  uint64_t* token);
    static void FreeExternalThunk(void* user, uint64_t token);
    int allocExternal(uint32_t width, uint32_t height, uint32_t size, uint64_t* token);
    void freeExternal(uint64_t token);
    std::shared_ptr<C2GraphicBlock> takeExternalBlock(uint64_t token);
    void finishDirectFrame(uint64_t frameIndex, uint64_t timestamp,
                           const std::shared_ptr<C2GraphicBlock>& block, uint32_t width,
                           uint32_t height, uint32_t cropTop);

    RkvdecC2Decoder(const RkvdecC2Decoder&) = delete;
    RkvdecC2Decoder& operator=(const RkvdecC2Decoder&) = delete;
};

// C2ComponentFactory 工厂入口（供 ComponentStore::Builder 使用）。
std::unique_ptr<C2ComponentFactory> CreateRkvdecAvcDecoderFactory(
        const std::string& name, std::shared_ptr<C2ReflectorHelper> helper);
std::unique_ptr<C2ComponentFactory> CreateRkvdecHevcDecoderFactory(
        const std::string& name, std::shared_ptr<C2ReflectorHelper> helper);
std::unique_ptr<C2ComponentFactory> CreateRkvdecHevcMain10DecoderFactory(
        const std::string& name, std::shared_ptr<C2ReflectorHelper> helper);

}  // namespace android

#endif  // RKVDEC_C2_DECODER_H_
