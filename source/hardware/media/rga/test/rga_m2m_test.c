// Copyright 2026 6xyun
//
// 主线 rockchip-rga（V4L2 mem2mem）冒烟测试：
// OUTPUT = NV12，CAPTURE = YVU420，验证 RGA2 上 NV12 -> YV12 的搬运
// 是否正确、4K 吞吐如何、DMABUF 导入路径是否可用。
//
// 这是离线验证工具，不参与镜像打包。使用方法：
//   rga_m2m_test <width> <height> <frames> [mmap|dmabuf]
// 例：
//   rga_m2m_test 3840 2160 100 dmabuf
//   rga_m2m_test 1920 1080 300 mmap
//
// 说明：dmabuf 模式从 /dev/dma_heap/default_cma_region 分配源/目标缓冲，
// 和生产路径（解码 CMA buffer + GraphicBlock dmabuf）一致。

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <linux/dma-buf.h>
#include <linux/dma-heap.h>
#include <linux/types.h>
#include <linux/videodev2.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#define DEV_DEFAULT "/dev/video0"
#define HEAP_DEFAULT "/dev/dma_heap/default_cma_region"
#define DRM_CARD_DEFAULT "/dev/dri/card0"
#define DRM_DUMB_STRIDE 1920
#define NUM_BUFS 2

struct buffer {
    void* addr;
    size_t length;
    int dmabuf_fd;
};

static int xioctl(int fd, unsigned long req, void* arg) {
    int rc;
    do {
        rc = ioctl(fd, req, arg);
    } while (rc < 0 && errno == EINTR);
    return rc;
}

static int64_t now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000000LL + ts.tv_nsec;
}

static int set_fmt(int fd, enum v4l2_buf_type type, uint32_t fourcc, uint32_t w, uint32_t h,
                   struct v4l2_pix_format_mplane* out) {
    struct v4l2_format fmt;
    memset(&fmt, 0, sizeof(fmt));
    fmt.type = type;
    fmt.fmt.pix_mp.width = w;
    fmt.fmt.pix_mp.height = h;
    fmt.fmt.pix_mp.pixelformat = fourcc;
    fmt.fmt.pix_mp.field = V4L2_FIELD_NONE;
    fmt.fmt.pix_mp.num_planes = 1;
    fmt.fmt.pix_mp.plane_fmt[0].bytesperline = w;
    fmt.fmt.pix_mp.plane_fmt[0].sizeimage = w * h * 3 / 2;
    if (xioctl(fd, VIDIOC_S_FMT, &fmt) < 0) {
        fprintf(stderr, "VIDIOC_S_FMT(%s) failed: %s\n",
                type == V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE ? "output" : "capture", strerror(errno));
        return -1;
    }
    *out = fmt.fmt.pix_mp;
    return 0;
}

struct drm_mode_create_dumb {
    uint32_t height;
    uint32_t width;
    uint32_t bpp;
    uint32_t flags;
    uint32_t handle;
    uint32_t pitch;
    uint64_t size;
};

struct drm_mode_map_dumb {
    uint32_t handle;
    uint32_t pad;
    uint64_t offset;
};

struct drm_prime_handle {
    uint32_t handle;
    uint32_t flags;
    int32_t fd;
};

/* 用 _IOWR 现场计算，避免手抄 ioctl 号出错。 */
#define DRM_IOCTL_MODE_CREATE_DUMB _IOWR('d', 0xb2, struct drm_mode_create_dumb)
#define DRM_IOCTL_MODE_MAP_DUMB _IOWR('d', 0xb3, struct drm_mode_map_dumb)
#define DRM_IOCTL_PRIME_HANDLE_TO_FD _IOWR('d', 0x2d, struct drm_prime_handle)

static int g_drm_card = -1;

/*
 * 分配和 C2 目标同类型的 DRM dumb buffer：
 *   - prime fd 交给 RGA 导入；
 *   - CPU 访问必须走 DRM_IOCTL_MODE_MAP_DUMB + mmap(card fd)，
 *     prime fd 本身不能直接 mmap（rockchip GEM 的 IOMMU 路径没有 vaddr）。
 */
static int alloc_drm_buf(const char* card_path, size_t size, void** out_addr) {
    if (g_drm_card < 0) {
        g_drm_card = open(card_path, O_RDWR | O_CLOEXEC);
    }
    if (g_drm_card < 0) {
        fprintf(stderr, "open %s failed: %s\n", card_path, strerror(errno));
        return -1;
    }
    if (size % DRM_DUMB_STRIDE != 0) {
        fprintf(stderr, "size %zu not divisible by stride %d\n", size, DRM_DUMB_STRIDE);
        return -1;
    }
    struct drm_mode_create_dumb dumb;
    memset(&dumb, 0, sizeof(dumb));
    dumb.width = DRM_DUMB_STRIDE;
    dumb.height = size / DRM_DUMB_STRIDE;
    dumb.bpp = 8;
    if (xioctl(g_drm_card, DRM_IOCTL_MODE_CREATE_DUMB, &dumb) < 0) {
        fprintf(stderr, "CREATE_DUMB(%zu) failed: %s\n", size, strerror(errno));
        return -1;
    }

    struct drm_mode_map_dumb map_dumb;
    memset(&map_dumb, 0, sizeof(map_dumb));
    map_dumb.handle = dumb.handle;
    if (xioctl(g_drm_card, DRM_IOCTL_MODE_MAP_DUMB, &map_dumb) < 0) {
        fprintf(stderr, "MAP_DUMB failed: %s\n", strerror(errno));
        return -1;
    }
    void* addr = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, g_drm_card,
                      map_dumb.offset);
    if (addr == MAP_FAILED) {
        fprintf(stderr, "mmap dumb(offset=%llu) failed: %s\n",
                (unsigned long long)map_dumb.offset, strerror(errno));
        return -1;
    }
    *out_addr = addr;

    struct drm_prime_handle prime;
    memset(&prime, 0, sizeof(prime));
    prime.handle = dumb.handle;
    /* DRM_RDWR = (1 << 1)；不能直接传 Linux 的 O_* 标志。 */
    prime.flags = 0x2;
    if (xioctl(g_drm_card, DRM_IOCTL_PRIME_HANDLE_TO_FD, &prime) < 0) {
        fprintf(stderr, "PRIME_HANDLE_TO_FD failed: %s\n", strerror(errno));
        return -1;
    }
    if (prime.fd < 0) {
        fprintf(stderr, "PRIME_HANDLE_TO_FD returned invalid fd %d (errno %s)\n", prime.fd,
                strerror(errno));
        return -1;
    }
    return prime.fd;
}

/*
 * 通过 /proc/self/pagemap 读一段映射背后的物理地址。
 *
 * RGA2 内部 MMU 只有 32 位物理地址；高于 4GB 的页会被 DMA 层的 swiotlb
 * 弹跳缓冲接管，写方向的 copy-back 一旦缺失，用户态就看不到任何写入。
 */
static void dump_pagemap(const char* tag, const void* addr, size_t size) {
    int fd = open("/proc/self/pagemap", O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        printf("  %s pagemap: open failed: %s\n", tag, strerror(errno));
        return;
    }
    const uintptr_t base = (uintptr_t)addr;
    const size_t pages = size / 4096;
    size_t above4g = 0, present = 0;
    uint64_t min = UINT64_MAX, max = 0;
    for (size_t i = 0; i < pages; i++) {
        uint64_t v = 0;
        off_t off = (off_t)(((base + i * 4096) / 4096) * 8);
        if (pread(fd, &v, sizeof(v), off) != (ssize_t)sizeof(v)) {
            continue;
        }
        if (!(v & (1ULL << 63))) {
            continue;
        }
        uint64_t phys = (v & ((1ULL << 55) - 1)) << 12;
        present++;
        if (phys >= (1ULL << 32)) {
            above4g++;
        }
        if (phys < min) {
            min = phys;
        }
        if (phys > max) {
            max = phys;
        }
    }
    close(fd);
    if (!present) {
        printf("  %s pagemap: no present pages (need root?)\n", tag);
        return;
    }
    printf("  %s pagemap: pages=%zu present=%zu above4g=%zu phys=0x%" PRIx64 "~0x%" PRIx64
           "\n",
           tag, pages, present, above4g, min, max);
}

static int alloc_dmabuf(const char* heap_path, size_t size) {
    int heap = open(heap_path, O_RDONLY | O_CLOEXEC);
    if (heap < 0) {
        fprintf(stderr, "open %s failed: %s\n", heap_path, strerror(errno));
        return -1;
    }
    struct dma_heap_allocation_data data;
    memset(&data, 0, sizeof(data));
    data.len = size;
    data.fd_flags = O_RDWR | O_CLOEXEC;
    data.heap_flags = 0;
    if (xioctl(heap, DMA_HEAP_IOCTL_ALLOC, &data) < 0) {
        fprintf(stderr, "DMA_HEAP_IOCTL_ALLOC(%zu) failed: %s\n", size, strerror(errno));
        close(heap);
        return -1;
    }
    close(heap);
    return (int)data.fd;
}

static int dmabuf_sync(int fd, uint64_t flags) {
    struct dma_buf_sync sync;
    memset(&sync, 0, sizeof(sync));
    sync.flags = flags;
    return xioctl(fd, DMA_BUF_IOCTL_SYNC, &sync);
}

int main(int argc, char** argv) {
    if (argc < 4) {
        fprintf(stderr, "usage: %s <width> <height> <frames> [mmap|dmabuf]\n", argv[0]);
        return 2;
    }
    const uint32_t width = (uint32_t)strtoul(argv[1], NULL, 0);
    const uint32_t height = (uint32_t)strtoul(argv[2], NULL, 0);
    const int frames = atoi(argv[3]);
    const int use_dmabuf = (argc > 4 && strcmp(argv[4], "dmabuf") == 0);
    const char* dev_path = getenv("RGA_DEV");
    if (dev_path == NULL) {
        dev_path = DEV_DEFAULT;
    }
    // 默认两边都用 CMA；可用 RGA_SRC_HEAP / RGA_DST_HEAP 分别指定，
    // 例如 RGA_DST_HEAP=/dev/dma_heap/system 复现 4GB 以上的目标 buffer。
    const char* src_heap = getenv("RGA_SRC_HEAP");
    if (src_heap == NULL) {
        src_heap = HEAP_DEFAULT;
    }
    const char* dst_heap = getenv("RGA_DST_HEAP");
    if (dst_heap == NULL) {
        dst_heap = HEAP_DEFAULT;
    }
    printf("heap: src=%s dst=%s\n", use_dmabuf ? src_heap : "(driver mmap)",
           use_dmabuf ? dst_heap : "(driver mmap)");

    int fd = open(dev_path, O_RDWR | O_CLOEXEC);
    if (fd < 0) {
        fprintf(stderr, "open %s failed: %s\n", dev_path, strerror(errno));
        return 1;
    }

    struct v4l2_capability cap;
    memset(&cap, 0, sizeof(cap));
    if (xioctl(fd, VIDIOC_QUERYCAP, &cap) < 0) {
        fprintf(stderr, "VIDIOC_QUERYCAP failed: %s\n", strerror(errno));
        return 1;
    }
    printf("device: %s driver=%s card=%s caps=0x%08x\n", dev_path, cap.driver, cap.card,
           cap.capabilities);
    if (!(cap.capabilities & V4L2_CAP_VIDEO_M2M_MPLANE)) {
        fprintf(stderr, "not an mplane mem2mem device\n");
        return 1;
    }

    struct v4l2_pix_format_mplane src_fmt, dst_fmt;
    if (set_fmt(fd, V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE, V4L2_PIX_FMT_NV12, width, height,
                &src_fmt) < 0 ||
        set_fmt(fd, V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE, V4L2_PIX_FMT_YVU420, width, height,
                &dst_fmt) < 0) {
        return 1;
    }
    printf("output : NV12 %ux%u planes=%u bpl=%u size=%u\n", src_fmt.width, src_fmt.height,
           src_fmt.num_planes, src_fmt.plane_fmt[0].bytesperline,
           src_fmt.plane_fmt[0].sizeimage);
    printf("capture: YVU420 %ux%u planes=%u bpl=%u size=%u\n", dst_fmt.width, dst_fmt.height,
           dst_fmt.num_planes, dst_fmt.plane_fmt[0].bytesperline,
           dst_fmt.plane_fmt[0].sizeimage);

    const size_t src_size = src_fmt.plane_fmt[0].sizeimage;
    const size_t dst_size = dst_fmt.plane_fmt[0].sizeimage;

    enum v4l2_buf_type types[2] = {V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE,
                                   V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE};
    size_t sizes[2] = {src_size, dst_size};
    struct buffer bufs[2][NUM_BUFS];
    memset(bufs, 0, sizeof(bufs));

    for (int q = 0; q < 2; q++) {
        struct v4l2_requestbuffers req;
        memset(&req, 0, sizeof(req));
        req.count = NUM_BUFS;
        req.type = types[q];
        req.memory = use_dmabuf ? V4L2_MEMORY_DMABUF : V4L2_MEMORY_MMAP;
        if (xioctl(fd, VIDIOC_REQBUFS, &req) < 0) {
            fprintf(stderr, "VIDIOC_REQBUFS(%d) failed: %s\n", q, strerror(errno));
            return 1;
        }
        for (int i = 0; i < NUM_BUFS; i++) {
            bufs[q][i].length = sizes[q];
            if (use_dmabuf) {
                // 故意多分配 256KB：复现 rkvdec capture buffer 比 sizeimage 大的
                // 情况，用来验证 RGA 驱动对“更大的 dmabuf”的处理。
                // DRM dumb 需要能整除 stride，按精确尺寸分配。
                const char* heap = q == 0 ? src_heap : dst_heap;
                if (strcmp(heap, "drm") == 0) {
                    bufs[q][i].dmabuf_fd =
                        alloc_drm_buf(DRM_CARD_DEFAULT, sizes[q], &bufs[q][i].addr);
                } else {
                    const size_t alloc_size = sizes[q] + 256 * 1024;
                    bufs[q][i].dmabuf_fd = alloc_dmabuf(heap, alloc_size);
                    if (bufs[q][i].dmabuf_fd >= 0) {
                        bufs[q][i].addr = mmap(NULL, sizes[q], PROT_READ | PROT_WRITE,
                                               MAP_SHARED, bufs[q][i].dmabuf_fd, 0);
                        if (bufs[q][i].addr == MAP_FAILED) {
                            bufs[q][i].addr = NULL;
                        }
                    }
                }
                if (bufs[q][i].dmabuf_fd < 0 || bufs[q][i].addr == NULL) {
                    fprintf(stderr, "alloc buffer(%d) failed\n", q);
                    return 1;
                }
            } else {
                struct v4l2_buffer b;
                struct v4l2_plane planes[VIDEO_MAX_PLANES];
                memset(&b, 0, sizeof(b));
                memset(planes, 0, sizeof(planes));
                b.type = types[q];
                b.memory = V4L2_MEMORY_MMAP;
                b.index = i;
                b.length = 1;
                b.m.planes = planes;
                if (xioctl(fd, VIDIOC_QUERYBUF, &b) < 0) {
                    fprintf(stderr, "VIDIOC_QUERYBUF(%d,%d) failed: %s\n", q, i, strerror(errno));
                    return 1;
                }
                bufs[q][i].length = planes[0].length;
                bufs[q][i].addr = mmap(NULL, planes[0].length, PROT_READ | PROT_WRITE,
                                       MAP_SHARED, fd, planes[0].m.mem_offset);
                if (bufs[q][i].addr == MAP_FAILED) {
                    fprintf(stderr, "mmap(%d,%d) failed: %s\n", q, i, strerror(errno));
                    return 1;
                }
                bufs[q][i].dmabuf_fd = -1;
            }
            printf("buf[%d][%d] %s len=%zu fd=%d\n", q, i, use_dmabuf ? "dmabuf" : "mmap",
                   bufs[q][i].length, bufs[q][i].dmabuf_fd);
            if (i == 0 && bufs[q][i].addr) {
                char tag[32];
                snprintf(tag, sizeof(tag), "q%d", q);
                dump_pagemap(tag, bufs[q][i].addr, (size_t)sizes[q]);
            }
        }
    }

    // 源：只填第一行（Y=0x40，UV 交织 U=0x50 / V=0x60），其余保持 0。
    // 这样只要源里出现大块非 0，就说明 RGA 把结果写回了源（dst 页表未生效）。
    for (int i = 0; i < NUM_BUFS; i++) {
        if (use_dmabuf) {
            dmabuf_sync(bufs[0][i].dmabuf_fd, DMA_BUF_SYNC_START | DMA_BUF_SYNC_WRITE);
        }
        uint8_t* p = bufs[0][i].addr;
        size_t ysize = (size_t)width * height;
        memset(p, 0, (size_t)src_size);
        memset(p, 0x40, (size_t)width);
        for (size_t j = 0; j + 1 < (size_t)width; j += 2) {
            p[ysize + j] = 0x50;
            p[ysize + j + 1] = 0x60;
        }
        if (use_dmabuf) {
            dmabuf_sync(bufs[0][i].dmabuf_fd, DMA_BUF_SYNC_END | DMA_BUF_SYNC_WRITE);
        }
    }

    // 目标先填 0x5A：读回 0x5A 说明 RGA 一个字都没写（而不是“写了 0”）。
    for (int i = 0; i < NUM_BUFS; i++) {
        if (use_dmabuf) {
            dmabuf_sync(bufs[1][i].dmabuf_fd, DMA_BUF_SYNC_START | DMA_BUF_SYNC_WRITE);
        }
        memset(bufs[1][i].addr, 0x5A, (size_t)dst_size);
        if (use_dmabuf) {
            dmabuf_sync(bufs[1][i].dmabuf_fd, DMA_BUF_SYNC_END | DMA_BUF_SYNC_WRITE);
        }
    }

    for (int q = 0; q < 2; q++) {
        enum v4l2_buf_type type = types[q];
        if (xioctl(fd, VIDIOC_STREAMON, &type) < 0) {
            fprintf(stderr, "VIDIOC_STREAMON(%d) failed: %s\n", q, strerror(errno));
            return 1;
        }
    }

    int64_t t0 = now_ns();
    int ok = 0;
    for (int f = 0; f < frames; f++) {
        int si = f % NUM_BUFS;
        int di = f % NUM_BUFS;

        for (int q = 0; q < 2; q++) {
            struct v4l2_buffer b;
            struct v4l2_plane planes[VIDEO_MAX_PLANES];
            memset(&b, 0, sizeof(b));
            memset(planes, 0, sizeof(planes));
            int idx = q == 0 ? si : di;
            b.type = types[q];
            b.memory = use_dmabuf ? V4L2_MEMORY_DMABUF : V4L2_MEMORY_MMAP;
            b.index = idx;
            b.length = 1;
            b.m.planes = planes;
            planes[0].length = (uint32_t)bufs[q][idx].length;
            planes[0].bytesused = (uint32_t)bufs[q][idx].length;
            if (use_dmabuf) {
                planes[0].m.fd = bufs[q][idx].dmabuf_fd;
            }
            if (xioctl(fd, VIDIOC_QBUF, &b) < 0) {
                fprintf(stderr, "frame %d QBUF(q=%d,idx=%d) failed: %s\n", f, q, idx,
                        strerror(errno));
                return 1;
            }
        }

        struct pollfd pfd = {.fd = fd, .events = POLLIN | POLLOUT};
        int prc = poll(&pfd, 1, 2000);
        if (prc < 0) {
            fprintf(stderr, "poll failed: %s\n", strerror(errno));
            return 1;
        }
        if (prc == 0) {
            fprintf(stderr, "frame %d timed out\n", f);
            return 1;
        }

        for (int q = 0; q < 2; q++) {
            struct v4l2_buffer b;
            struct v4l2_plane planes[VIDEO_MAX_PLANES];
            memset(&b, 0, sizeof(b));
            memset(planes, 0, sizeof(planes));
            b.type = types[q];
            b.memory = use_dmabuf ? V4L2_MEMORY_DMABUF : V4L2_MEMORY_MMAP;
            b.length = 1;
            b.m.planes = planes;
            int rc;
            int retry = 0;
            for (;;) {
                rc = ioctl(fd, VIDIOC_DQBUF, &b);
                if (rc == 0) {
                    break;
                }
                if (errno == EINTR) {
                    continue;
                }
                if (errno == EAGAIN && retry++ < 20) {
                    struct pollfd wait = {.fd = fd, .events = POLLIN | POLLOUT};
                    poll(&wait, 1, 2000);
                    continue;
                }
                fprintf(stderr, "frame %d DQBUF(q=%d) failed: %s\n", f, q, strerror(errno));
                return 1;
            }
            if (q == 1) {
                di = (int)b.index;
            } else {
                si = (int)b.index;
            }
        }

        if (f < 2) {
            size_t ysize = (size_t)width * height;
            // 两个目标 buffer 都读：排除“写进了另一个 buffer”。
            for (int i = 0; i < NUM_BUFS; i++) {
                if (use_dmabuf) {
                    dmabuf_sync(bufs[1][i].dmabuf_fd, DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ);
                }
                uint8_t* dp = bufs[1][i].addr;
                printf("  dst[%d]: Y=0x%02x Cr=0x%02x Cb=0x%02x\n", i, dp[0], dp[ysize],
                       dp[ysize + ysize / 4]);
                if (use_dmabuf) {
                    dmabuf_sync(bufs[1][i].dmabuf_fd, DMA_BUF_SYNC_END | DMA_BUF_SYNC_READ);
                }
            }

            // 源里第一行之外若有大块非 0，说明 RGA 把结果写进了源。
            size_t src_nz = 0;
            uint8_t* sp = bufs[0][si].addr;
            for (size_t off = 2 * (size_t)width; off < (size_t)src_size; off++) {
                if (sp[off]) {
                    src_nz++;
                }
            }
            printf("  src: Y[0]=0x%02x nonzero-beyond-row1=%zu\n", sp[0], src_nz);

            uint8_t* p = bufs[1][di].addr;
            uint8_t y = p[0];
            // V4L2 YVU420：plane1 = Cr，plane2 = Cb（Android YV12 同序）。
            uint8_t v = p[ysize];
            uint8_t u = p[ysize + ysize / 4];
            if (y == 0x5a) {
                size_t hits = 0, first_hit = 0;
                for (size_t off = 0; off + 4096 <= (size_t)dst_size; off += 4096) {
                    if (p[off] == 0x40) {
                        if (!hits)
                            first_hit = off;
                        hits++;
                    }
                }
                printf("  dst[%d] untouched (0x5a), scan 0x40-pages: %zu, first at %zu\n", di,
                       hits, first_hit);
            }
            printf("frame %d dst: Y=0x%02x (want 0x40) plane1(V)=0x%02x (want 0x60) "
                   "plane2(U)=0x%02x (want 0x50) -> %s\n",
                   f, y, v, u, (y == 0x40 && u == 0x50 && v == 0x60) ? "OK" : "MISMATCH");
            ok = (y == 0x40 && u == 0x50 && v == 0x60);
        }
    }
    int64_t t1 = now_ns();

    for (int q = 0; q < 2; q++) {
        enum v4l2_buf_type type = types[q];
        xioctl(fd, VIDIOC_STREAMOFF, &type);
    }

    double ms = (double)(t1 - t0) / 1e6 / frames;
    double bytes = (double)(src_size + dst_size);
    printf("done: %d frames, %.3f ms/frame, %.2f fps, %.2f GB/s (r+w)\n", frames, ms,
           1000.0 / ms, bytes / (ms * 1e6));
    printf("first-frame content: %s\n", ok ? "OK" : "MISMATCH/stale");

    close(fd);
    return ok ? 0 : 1;
}
