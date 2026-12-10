// Copyright 2026 6xyun
//
// 编码器 AFBC 输入闭环测试：rkvdec 解码 → YU08 AFBC dma-buf → VEPU540 编码。
//
// 不经过 CPU 拷贝，也不经过 SurfaceFlinger：解码器 CAPTURE 的 dma-buf 直接
// 以 V4L2_MEMORY_DMABUF 交给 /dev/video（rkvenc），验证驱动 0009 补丁：
//   - AFBC header/body 地址与 stride 配置；
//   - SRC_PROC.afbcd_en / DTRNS_MAP.afbc_bsize；
//   - 与线性 NV12 输入编码结果的画面一致性。
//
// 运行：
//   afbc_encode_test <hevc|h264> <input.annexb> <out.h264|out.h265>
//
// 输入码流必须是 8bit 且只含一帧（VEPU540 不支持 10bit 源；探针只取第一帧
// 就销毁解码器，多帧会在 cros-codecs 里留下未回收的 queued frame）；输出为 Annex-B。

#define LOG_TAG "afbc_encode_test"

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
#include <sys/select.h>
#include <sys/time.h>

#include <linux/videodev2.h>

#include <drm_fourcc.h>
#include <gbm.h>

#include "rkvdec_shim.h"

#define AFBC_MOD_YUV \
    DRM_FORMAT_MOD_ARM_AFBC(AFBC_FORMAT_MOD_BLOCK_SIZE_16x16 | AFBC_FORMAT_MOD_SPARSE)

/* 与驱动 rkvenc-v4l2.c、DRM_FORMAT_YUV420_8BIT 相同。 */
#define V4L2_PIX_FMT_YU08 v4l2_fourcc('Y', 'U', '0', '8')

#define MAX_BUFS 32

struct gbm_buffer {
    int fd;
    struct gbm_bo *bo;
    uint32_t width;
    uint32_t height;
    uint32_t stride;
    uint64_t size;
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

/* 解码器 CAPTURE 分配回调：minigbm 按 AFBC YU08 布局分配。 */
static int alloc_gbm_afbc(void *user, uint32_t width, uint32_t height, uint32_t size) {
    struct gbm_allocator *alloc = user;
    (void)size;

    if (alloc->count >= MAX_BUFS) {
        fprintf(stderr, "too many capture buffers\n");
        return -1;
    }

    uint64_t modifiers[] = {AFBC_MOD_YUV};
    struct gbm_bo *bo =
            gbm_bo_create_with_modifiers(alloc->device, width, height, alloc->format, modifiers, 1);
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
    buf->size = actual > 0 ? (uint64_t)actual : 0;

    printf("capture[%d]: %ux%u pitch=%u（线性等效）size=%" PRIu64 "（minigbm AFBC）\n",
           alloc->count - 1, width, height, buf->stride, buf->size);
    return fd;
}

static void print_fourcc(uint32_t f, char out[5]) {
    out[0] = (char)(f & 0xff);
    out[1] = (char)((f >> 8) & 0xff);
    out[2] = (char)((f >> 16) & 0xff);
    out[3] = (char)((f >> 24) & 0xff);
    out[4] = 0;
}

static int read_file(const char *path, uint8_t **out, size_t *out_size) {
    FILE *f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "open %s failed: %s\n", path, strerror(errno));
        return -1;
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return -1;
    }
    long size = ftell(f);
    if (size <= 0) {
        fclose(f);
        return -1;
    }
    rewind(f);
    uint8_t *buf = malloc((size_t)size);
    if (!buf) {
        fclose(f);
        return -1;
    }
    if (fread(buf, 1, (size_t)size, f) != (size_t)size) {
        free(buf);
        fclose(f);
        return -1;
    }
    fclose(f);
    *out = buf;
    *out_size = (size_t)size;
    return 0;
}

static int xioctl(int fd, unsigned long req, void *arg, const char *what) {
    int r;
    do {
        r = ioctl(fd, req, arg);
    } while (r == -1 && errno == EINTR);
    if (r == -1) {
        fprintf(stderr, "%s failed: %s\n", what, strerror(errno));
    }
    return r;
}

static int find_encoder(void) {
    for (int i = 0; i < 64; i++) {
        char path[32];
        snprintf(path, sizeof(path), "/dev/video%d", i);
        int fd = open(path, O_RDWR | O_CLOEXEC);
        if (fd < 0) {
            continue;
        }
        struct v4l2_capability cap;
        memset(&cap, 0, sizeof(cap));
        if (ioctl(fd, VIDIOC_QUERYCAP, &cap) == 0 && strcmp((char *)cap.driver, "rkvenc") == 0) {
            printf("encoder: %s driver=%s card=%s\n", path, cap.driver, cap.card);
            return fd;
        }
        close(fd);
    }
    return -1;
}

static int set_fmt(int fd, enum v4l2_buf_type type, uint32_t fourcc, uint32_t width,
                   uint32_t height, bool is_capture) {
    struct v4l2_format fmt;
    memset(&fmt, 0, sizeof(fmt));
    fmt.type = type;
    fmt.fmt.pix_mp.width = width;
    fmt.fmt.pix_mp.height = height;
    fmt.fmt.pix_mp.pixelformat = fourcc;
    fmt.fmt.pix_mp.field = V4L2_FIELD_NONE;
    fmt.fmt.pix_mp.num_planes = 1;
    if (is_capture) {
        fmt.fmt.pix_mp.plane_fmt[0].sizeimage = width * height / 2 + (1 << 20);
    }
    if (xioctl(fd, VIDIOC_S_FMT, &fmt, "VIDIOC_S_FMT") < 0) {
        return -1;
    }

    char name[5];
    print_fourcc(fmt.fmt.pix_mp.pixelformat, name);
    printf("%s fmt: %s %ux%u planes=%u bpl=%u size=%u\n",
           is_capture ? "CAPTURE" : "OUTPUT", name, fmt.fmt.pix_mp.width, fmt.fmt.pix_mp.height,
           fmt.fmt.pix_mp.num_planes, fmt.fmt.pix_mp.plane_fmt[0].bytesperline,
           fmt.fmt.pix_mp.plane_fmt[0].sizeimage);

    if (fmt.fmt.pix_mp.pixelformat != fourcc) {
        char want[5];
        print_fourcc(fourcc, want);
        fprintf(stderr,
                "驱动把 %s 回退成了 %s：当前内核很可能没有 rkvenc AFBC 补丁"
                "（kernel/rkvenc-v1/0009），请重新编译并刷入内核/启动镜像\n",
                want, name);
        return -1;
    }
    return 0;
}

int main(int argc, char **argv) {
    if (argc < 4) {
        fprintf(stderr,
                "usage: %s <hevc|h264> <single-frame input.annexb> <out.h264|out.h265>\n",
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

    /* -------- 1. 解码一帧到 AFBC YU08 -------- */
    int drm_fd = open("/dev/dri/card0", O_RDWR | O_CLOEXEC);
    if (drm_fd < 0) {
        fprintf(stderr, "open /dev/dri/card0 failed: %s\n", strerror(errno));
        return 1;
    }

    struct gbm_allocator alloc;
    memset(&alloc, 0, sizeof(alloc));
    alloc.format = DRM_FORMAT_YUV420_8BIT;
    alloc.device = gbm_create_device(drm_fd);
    if (!alloc.device) {
        fprintf(stderr, "gbm_create_device failed\n");
        return 1;
    }

    if (setenv("CROS_CODECS_CAPTURE_FOURCC", "YU08", 1) != 0) {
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
        return 1;
    }
    if (rkvdec_queue(decoder, input, input_size, 0) != RKVDEC_OK) {
        fprintf(stderr, "rkvdec_queue failed\n");
        return 1;
    }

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
        if (rc == RKVDEC_TRY_AGAIN && flushed) {
            break;
        }
    }
    if (!got) {
        fprintf(stderr, "没有取到解码帧\n");
        return 1;
    }

    char name[5];
    print_fourcc(frame.fourcc, name);
    printf("decoded: %ux%u fourcc=%s fd=%d bpl=%u coded_h=%u\n", frame.width, frame.height, name,
           frame.dmabuf_fd, frame.bytesperline, frame.coded_height);
    if (frame.fourcc != DRM_FORMAT_YUV420_8BIT) {
        fprintf(stderr, "解码输出 fourcc=%s，不是 YU08（检查 CROS_CODECS_CAPTURE_FOURCC）\n", name);
        return 1;
    }

    struct gbm_buffer *buf = find_buffer(&alloc, frame.dmabuf_fd);
    if (!buf) {
        fprintf(stderr, "找不到 fd=%d 对应的 minigbm buffer\n", frame.dmabuf_fd);
        return 1;
    }

    /* -------- 2. 用同一 dma-buf 做编码输入 -------- */
    int enc_fd = find_encoder();
    if (enc_fd < 0) {
        fprintf(stderr, "找不到 rkvenc 设备\n");
        return 1;
    }

    uint32_t coded = strcmp(argv[1], "h264") == 0 ? V4L2_PIX_FMT_H264 : V4L2_PIX_FMT_HEVC;

    /* 输出（raw）先协商，AFBC 的 header stride 由驱动给出。 */
    if (set_fmt(enc_fd, V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE, V4L2_PIX_FMT_YU08, frame.width,
                frame.height, false) < 0) {
        return 1;
    }

    struct v4l2_selection sel;
    memset(&sel, 0, sizeof(sel));
    sel.type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
    sel.target = V4L2_SEL_TGT_CROP;
    sel.r.width = frame.width;
    sel.r.height = frame.height;
    if (xioctl(enc_fd, VIDIOC_S_SELECTION, &sel, "VIDIOC_S_SELECTION") < 0) {
        return 1;
    }

    if (set_fmt(enc_fd, V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE, coded, frame.width, frame.height,
                true) < 0) {
        return 1;
    }

    struct v4l2_control ctrl;
    memset(&ctrl, 0, sizeof(ctrl));
    ctrl.id = V4L2_CID_MPEG_VIDEO_BITRATE;
    ctrl.value = 8000000;
    ioctl(enc_fd, VIDIOC_S_CTRL, &ctrl);

    /* OUTPUT：1 个 DMABUF。 */
    struct v4l2_requestbuffers req;
    memset(&req, 0, sizeof(req));
    req.count = 1;
    req.type = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE;
    req.memory = V4L2_MEMORY_DMABUF;
    if (xioctl(enc_fd, VIDIOC_REQBUFS, &req, "REQBUFS(OUTPUT)") < 0) {
        return 1;
    }

    /* CAPTURE：1 个 MMAP 码流缓冲。 */
    memset(&req, 0, sizeof(req));
    req.count = 1;
    req.type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
    req.memory = V4L2_MEMORY_MMAP;
    if (xioctl(enc_fd, VIDIOC_REQBUFS, &req, "REQBUFS(CAPTURE)") < 0) {
        return 1;
    }

    struct v4l2_buffer cap_buf;
    struct v4l2_plane cap_plane;
    memset(&cap_buf, 0, sizeof(cap_buf));
    memset(&cap_plane, 0, sizeof(cap_plane));
    cap_buf.type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
    cap_buf.memory = V4L2_MEMORY_MMAP;
    cap_buf.index = 0;
    cap_buf.m.planes = &cap_plane;
    cap_buf.length = 1;
    if (xioctl(enc_fd, VIDIOC_QUERYBUF, &cap_buf, "QUERYBUF(CAPTURE)") < 0) {
        return 1;
    }
    void *cap_map = mmap(NULL, cap_plane.length, PROT_READ | PROT_WRITE, MAP_SHARED, enc_fd,
                         cap_plane.m.mem_offset);
    if (cap_map == MAP_FAILED) {
        fprintf(stderr, "mmap capture failed: %s\n", strerror(errno));
        return 1;
    }

    struct v4l2_buffer out_buf;
    struct v4l2_plane out_plane;
    memset(&out_buf, 0, sizeof(out_buf));
    memset(&out_plane, 0, sizeof(out_plane));
    out_buf.type = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE;
    out_buf.memory = V4L2_MEMORY_DMABUF;
    out_buf.index = 0;
    out_buf.m.planes = &out_plane;
    out_buf.length = 1;
    out_plane.m.fd = frame.dmabuf_fd;
    out_plane.length = (uint32_t)buf->size;
    out_plane.bytesused = (uint32_t)buf->size;
    if (xioctl(enc_fd, VIDIOC_QBUF, &out_buf, "QBUF(OUTPUT)") < 0) {
        return 1;
    }

    memset(&cap_buf, 0, sizeof(cap_buf));
    memset(&cap_plane, 0, sizeof(cap_plane));
    cap_buf.type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
    cap_buf.memory = V4L2_MEMORY_MMAP;
    cap_buf.index = 0;
    cap_buf.m.planes = &cap_plane;
    cap_buf.length = 1;
    if (xioctl(enc_fd, VIDIOC_QBUF, &cap_buf, "QBUF(CAPTURE)") < 0) {
        return 1;
    }

    enum v4l2_buf_type type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
    if (xioctl(enc_fd, VIDIOC_STREAMON, &type, "STREAMON(CAPTURE)") < 0) {
        return 1;
    }
    type = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE;
    if (xioctl(enc_fd, VIDIOC_STREAMON, &type, "STREAMON(OUTPUT)") < 0) {
        return 1;
    }

    fd_set fds;
    FD_ZERO(&fds);
    FD_SET(enc_fd, &fds);
    struct timeval tv = {.tv_sec = 5, .tv_usec = 0};
    int ready = select(enc_fd + 1, &fds, NULL, NULL, &tv);
    if (ready <= 0) {
        fprintf(stderr, "等待编码结果超时（ready=%d, errno=%s）\n", ready, strerror(errno));
        return 1;
    }

    memset(&cap_buf, 0, sizeof(cap_buf));
    memset(&cap_plane, 0, sizeof(cap_plane));
    cap_buf.type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
    cap_buf.memory = V4L2_MEMORY_MMAP;
    cap_buf.index = 0;
    cap_buf.m.planes = &cap_plane;
    cap_buf.length = 1;
    if (xioctl(enc_fd, VIDIOC_DQBUF, &cap_buf, "DQBUF(CAPTURE)") < 0) {
        return 1;
    }
    printf("encoded: bytesused=%u\n", cap_plane.bytesused);
    if (cap_plane.bytesused == 0) {
        fprintf(stderr, "编码结果为空\n");
        return 1;
    }

    FILE *out = fopen(argv[3], "wb");
    if (!out) {
        fprintf(stderr, "open %s failed: %s\n", argv[3], strerror(errno));
        return 1;
    }
    if (fwrite(cap_map, 1, cap_plane.bytesused, out) != cap_plane.bytesused) {
        fprintf(stderr, "write %s failed\n", argv[3]);
        fclose(out);
        return 1;
    }
    fclose(out);
    printf("wrote %u bytes to %s\n", cap_plane.bytesused, argv[3]);

    rkvdec_drop_frame(decoder);
    rkvdec_destroy(decoder);
    free(input);
    close(enc_fd);
    munmap(cap_map, cap_plane.length);
    gbm_device_destroy(alloc.device);
    close(drm_fd);
    printf("done\n");
    return 0;
}
