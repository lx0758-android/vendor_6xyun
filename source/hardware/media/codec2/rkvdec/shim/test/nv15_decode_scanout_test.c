// Copyright 2026 6xyun
//
// Phase 1 闭环测试：rkvdec 解码 → minigbm 分配的 NV15 → VOP2 直接扫描。
//
// 与 nv15_scanout_test 的区别：
//   - 源帧不是 dma-heap 手写的棋盘格，而是解码器的 CAPTURE 输出；
//   - CAPTURE buffer 来自 minigbm（gbm_bo_create NV15），验证 gralloc 的
//     stride / UV 偏移 / colmv 预留能否被 rkvdec 直接写入；
//   - 解码完成后把该帧的 dma-buf 直接交给 KMS，不经过 RGA 或 CPU 拷贝。
//
// 只解码并显示第一帧，用于证明链路成立；播放/DPB 生命周期在后续阶段处理。
//
// 运行前释放 DRM master：
//   stop surfaceflinger
//   stop vendor.hwcomposer-3
// 运行：
//   nv15_decode_scanout_test <hevc|h264> <input.annexb> [card] [crtc_index]
// 运行后恢复：
//   start vendor.hwcomposer-3
//   start surfaceflinger

#define LOG_TAG "nv15_decode_scanout"

#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <sys/ioctl.h>
#include <sys/mman.h>

#include <drm_fourcc.h>
#include <gbm.h>
#include <xf86drm.h>
#include <xf86drmMode.h>

#include "rkvdec_shim.h"

// 只需要第一帧；限制 CAPTURE 块数量，避免一次性喂完整码流时把整段
// 序列的帧都留在 ready 队列（4K NV15 每块约 19.8MB）。
#define MAX_BUFS 32

struct gbm_buffer {
    int fd;
    struct gbm_bo *bo;
    uint32_t width;
    uint32_t height;
    uint32_t stride;
    uint32_t uv_offset;
};

struct gbm_allocator {
    struct gbm_device *device;
    struct gbm_buffer buffers[MAX_BUFS];
    int count;
};

static struct gbm_buffer *find_buffer(struct gbm_allocator *alloc, int fd) {
    for (int i = 0; i < alloc->count; i++) {
        if (alloc->buffers[i].fd == fd) {
            return &alloc->buffers[i];
        }
    }
    return NULL;
}

// 解码器 CAPTURE 分配回调：用 minigbm 分配 NV15 GEM。
static int alloc_gbm_nv15(void *user, uint32_t width, uint32_t height, uint32_t size) {
    struct gbm_allocator *alloc = user;
    (void)size;

    if (alloc->count >= MAX_BUFS) {
        fprintf(stderr, "too many capture buffers\n");
        return -1;
    }

    struct gbm_bo *bo = gbm_bo_create(alloc->device, width, height, DRM_FORMAT_NV15,
                                      GBM_BO_USE_SCANOUT | GBM_BO_USE_HW_VIDEO_DECODER);
    if (!bo) {
        fprintf(stderr, "gbm_bo_create(NV15 %ux%u) failed\n", width, height);
        return -1;
    }

    int fd = gbm_bo_get_fd(bo);
    if (fd < 0) {
        fprintf(stderr, "gbm_bo_get_fd failed: %s\n", strerror(errno));
        gbm_bo_destroy(bo);
        return -1;
    }

    // dma-buf 的 size 可通过 lseek 读到；这里仅打印用于核对布局。
    // 注意 alloc 回调的 size 参数带有额外余量，不能直接与分配大小比较。
    off_t actual = lseek(fd, 0, SEEK_END);

    struct gbm_buffer *buf = &alloc->buffers[alloc->count++];
    buf->fd = fd;
    buf->bo = bo;
    buf->width = width;
    buf->height = height;
    buf->stride = gbm_bo_get_stride_for_plane(bo, 0);
    buf->uv_offset = gbm_bo_get_offset(bo, 1);
    printf("capture[%d]: %ux%u stride=%u uv_off=%u size=%lld（minigbm NV15）\n", alloc->count - 1,
           width, height, buf->stride, buf->uv_offset, (long long)actual);
    return fd;
}

static void print_fourcc(uint32_t f, char out[5]) {
    out[0] = (char)(f & 0xff);
    out[1] = (char)((f >> 8) & 0xff);
    out[2] = (char)((f >> 16) & 0xff);
    out[3] = (char)((f >> 24) & 0xff);
    out[4] = 0;
}

static int find_plane_with_format(int fd, uint32_t crtc_index, uint32_t fourcc,
                                  uint32_t *out_plane) {
    drmModePlaneRes *planes = drmModeGetPlaneResources(fd);
    if (!planes) {
        fprintf(stderr, "drmModeGetPlaneResources failed: %s\n", strerror(errno));
        return -1;
    }
    for (uint32_t i = 0; i < planes->count_planes; i++) {
        drmModePlane *plane = drmModeGetPlane(fd, planes->planes[i]);
        if (!plane) {
            continue;
        }
        bool crtc_ok = (plane->possible_crtcs & (1u << crtc_index)) != 0;
        bool fmt_ok = false;
        for (uint32_t f = 0; f < plane->count_formats; f++) {
            if (plane->formats[f] == fourcc) {
                fmt_ok = true;
                break;
            }
        }
        drmModeFreePlane(plane);
        if (crtc_ok && fmt_ok) {
            *out_plane = planes->planes[i];
            drmModeFreePlaneResources(planes);
            return 0;
        }
    }
    drmModeFreePlaneResources(planes);
    return -1;
}

static int select_connector_crtc(int fd, drmModeRes *res, int want_crtc, uint32_t *out_connector,
                                 uint32_t *out_crtc, uint32_t *out_crtc_index,
                                 drmModeModeInfo *out_mode) {
    for (int i = 0; i < res->count_connectors; i++) {
        drmModeConnector *conn = drmModeGetConnector(fd, res->connectors[i]);
        if (!conn) {
            continue;
        }
        if (conn->count_modes == 0 ||
            (conn->connection != DRM_MODE_CONNECTED && i + 1 < res->count_connectors)) {
            drmModeFreeConnector(conn);
            continue;
        }

        uint32_t possible_crtcs = 0;
        for (int e = 0; e < conn->count_encoders; e++) {
            drmModeEncoder *enc = drmModeGetEncoder(fd, conn->encoders[e]);
            if (!enc) {
                continue;
            }
            possible_crtcs |= enc->possible_crtcs;
            drmModeFreeEncoder(enc);
        }

        int idx = (want_crtc >= 0) ? want_crtc
                                   : (possible_crtcs ? __builtin_ctz(possible_crtcs) : 0);
        if (idx >= res->count_crtcs) {
            drmModeFreeConnector(conn);
            continue;
        }

        *out_connector = conn->connector_id;
        *out_crtc = res->crtcs[idx];
        *out_crtc_index = (uint32_t)idx;
        *out_mode = conn->modes[0];
        drmModeFreeConnector(conn);
        return 0;
    }
    return -1;
}

static int read_file(const char *path, uint8_t **out, size_t *out_size) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) {
        perror("open input");
        return -1;
    }
    off_t size = lseek(fd, 0, SEEK_END);
    if (size <= 0 || lseek(fd, 0, SEEK_SET) < 0) {
        close(fd);
        perror("seek input");
        return -1;
    }
    uint8_t *buf = malloc((size_t)size);
    if (!buf) {
        close(fd);
        return -1;
    }
    size_t total = 0;
    while (total < (size_t)size) {
        ssize_t n = read(fd, buf + total, (size_t)size - total);
        if (n <= 0) {
            break;
        }
        total += (size_t)n;
    }
    close(fd);
    if (total != (size_t)size) {
        free(buf);
        return -1;
    }
    *out = buf;
    *out_size = total;
    return 0;
}

int main(int argc, char **argv) {
    if (argc < 3) {
        fprintf(stderr, "usage: %s <hevc|h264> <input.annexb> [card] [crtc_index]\n", argv[0]);
        return 2;
    }

    uint32_t codec;
    if (strcmp(argv[1], "hevc") == 0) {
        codec = RKVDEC_CODEC_HEVC;
    } else if (strcmp(argv[1], "h264") == 0) {
        codec = RKVDEC_CODEC_H264;
    } else {
        fprintf(stderr, "unknown codec: %s\n", argv[1]);
        return 2;
    }

    const char *card_path = (argc > 3) ? argv[3] : "/dev/dri/card0";
    int want_crtc = (argc > 4) ? atoi(argv[4]) : -1;

    int fd = open(card_path, O_RDWR | O_CLOEXEC);
    if (fd < 0) {
        fprintf(stderr, "open %s failed: %s（是否还拿着 DRM master？）\n", card_path,
                strerror(errno));
        return 1;
    }
    if (drmSetClientCap(fd, DRM_CLIENT_CAP_UNIVERSAL_PLANES, 1) != 0) {
        fprintf(stderr, "drmSetClientCap(UNIVERSAL_PLANES) failed: %s\n", strerror(errno));
        return 1;
    }

    drmModeRes *res = drmModeGetResources(fd);
    if (!res) {
        fprintf(stderr, "drmModeGetResources failed: %s\n", strerror(errno));
        return 1;
    }

    uint32_t connector_id = 0;
    uint32_t crtc_id = 0;
    uint32_t crtc_index = 0;
    drmModeModeInfo mode;
    memset(&mode, 0, sizeof(mode));
    if (select_connector_crtc(fd, res, want_crtc, &connector_id, &crtc_id, &crtc_index, &mode) !=
        0) {
        fprintf(stderr, "找不到可用的 connector/CRTC\n");
        return 1;
    }
    printf("connector=%u crtc=%u(index=%u) mode=%s %ux%u\n", connector_id, crtc_id, crtc_index,
           mode.name, mode.hdisplay, mode.vdisplay);

    uint32_t plane_id = 0;
    if (find_plane_with_format(fd, crtc_index, DRM_FORMAT_NV15, &plane_id) < 0) {
        fprintf(stderr, "没有支持 DRM_FORMAT_NV15 的平面\n");
        return 1;
    }

    struct gbm_allocator alloc;
    memset(&alloc, 0, sizeof(alloc));
    alloc.device = gbm_create_device(fd);
    if (!alloc.device) {
        fprintf(stderr, "gbm_create_device failed\n");
        return 1;
    }

    RkvdecDecoder *decoder = rkvdec_create(codec);
    if (!decoder) {
        fprintf(stderr, "rkvdec_create failed\n");
        return 1;
    }
    rkvdec_set_dmabuf_allocator(decoder, alloc_gbm_nv15, &alloc);

    uint8_t *input = NULL;
    size_t input_size = 0;
    if (read_file(argv[2], &input, &input_size) != 0) {
        rkvdec_destroy(decoder);
        return 1;
    }
    if (rkvdec_queue(decoder, input, input_size, 0) != RKVDEC_OK) {
        fprintf(stderr, "rkvdec_queue failed\n");
        return 1;
    }

    uint32_t coded_w = 0, coded_h = 0;
    rkvdec_get_size(decoder, &coded_w, &coded_h);
    printf("queue ok: input=%zu bytes coded=%ux%u allocs=%llu\n", input_size, coded_w, coded_h,
           (unsigned long long)rkvdec_get_alloc_count(decoder));

    RkvdecFrameInfo frame;
    memset(&frame, 0, sizeof(frame));
    int got = 0;
    int flushed = 0;
    for (int iter = 0; iter < 100000 && !got; iter++) {
        int rc = rkvdec_next_frame(decoder, &frame);
        if (rc == RKVDEC_OK) {
            got = 1;
            break;
        }
        if (rc == RKVDEC_ERROR) {
            fprintf(stderr, "next_frame ERROR at iter=%d\n", iter);
            break;
        }
        if (rc == RKVDEC_TRY_AGAIN && !flushed) {
            int frc = rkvdec_flush(decoder);
            if (iter < 10 || frc != RKVDEC_TRY_AGAIN)
                fprintf(stderr, "iter=%d flush rc=%d\n", iter, frc);
            if (frc == RKVDEC_OK) {
                flushed = 1;
                continue;
            }
            if (frc == RKVDEC_TRY_AGAIN) {
                continue;
            }
            fprintf(stderr, "flush failed rc=%d\n", frc);
            break;
        }
        if (iter < 10 || iter % 1000 == 0)
            fprintf(stderr, "iter=%d next_frame rc=%d flushed=%d\n", iter, rc, flushed);
        if (rc == RKVDEC_TRY_AGAIN && flushed) {
            break;
        }
    }
    printf("decode stop: got=%d allocs=%llu\n", got,
           (unsigned long long)rkvdec_get_alloc_count(decoder));
    if (!got) {
        fprintf(stderr, "没有取到解码帧\n");
        return 1;
    }

    char name[5];
    print_fourcc(frame.fourcc, name);
    printf("frame: %ux%u fourcc=%s wait=%.2fms fd=%d layout=%u/%u\n", frame.width, frame.height,
           name, frame.wait_ns / 1e6, frame.dmabuf_fd, frame.bytesperline, frame.coded_height);

    struct gbm_buffer *buf = find_buffer(&alloc, frame.dmabuf_fd);
    if (!buf) {
        fprintf(stderr, "找不到 fd=%d 对应的 minigbm buffer\n", frame.dmabuf_fd);
        return 1;
    }
    if (frame.fourcc != DRM_FORMAT_NV15) {
        fprintf(stderr, "解码输出不是 NV15（%s），无法直出\n", name);
        return 1;
    }

    uint32_t gem = 0;
    if (drmPrimeFDToHandle(fd, frame.dmabuf_fd, &gem) != 0) {
        fprintf(stderr, "drmPrimeFDToHandle failed: %s\n", strerror(errno));
        return 1;
    }

    uint32_t handles[2] = {gem, gem};
    uint32_t pitches[2] = {buf->stride, buf->stride};
    uint32_t offsets[2] = {0, buf->uv_offset};
    uint32_t fb_nv15 = 0;
    if (drmModeAddFB2(fd, frame.width, frame.height, DRM_FORMAT_NV15, handles, pitches, offsets,
                      &fb_nv15, 0) != 0) {
        fprintf(stderr, "drmModeAddFB2(NV15) failed: %s\n", strerror(errno));
        return 1;
    }

    // 主平面放一个纯黑帧，保证 CRTC 有活动模式。
    struct drm_mode_create_dumb dumb;
    memset(&dumb, 0, sizeof(dumb));
    dumb.width = mode.hdisplay;
    dumb.height = mode.vdisplay;
    dumb.bpp = 32;
    if (ioctl(fd, DRM_IOCTL_MODE_CREATE_DUMB, &dumb) != 0) {
        fprintf(stderr, "CREATE_DUMB failed: %s\n", strerror(errno));
        return 1;
    }
    uint32_t fb_primary = 0;
    if (drmModeAddFB(fd, mode.hdisplay, mode.vdisplay, 24, 32, dumb.pitch, dumb.handle,
                     &fb_primary) != 0) {
        fprintf(stderr, "drmModeAddFB(primary) failed: %s\n", strerror(errno));
        return 1;
    }
    uint64_t primary_off = 0;
    if (drmModeMapDumbBuffer(fd, dumb.handle, &primary_off) == 0) {
        void *p = mmap(NULL, (size_t)dumb.pitch * dumb.height, PROT_READ | PROT_WRITE,
                       MAP_SHARED, fd, (off_t)primary_off);
        if (p != MAP_FAILED) {
            memset(p, 0, (size_t)dumb.pitch * dumb.height);
            munmap(p, (size_t)dumb.pitch * dumb.height);
        }
    }
    if (drmModeSetCrtc(fd, crtc_id, fb_primary, 0, 0, &connector_id, 1, &mode) != 0) {
        fprintf(stderr, "drmModeSetCrtc failed: %s\n", strerror(errno));
        return 1;
    }

    if (drmModeSetPlane(fd, plane_id, crtc_id, fb_nv15, 0, 0, 0, mode.hdisplay, mode.vdisplay, 0,
                        0, frame.width << 16, frame.height << 16) != 0) {
        fprintf(stderr, "drmModeSetPlane(NV15) failed: %s\n", strerror(errno));
        return 1;
    }
    printf("解码帧已由 VOP2 直出（%ux%u -> %ux%u），保持 10 秒...\n", frame.width, frame.height,
           mode.hdisplay, mode.vdisplay);
    sleep(10);

    drmModeSetPlane(fd, plane_id, crtc_id, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
    rkvdec_drop_frame(decoder);
    rkvdec_destroy(decoder);
    free(input);
    printf("done\n");
    return 0;
}
