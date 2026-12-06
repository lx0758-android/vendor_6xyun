// Copyright 2026 6xyun
//
// VOP2 NV15 直出探针（不经过 Android 图形栈）。
//
// 目的：验证 RK3566 的 VOP2 Esmart 平面能否直接扫描 NV15（packed 10bit）
// 并缩放到当前显示模式。这是"4K Main10 零拷贝直出"的第一块基石。
//
// 步骤：
//   1. /dev/dma_heap 分配物理连续的 NV15 帧（3840x2160）；
//   2. 写入棋盘格（10bit，顺序位流打包）；
//   3. drmModeAddFB2 用 DRM_FORMAT_NV15 建 framebuffer；
//   4. 选一个支持 NV15 的 overlay 平面，缩放送到当前 CRTC。
//
// 运行前必须先释放 DRM master：
//   stop surfaceflinger
//   stop vendor.hwcomposer-3     # 名字以设备上的 service 为准
// 运行后恢复：
//   start vendor.hwcomposer-3
//   start surfaceflinger

#define LOG_TAG "nv15_scanout"

#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <dlfcn.h>

#include <sys/ioctl.h>
#include <sys/mman.h>

#include <linux/dma-heap.h>

#include <drm_fourcc.h>
#include <gbm.h>
#include <xf86drm.h>
#include <xf86drmMode.h>

#define SRC_W 3840
#define SRC_H 2160

static void pack_nv15(uint16_t v0, uint16_t v1, uint16_t v2, uint16_t v3, uint8_t *out) {
    out[0] = v0 & 0xff;
    out[1] = (uint8_t)(((v0 >> 8) & 0x03) | ((v1 & 0x3f) << 2));
    out[2] = (uint8_t)(((v1 >> 6) & 0x0f) | ((v2 & 0x0f) << 4));
    out[3] = (uint8_t)(((v2 >> 4) & 0x3f) | ((v3 & 0x03) << 6));
    out[4] = (uint8_t)((v3 >> 2) & 0xff);
}

static int alloc_dmabuf(size_t size, const char *heap_path) {
    int heap = open(heap_path, O_RDWR | O_CLOEXEC);
    if (heap < 0) {
        fprintf(stderr, "open %s failed: %s\n", heap_path, strerror(errno));
        return -1;
    }
    struct dma_heap_allocation_data data;
    memset(&data, 0, sizeof(data));
    data.len = size;
    data.fd_flags = O_RDWR | O_CLOEXEC;
    if (ioctl(heap, DMA_HEAP_IOCTL_ALLOC, &data) < 0) {
        fprintf(stderr, "DMA_HEAP_IOCTL_ALLOC(%zu) failed: %s\n", size, strerror(errno));
        close(heap);
        return -1;
    }
    close(heap);
    return (int)data.fd;
}

// 棋盘格 + 色度中性：既能看缩放/几何，也能看 UV 平面偏移是否错误。
static void fill_pattern(uint8_t *base, size_t stride, size_t height, size_t uv_offset) {
    for (size_t y = 0; y < height; y++) {
        uint8_t *row = base + y * stride;
        for (size_t x = 0; x < SRC_W; x += 4) {
            uint16_t luma = (((x / 128) + (y / 128)) & 1) ? 900 : 150;
            pack_nv15(luma, luma, luma, luma, row + (x / 4) * 5);
        }
    }
    // UV 平面：中性灰，并且每 256 像素切一段不同色度，方便看平面偏移。
    uint8_t *uv = base + uv_offset;
    for (size_t y = 0; y < height / 2; y++) {
        uint8_t *row = uv + y * stride;
        for (size_t x = 0; x < SRC_W; x += 4) {
            uint16_t band = (uint16_t)((x / 256) % 8);
            uint16_t cb = (uint16_t)(512 + (band - 4) * 40);
            uint16_t cr = (uint16_t)(512 - (band - 4) * 40);
            // 一组 4 个分量：Cb0, Cr0, Cb1, Cr1
            pack_nv15(cb, cr, cb, cr, row + (x / 4) * 5);
        }
    }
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
    printf("drm: %u plane(s), 目标 crtc_index=%u\n", planes->count_planes, crtc_index);
    for (uint32_t i = 0; i < planes->count_planes; i++) {
        drmModePlane *plane = drmModeGetPlane(fd, planes->planes[i]);
        if (!plane) {
            continue;
        }
        const int crtc_ok = (plane->possible_crtcs & (1u << crtc_index)) != 0;
        int fmt_ok = 0;
        const char *type = "?";
        drmModeObjectProperties *props =
                drmModeObjectGetProperties(fd, plane->plane_id, DRM_MODE_OBJECT_PLANE);
        if (props) {
            for (uint32_t pi = 0; pi < props->count_props; pi++) {
                drmModePropertyRes *prop = drmModeGetProperty(fd, props->props[pi]);
                if (prop && strcmp(prop->name, "type") == 0) {
                    type = props->prop_values[pi] == DRM_PLANE_TYPE_PRIMARY ? "PRIMARY"
                           : props->prop_values[pi] == DRM_PLANE_TYPE_OVERLAY ? "OVERLAY"
                                                                             : "OTHER";
                }
                if (prop) {
                    drmModeFreeProperty(prop);
                }
            }
            drmModeFreeObjectProperties(props);
        }
        printf("plane %u type=%s possible_crtcs=0x%x formats:", plane->plane_id, type,
               plane->possible_crtcs);
        for (uint32_t f = 0; f < plane->count_formats; f++) {
            char name[5];
            print_fourcc(plane->formats[f], name);
            printf(" %s", name);
            if (plane->formats[f] == fourcc) {
                fmt_ok = 1;
            }
        }
        printf("  crtc_ok=%d nv15=%d\n", crtc_ok, fmt_ok);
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

int main(int argc, char **argv) {
    const char *heap_path = (argc > 1) ? argv[1] : "/dev/dma_heap/default_cma_region";
    const char *card_path = (argc > 2) ? argv[2] : "/dev/dri/card0";
    int want_crtc = (argc > 3) ? atoi(argv[3]) : -1;
    // 第 5 个参数为 "gbm" 时用 minigbm 分配 NV15，验证 gralloc 侧布局。
    const bool use_gbm = (argc > 4) && strcmp(argv[4], "gbm") == 0;

    int fd = open(card_path, O_RDWR | O_CLOEXEC);
    if (fd < 0) {
        fprintf(stderr, "open %s failed: %s（是否还拿着 DRM master？）\n", card_path,
                strerror(errno));
        return 1;
    }

    // 默认只暴露 primary plane；NV15 在 Esmart overlay 上，必须打开这个能力。
    if (drmSetClientCap(fd, DRM_CLIENT_CAP_UNIVERSAL_PLANES, 1) != 0) {
        fprintf(stderr, "drmSetClientCap(UNIVERSAL_PLANES) failed: %s\n", strerror(errno));
        return 1;
    }

    drmModeRes *res = drmModeGetResources(fd);
    if (!res) {
        fprintf(stderr, "drmModeGetResources failed: %s\n", strerror(errno));
        return 1;
    }

    printf("drm: %d connector(s), %d crtc(s), %d encoder(s)\n", res->count_connectors,
           res->count_crtcs, res->count_encoders);

    // 选 connector：优先“已连接且有 mode”，否则退而求其次选任意带 mode 的。
    uint32_t connector_id = 0;
    uint32_t crtc_id = 0;
    uint32_t crtc_index = 0;
    uint32_t enc_possible_crtcs = 0;
    drmModeModeInfo mode;
    memset(&mode, 0, sizeof(mode));
    for (int pass = 0; pass < 2 && connector_id == 0; pass++) {
        for (int i = 0; i < res->count_connectors; i++) {
            drmModeConnector *conn = drmModeGetConnector(fd, res->connectors[i]);
            if (!conn) {
                continue;
            }
            printf("connector %u type=%u status=%s modes=%d\n", conn->connector_id,
                   conn->connector_type,
                   conn->connection == DRM_MODE_CONNECTED ? "connected" : "disconnected",
                   conn->count_modes);
            const bool usable = conn->count_modes > 0 &&
                                (pass == 1 || conn->connection == DRM_MODE_CONNECTED);
            if (usable && connector_id == 0) {
                connector_id = conn->connector_id;
                mode = conn->modes[0];
                for (int e = 0; e < conn->count_encoders && crtc_id == 0; e++) {
                    drmModeEncoder *enc = drmModeGetEncoder(fd, conn->encoders[e]);
                    if (!enc) {
                        continue;
                    }
                    printf("encoder %u possible_crtcs=0x%x current_crtc=%u\n", enc->encoder_id,
                           enc->possible_crtcs, enc->crtc_id);
                    enc_possible_crtcs |= enc->possible_crtcs;
                    if (enc->crtc_id != 0) {
                        crtc_id = enc->crtc_id;
                    }
                    drmModeFreeEncoder(enc);
                }
                // connector 没绑定 encoder 时，直接用第一个 CRTC。
                if (crtc_id == 0 && res->count_crtcs > 0) {
                    crtc_id = res->crtcs[0];
                }
            }
            drmModeFreeConnector(conn);
        }
    }
    if (connector_id == 0 || crtc_id == 0) {
        fprintf(stderr, "找不到可用的 connector/CRTC\n");
        return 1;
    }
    // SF/HWC 停止时 encoder 没有绑定 CRTC；用它声明的 possible_crtcs
    // 选第一个可用 CRTC，避免回退到不支持 NV15 的 VP0。
    if (want_crtc < 0 && crtc_id == 0 && enc_possible_crtcs != 0) {
        const int idx = __builtin_ctz(enc_possible_crtcs);
        if (idx < res->count_crtcs) {
            crtc_id = res->crtcs[idx];
            printf("encoder 支持的 CRTC 中选择 index=%d (id=%u)\n", idx, crtc_id);
        }
    }
    if (want_crtc >= 0) {
        if (want_crtc >= res->count_crtcs) {
            fprintf(stderr, "无效 crtc index %d（共 %d）\n", want_crtc, res->count_crtcs);
            return 1;
        }
        printf("按参数强制使用 crtc index=%d (id=%u)\n", want_crtc, res->crtcs[want_crtc]);
        crtc_id = res->crtcs[want_crtc];
    }
    printf("crtcs:");
    for (int i = 0; i < res->count_crtcs; i++) {
        printf(" %u", res->crtcs[i]);
        if (res->crtcs[i] == crtc_id) {
            crtc_index = (uint32_t)i;
        }
    }
    printf(" -> index=%u\n", crtc_index);
    printf("connector=%u crtc=%u mode=%s %ux%u\n", connector_id, crtc_id, mode.name,
           mode.hdisplay, mode.vdisplay);

    uint32_t plane_id = 0;
    if (find_plane_with_format(fd, crtc_index, DRM_FORMAT_NV15, &plane_id) < 0) {
        fprintf(stderr, "没有支持 DRM_FORMAT_NV15 的平面\n");
        return 1;
    }
    printf("plane=%u 支持 NV15\n", plane_id);

    // 1) NV15 源帧：默认用 dma-heap（CMA），可选 minigbm 分配（验证 gralloc 布局）
    size_t stride;
    size_t total = 0;
    int dmabuf = -1;
    uint32_t offsets[2] = {0, 0};
    struct gbm_device *gbm_dev = NULL;
    struct gbm_bo *gbm_bo = NULL;

    if (use_gbm) {
        gbm_dev = gbm_create_device(fd);
        if (!gbm_dev) {
            fprintf(stderr, "gbm_create_device failed\n");
            return 1;
        }
        const char *backend = gbm_device_get_backend_name(gbm_dev);
        printf("minigbm backend=%s\n", backend ? backend : "(null)");

        Dl_info lib_info;
        if (dladdr((void *)gbm_create_device, &lib_info) != 0) {
            printf("libgbm 实际加载：%s\n", lib_info.dli_fname);
        }

        /*
         * 依次尝试真实 Surface/解码器会用到的组合。逐个打印
         * gbm_device_is_format_supported() 的结果，便于区分：
         *   - 全部 false：当前 libgbm 没有注册 NV15（旧库/未刷 vendor）；
         *   - true 但 create 失败：后端分配或 modifier/use_flags 问题。
         */
        const struct {
            uint32_t usage;
            const char *name;
        } candidates[] = {
            {GBM_BO_USE_SCANOUT | GBM_BO_USE_HW_VIDEO_DECODER, "decoder|scanout"},
            {GBM_BO_USE_SCANOUT | GBM_BO_USE_LINEAR, "scanout|linear"},
            {GBM_BO_USE_SCANOUT, "scanout"},
        };

        for (size_t i = 0; i < sizeof(candidates) / sizeof(candidates[0]); i++) {
            bool supported =
                gbm_device_is_format_supported(gbm_dev, DRM_FORMAT_NV15, candidates[i].usage);
            printf("NV15 %s: supported=%d\n", candidates[i].name, supported);
            if (!supported) {
                continue;
            }
            errno = 0;
            gbm_bo = gbm_bo_create(gbm_dev, SRC_W, SRC_H, DRM_FORMAT_NV15, candidates[i].usage);
            if (gbm_bo) {
                printf("NV15 使用 %s 分配成功\n", candidates[i].name);
                break;
            }
            fprintf(stderr, "NV15 %s create failed: %s\n", candidates[i].name,
                    strerror(errno));
        }
        if (!gbm_bo) {
            fprintf(stderr,
                    "gbm_bo_create(NV15) failed：libgbm 未注册 NV15 或 use_flags 不匹配\n"
                    "请确认设备上的 /vendor/lib64/libgbm.so 是包含 "
                    "0003-minigbm-nv15-packed-10bit.patch 的版本\n");
            return 1;
        }
        uint32_t plane_stride = 0;
        void *map_data = NULL;
        void *map = gbm_bo_map(gbm_bo, 0, 0, SRC_W, SRC_H, GBM_BO_TRANSFER_WRITE,
                               &plane_stride, &map_data);
        if (map == MAP_FAILED) {
            fprintf(stderr, "gbm_bo_map failed: %s\n", strerror(errno));
            return 1;
        }
        stride = plane_stride;
        offsets[0] = gbm_bo_get_offset(gbm_bo, 0);
        offsets[1] = gbm_bo_get_offset(gbm_bo, 1);
        fill_pattern(map, stride, SRC_H, offsets[1]);
        gbm_bo_unmap(gbm_bo, map_data);
        dmabuf = gbm_bo_get_fd(gbm_bo);
        if (dmabuf < 0) {
            fprintf(stderr, "gbm_bo_get_fd failed: %s\n", strerror(errno));
            return 1;
        }
        printf("gbm NV15: stride=%zu y_off=%u uv_off=%u（minigbm 分配）\n", stride,
               offsets[0], offsets[1]);
    } else {
        stride = SRC_W / 4 * 5;
        const size_t y_plane_size = stride * SRC_H;
        const size_t uv_size = stride * (SRC_H / 2);
        total = y_plane_size + uv_size;
        dmabuf = alloc_dmabuf(total, heap_path);
        if (dmabuf < 0) {
            return 1;
        }
        void *map = mmap(NULL, total, PROT_READ | PROT_WRITE, MAP_SHARED, dmabuf, 0);
        if (map == MAP_FAILED) {
            fprintf(stderr, "mmap failed: %s\n", strerror(errno));
            return 1;
        }
        offsets[1] = (uint32_t)y_plane_size;
        fill_pattern(map, stride, SRC_H, y_plane_size);
        munmap(map, total);
        printf("dma-heap NV15: stride=%zu size=%zu\n", stride, total);
    }
    printf("源帧 %dx%d stride=%zu\n", SRC_W, SRC_H, stride);

    uint32_t gem = 0;
    if (drmPrimeFDToHandle(fd, dmabuf, &gem) != 0) {
        fprintf(stderr, "drmPrimeFDToHandle failed: %s\n", strerror(errno));
        return 1;
    }

    uint32_t handles[2] = {gem, gem};
    uint32_t pitches[2] = {(uint32_t)stride, (uint32_t)stride};
    uint32_t fb_nv15 = 0;
    int ret = drmModeAddFB2(fd, SRC_W, SRC_H, DRM_FORMAT_NV15, handles, pitches, offsets,
                            &fb_nv15, 0);
    if (ret != 0) {
        fprintf(stderr, "drmModeAddFB2(NV15) failed: %s\n", strerror(errno));
        return 1;
    }

    // 2) 主平面：一个纯黑 XRGB 帧，保证 CRTC 有活动模式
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

    // 3) 全屏缩放：3840x2160 -> mode
    ret = drmModeSetPlane(fd, plane_id, crtc_id, fb_nv15, 0, 0, 0, mode.hdisplay,
                          mode.vdisplay, 0, 0, SRC_W << 16, SRC_H << 16);
    if (ret != 0) {
        fprintf(stderr, "drmModeSetPlane(NV15) failed: %s\n", strerror(errno));
        return 1;
    }
    printf("NV15 已上屏（%ux%u -> %ux%u），保持 10 秒...\n", SRC_W, SRC_H, mode.hdisplay,
           mode.vdisplay);
    sleep(10);

    drmModeSetPlane(fd, plane_id, crtc_id, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
    printf("done\n");
    return 0;
}
