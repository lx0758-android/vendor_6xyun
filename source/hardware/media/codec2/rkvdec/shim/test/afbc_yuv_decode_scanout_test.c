// Copyright 2026 6xyun
//
// Phase C 闭环测试：rkvdec 解码 → minigbm AFBC(YU08/YU10) → VOP2 Cluster 平面扫描。
//
// 与 nv15_decode_scanout_test 的区别：
//   - CAPTURE 格式是 AFBC 的 YU08/YU10（DRM_FORMAT_YUV420_8BIT/10BIT），
//     modifier 为 `16x16|SPARSE`（YUV 不带 YTR）；
//   - minigbm 按 AFBC 布局分配（header stride/payload 偏移/colmv 尾部）；
//   - 平面按 (fourcc, modifier) 从 IN_FORMATS 精确匹配，AFBC 只能落 Cluster；
//   - 源矩形按 MPP 的 `offset_y = 4` 裁掉顶部 4 行（H.264/HEVC）。
//
// 运行前释放 DRM master：
//   stop surfaceflinger
//   stop vendor.hwcomposer-3
// 运行：
//   afbc_yuv_decode_scanout_test <hevc|h264> <input.annexb> <yu08|yu10> [card] [crtc_index]
// 运行后恢复：
//   start vendor.hwcomposer-3
//   start surfaceflinger

#define LOG_TAG "afbc_yuv_decode_scanout"

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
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

/* 与内核 format_modifiers_afbc、minigbm 的 YUV 布局一致：16x16 + SPARSE，
 * 不带 YTR（YTR 只用于 RGB）。 */
#define AFBC_MOD_YUV DRM_FORMAT_MOD_ARM_AFBC(AFBC_FORMAT_MOD_BLOCK_SIZE_16x16 | AFBC_FORMAT_MOD_SPARSE)

#define MAX_BUFS 32

struct gbm_buffer {
    int fd;
    struct gbm_bo *bo;
    uint32_t width;
    uint32_t height;
    uint32_t stride;
};

struct gbm_allocator {
    struct gbm_device *device;
    uint32_t format;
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

// 解码器 CAPTURE 分配回调：用 minigbm 按 AFBC modifier 分配 YU08/YU10。
static int alloc_gbm_afbc(void *user, uint32_t width, uint32_t height, uint32_t size) {
    struct gbm_allocator *alloc = user;
    (void)size;

    if (alloc->count >= MAX_BUFS) {
        fprintf(stderr, "too many capture buffers\n");
        return -1;
    }

    uint64_t modifiers[] = { AFBC_MOD_YUV };
    struct gbm_bo *bo = gbm_bo_create_with_modifiers(alloc->device, width, height, alloc->format,
                                                     modifiers, 1);
    if (!bo) {
        fprintf(stderr, "gbm_bo_create_with_modifiers(%ux%u fmt=0x%x) failed: %s\n", width, height,
                alloc->format, strerror(errno));
        return -1;
    }

    if (gbm_bo_get_modifier(bo) != AFBC_MOD_YUV) {
        fprintf(stderr, "minigbm 没有按 AFBC 分配（modifier=0x%016" PRIx64 "）\n",
                gbm_bo_get_modifier(bo));
        gbm_bo_destroy(bo);
        return -1;
    }

    int fd = gbm_bo_get_fd(bo);
    if (fd < 0) {
        fprintf(stderr, "gbm_bo_get_fd failed: %s\n", strerror(errno));
        gbm_bo_destroy(bo);
        return -1;
    }

    off_t actual = lseek(fd, 0, SEEK_END);

    struct gbm_buffer *buf = &alloc->buffers[alloc->count++];
    buf->fd = fd;
    buf->bo = bo;
    buf->width = width;
    buf->height = height;
    buf->stride = gbm_bo_get_stride_for_plane(bo, 0);
    printf("capture[%d]: %ux%u pitch=%u（线性等效，非 header stride）size=%lld（minigbm AFBC）\n",
           alloc->count - 1, width, height, buf->stride, (long long)actual);
    return fd;
}

static void print_fourcc(uint32_t f, char out[5]) {
    out[0] = (char)(f & 0xff);
    out[1] = (char)((f >> 8) & 0xff);
    out[2] = (char)((f >> 16) & 0xff);
    out[3] = (char)((f >> 24) & 0xff);
    out[4] = 0;
}

// 从平面的 IN_FORMATS blob 里精确匹配 (format, modifier)。
static bool plane_has_format_modifier(int fd, uint32_t plane_id, uint32_t fourcc,
                                      uint64_t modifier) {
    drmModeObjectProperties *props =
        drmModeObjectGetProperties(fd, plane_id, DRM_MODE_OBJECT_PLANE);
    if (!props) {
        return false;
    }
    bool found = false;
    for (uint32_t i = 0; i < props->count_props && !found; i++) {
        drmModePropertyRes *prop = drmModeGetProperty(fd, props->props[i]);
        if (!prop) {
            continue;
        }
        if (strcmp(prop->name, "IN_FORMATS") == 0) {
            drmModePropertyBlobRes *blob = drmModeGetPropertyBlob(fd, props->prop_values[i]);
            if (blob && blob->length >= sizeof(struct drm_format_modifier_blob)) {
                struct drm_format_modifier_blob *fmt_blob = blob->data;
                uint32_t *formats =
                    (uint32_t *)((char *)blob->data + fmt_blob->formats_offset);
                struct drm_format_modifier *mods =
                    (struct drm_format_modifier *)((char *)blob->data +
                                                   fmt_blob->modifiers_offset);
                for (uint32_t f = 0; f < fmt_blob->count_formats && !found; f++) {
                    if (formats[f] != fourcc) {
                        continue;
                    }
                    for (uint32_t m = 0; m < fmt_blob->count_modifiers; m++) {
                        if (mods[m].formats & (1ull << f) && mods[m].modifier == modifier) {
                            found = true;
                            break;
                        }
                    }
                }
            }
            if (blob) {
                drmModeFreePropertyBlob(blob);
            }
        }
        drmModeFreeProperty(prop);
    }
    drmModeFreeObjectProperties(props);
    return found;
}

static int find_plane_afbc(int fd, uint32_t crtc_index, uint32_t fourcc, uint64_t modifier,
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
        drmModeFreePlane(plane);
        if (!crtc_ok) {
            continue;
        }
        if (plane_has_format_modifier(fd, planes->planes[i], fourcc, modifier)) {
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

static void dump_vop2_summary(void) {
    const char *path = "/sys/kernel/debug/dri/0/vop2/summary";
    FILE *f = fopen(path, "r");
    if (!f) {
        printf("（无法读取 %s：%s）\n", path, strerror(errno));
        return;
    }
    printf("---- %s ----\n", path);
    char line[256];
    while (fgets(line, sizeof(line), f)) {
        fputs(line, stdout);
    }
    printf("----\n");
    fclose(f);
}

int main(int argc, char **argv) {
    if (argc < 4) {
        fprintf(stderr,
                "usage: %s <hevc|h264> <input.annexb> <yu08|yu10> [card] [crtc_index]\n",
                argv[0]);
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

    uint32_t fourcc;
    const char *capture_fourcc;
    if (strcmp(argv[3], "yu08") == 0) {
        fourcc = DRM_FORMAT_YUV420_8BIT;
        capture_fourcc = "YU08";
    } else if (strcmp(argv[3], "yu10") == 0) {
        fourcc = DRM_FORMAT_YUV420_10BIT;
        capture_fourcc = "YU10";
    } else {
        fprintf(stderr, "unknown capture format: %s\n", argv[3]);
        return 2;
    }

    const char *card_path = (argc > 4) ? argv[4] : "/dev/dri/card0";
    int want_crtc = (argc > 5) ? atoi(argv[5]) : -1;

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
    if (find_plane_afbc(fd, crtc_index, fourcc, AFBC_MOD_YUV, &plane_id) < 0) {
        fprintf(stderr, "没有同时支持 %s + AFBC modifier 的平面\n", capture_fourcc);
        return 1;
    }
    printf("目标平面=%u（%s + AFBC）\n", plane_id, capture_fourcc);

    struct gbm_allocator alloc;
    memset(&alloc, 0, sizeof(alloc));
    alloc.format = fourcc;
    alloc.device = gbm_create_device(fd);
    if (!alloc.device) {
        fprintf(stderr, "gbm_create_device failed\n");
        return 1;
    }

    // cros-codecs 在创建解码器时读取该变量决定 CAPTURE 覆盖格式。
    if (setenv("CROS_CODECS_CAPTURE_FOURCC", capture_fourcc, 1) != 0) {
        fprintf(stderr, "setenv failed: %s\n", strerror(errno));
        return 1;
    }

    RkvdecDecoder *decoder = rkvdec_create(codec);
    if (!decoder) {
        fprintf(stderr, "rkvdec_create failed\n");
        return 1;
    }
    rkvdec_set_dmabuf_allocator(decoder, alloc_gbm_afbc, &alloc);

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
    printf("frame: %ux%u fourcc=%s wait=%.2fms fd=%d bpl=%u coded_h=%u\n", frame.width,
           frame.height, name, frame.wait_ns / 1e6, frame.dmabuf_fd, frame.bytesperline,
           frame.coded_height);

    if (frame.fourcc != fourcc) {
        fprintf(stderr, "解码输出 fourcc=%s，不是请求的 %s（驱动可能回退线性）\n", name,
                capture_fourcc);
        return 1;
    }

    struct gbm_buffer *buf = find_buffer(&alloc, frame.dmabuf_fd);
    if (!buf) {
        fprintf(stderr, "找不到 fd=%d 对应的 minigbm buffer\n", frame.dmabuf_fd);
        return 1;
    }

    /*
     * AFBC 帧的 coded 高度通常比显示高度多出若干行（16 对齐留白），可见图像
     * 从中间开始：1080p 的 coded 1088 / display 1080 → 顶部 4 行。
     * 不能用固定的 4：4K/720p 的 coded 高度就等于显示高度，固定 4 会越界。
     */
    if (frame.coded_height < frame.height) {
        fprintf(stderr, "coded 高度 %u 小于显示高度 %u\n", frame.coded_height, frame.height);
        return 1;
    }
    const uint32_t src_y = (frame.coded_height - frame.height) / 2;
    const uint32_t src_h = frame.height;

    uint32_t gem = 0;
    if (drmPrimeFDToHandle(fd, frame.dmabuf_fd, &gem) != 0) {
        fprintf(stderr, "drmPrimeFDToHandle failed: %s\n", strerror(errno));
        return 1;
    }

    // libdrm 的 AddFB2WithModifiers 按 4 个平面读取数组，必须给足 4 项，
    // 未使用的平面保持 0（内核会校验 unused plane 的 handle/pitch/offset/modifier 全为 0）。
    uint32_t handles[4] = { gem, 0, 0, 0 };
    uint32_t pitches[4] = { buf->stride, 0, 0, 0 };
    uint32_t offsets[4] = { 0, 0, 0, 0 };
    uint64_t mods[4] = { AFBC_MOD_YUV, 0, 0, 0 };
    uint32_t fb = 0;
    if (drmModeAddFB2WithModifiers(fd, frame.width, frame.coded_height, fourcc, handles, pitches,
                                   offsets, mods, &fb, DRM_MODE_FB_MODIFIERS) != 0) {
        fprintf(stderr, "drmModeAddFB2WithModifiers(%s) failed: %s\n", name, strerror(errno));
        return 1;
    }
    printf("AddFB ok: fb=%u %ux%u pitch=%u modifier=0x%016" PRIx64 "\n", fb, frame.width,
           frame.coded_height, buf->stride, (uint64_t)AFBC_MOD_YUV);

    // 主平面放一个纯黑帧，保证 CRTC 有活动模式（Cluster 是 overlay）。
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

    if (drmModeSetPlane(fd, plane_id, crtc_id, fb, 0, 0, 0, mode.hdisplay, mode.vdisplay, 0,
                        src_y << 16, frame.width << 16, src_h << 16) != 0) {
        fprintf(stderr, "drmModeSetPlane(%s) failed: %s\n", name, strerror(errno));
        return 1;
    }
    printf("解码帧已由 VOP2 直出（%s，src y=%u h=%u -> %ux%u），保持 10 秒...\n", name, src_y,
           src_h, mode.hdisplay, mode.vdisplay);
    sleep(10);

    dump_vop2_summary();

    drmModeSetPlane(fd, plane_id, crtc_id, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
    rkvdec_drop_frame(decoder);
    rkvdec_destroy(decoder);
    free(input);
    printf("done\n");
    return 0;
}
