// Copyright 2026 6xyun
#ifndef RKVDEC_SHIM_H
#define RKVDEC_SHIM_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define RKVDEC_CODEC_H264 0
#define RKVDEC_CODEC_HEVC 1

/* 返回码 */
#define RKVDEC_OK 0
#define RKVDEC_TRY_AGAIN 1
/* RGA 不可用且没有 CPU 映射：保留帧句柄，map 目标块后再次调用 frame_copy。 */
#define RKVDEC_NEED_CPU 2
#define RKVDEC_ERROR (-1)

typedef struct RkvdecDecoder RkvdecDecoder;

typedef struct RkvdecFrameInfo {
    uint32_t width;
    uint32_t height;
    uint32_t fourcc; /* 驱动实际输出格式，8bit 为 'NV12' */
    uint64_t timestamp;
    uint64_t wait_ns; /* 推进解码 + 等硬件的耗时 */
    /* 该帧底层 dma-buf fd（借用，有效期到 rkvdec_drop_frame/frame_copy），
     * 用于把解码结果直接交给 KMS/HWC 验证零拷贝直出。 */
    int32_t dmabuf_fd;
    /* 外部 CAPTURE 缓冲的 token（由 RkvdecExternalAlloc 返回）。
     * 0 表示该帧来自内部分配（dma-heap），需要走拷贝路径。 */
    uint64_t buffer_token;
    /* 驱动 CAPTURE 平面的真实布局（调试用）。 */
    uint32_t bytesperline;
    uint32_t coded_height;
} RkvdecFrameInfo;

/*
 * 目标平面（YV12 的 Y / U / V）。row_inc 为行距，col_inc 为列步长。
 *
 * fd >= 0 时表示该平面所属的 dmabuf（minigbm 的三个平面 fd 指向同一个
 * bo），offset 是平面在 fd 内的偏移。此时 shim 会优先用 RGA 硬件直接
 * 写入；fd < 0 或布局不符合预期时回退 CPU 拷贝。
 */
typedef struct RkvdecPlane {
    uint8_t* data;
    uint32_t row_inc;
    uint32_t col_inc;
    int32_t fd;
    uint32_t offset;
} RkvdecPlane;

/* 创建解码器；失败返回 NULL。 */
RkvdecDecoder* rkvdec_create(uint32_t codec);

/*
 * dma-buf 分配回调：为解码器分配一块 CPU 可读的 buffer（驱动写、CPU 读）。
 * 返回 fd（所有权交给解码器），失败返回负数。
 * 必须在提交码流之前注册；不注册则解码器无法工作。
 */
typedef int (*RkvdecDmabufAlloc)(void* user, uint32_t width, uint32_t height, uint32_t size);
void rkvdec_set_dmabuf_allocator(RkvdecDecoder* decoder, RkvdecDmabufAlloc alloc, void* user);

/*
 * 外部 CAPTURE 缓冲（零拷贝路径）。
 *
 * alloc 返回一个 dma-buf fd 和唯一 token；解码器在不再引用该缓冲时调用
 * free(user, token)。调用方（C2）必须在 free 之前保持 GraphicBlock 存活。
 * 外部 alloc 失败时解码器回退到 rkvdec_set_dmabuf_allocator() 的内部路径。
 */
typedef int (*RkvdecExternalAlloc)(void* user, uint32_t width, uint32_t height, uint32_t size,
                                   uint64_t* token);
typedef void (*RkvdecExternalFree)(void* user, uint64_t token);
void rkvdec_set_external_allocator(RkvdecDecoder* decoder, RkvdecExternalAlloc alloc,
                                   RkvdecExternalFree free_cb, void* user);

/* 提交一个 Annex-B access unit（内部会拆 NAL 并复制数据）。 */
int rkvdec_queue(RkvdecDecoder* decoder, const uint8_t* data, size_t len, uint64_t timestamp);

/*
 * 取下一帧的元数据，帧暂存在解码器内部；随后必须调用 rkvdec_copy_frame()
 * 或 rkvdec_drop_frame()。返回 RKVDEC_TRY_AGAIN 表示暂无帧。
 */
int rkvdec_next_frame(RkvdecDecoder* decoder, RkvdecFrameInfo* info);

/*
 * 把暂存的帧直接写入目标平面（Y 平面 + 分离的 U/V 平面），不做中间拷贝。
 * 失败时暂存帧已被丢弃。
 */
int rkvdec_copy_frame(RkvdecDecoder* decoder, const RkvdecPlane* planes,
                      uint32_t plane_count);

/* 最近一次拷贝实际使用的后端：0 = CPU，1 = RGA。 */
int rkvdec_copy_backend(RkvdecDecoder* decoder);

/*
 * RGA 路径状态：0 未尝试，1 生效，2 布局不兼容；
 * 其余为失败阶段码（阶段 * 100 + errno），用于定位是哪一步失败。
 */
int rkvdec_get_rga_status(RkvdecDecoder* decoder);

/* 调试：两次 RGA 校准尝试的抽样结果（24 个 u32，见 shim/src/lib.rs）。 */
void rkvdec_get_rga_debug(RkvdecDecoder* decoder, uint32_t* out24);

/* 调试：跳过 RGA 抽样校验（1 = 跳过）。 */
void rkvdec_set_skip_verify(RkvdecDecoder* decoder, int32_t skip);

/* 调试：禁用 RGA 直写、强制 CPU 拷贝（1 = 禁用）。 */
void rkvdec_set_rga_disabled(RkvdecDecoder* decoder, int32_t disabled);

/* 调试：读取并清零 RGA blit 的分阶段累计耗时（纳秒）：
 * out[0]=QBUF(src) out[1]=QBUF(dst) out[2]=DQBUF(capture) out[3]=DQBUF(src)。 */
void rkvdec_get_rga_timing(RkvdecDecoder* decoder, uint64_t* out4);

/* 调试：读取并清零 RGA blit 各阶段单次最大耗时（纳秒）：
 * out[0]=QBUF(src) out[1]=QBUF(dst) out[2]=DQBUF(capture) out[3]=DQBUF(src)。 */
void rkvdec_get_rga_timing_max(RkvdecDecoder* decoder, uint64_t* out4);

/* 调试：读取并清零 RGA fd 槽位命中统计：[src_hit, src_miss, dst_hit, dst_miss]。 */
void rkvdec_get_rga_slot_stats(RkvdecDecoder* decoder, uint64_t* out4);

/* 丢弃 rkvdec_next_frame() 暂存的帧。 */
void rkvdec_drop_frame(RkvdecDecoder* decoder);

/* 跨线程帧句柄：把暂存的帧移出解码器，交给拷贝线程处理。
 * 返回 0 = 成功，1 = 暂无帧，-1 = 错误。 */
typedef struct RkvdecFrameHandle RkvdecFrameHandle;
int rkvdec_take_frame(RkvdecDecoder* decoder, RkvdecFrameHandle** out);

/* 把句柄里的帧写入目标平面（优先 RGA，失败回退 CPU），并释放句柄。 */
int rkvdec_frame_copy(RkvdecDecoder* decoder, RkvdecFrameHandle* handle,
                      const RkvdecPlane* planes, uint32_t plane_count);

/* 丢弃句柄（失败/flush 路径）。 */
void rkvdec_frame_drop(RkvdecFrameHandle* handle);

/* 取出一帧，拷贝成紧凑 NV12（仅供 rkvdec_shim_test 使用）。 */
int rkvdec_dequeue(RkvdecDecoder* decoder, uint8_t* dst, size_t dst_capacity,
                   RkvdecFrameInfo* info);

/* 结束当前序列并 drain 剩余帧（可能需要多次调用，直到返回 OK）。 */
int rkvdec_flush(RkvdecDecoder* decoder);

/* 诊断：dma-buf 分配次数。 */
uint64_t rkvdec_get_alloc_count(const RkvdecDecoder* decoder);

/* 诊断：rkvdec_queue 内推进解码 / pump 事件的累计耗时。 */
int rkvdec_get_queue_timing(const RkvdecDecoder* decoder, uint64_t* decode_ns,
                            uint64_t* pump_ns);
void rkvdec_reset_queue_timing(RkvdecDecoder* decoder);

/* 当前序列的 coded 分辨率。 */
int rkvdec_get_size(const RkvdecDecoder* decoder, uint32_t* width, uint32_t* height);

void rkvdec_destroy(RkvdecDecoder* decoder);

#ifdef __cplusplus
}
#endif

#endif /* RKVDEC_SHIM_H */
