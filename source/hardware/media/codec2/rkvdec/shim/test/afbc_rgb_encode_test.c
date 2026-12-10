// Copyright 2026 6xyun
//
// RGB AFBC 编码输入探针：minigbm 分配 ABGR8888 + 标准 AFBC（16x16|YTR|SPARSE），
// EGL 写入四象限图案，然后以 V4L2 fourcc AB08 交给 VEPU541 编码。
//
// 目的：验证 kernel/rkvenc-v1/0010 驱动补丁（RGB AFBC 输入、header stride、
// plane size、BGRA8888 CSC + AFBCD_EN）。不经过 gralloc / SurfaceFlinger。
//
// 运行：
//   afbc_rgb_encode_test <hevc|h264> <out.h264|out.h265> [width] [height]
//
// 输出为 Annex-B；成功打印 "encoded: bytesused=N"。

#define LOG_TAG "afbc_rgb_encode_test"

#include <dlfcn.h>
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

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>

#define AFBC_MOD_RGB                                                                                \
    DRM_FORMAT_MOD_ARM_AFBC(AFBC_FORMAT_MOD_BLOCK_SIZE_16x16 | AFBC_FORMAT_MOD_YTR |              \
                            AFBC_FORMAT_MOD_SPARSE)
#define V4L2_PIX_FMT_AB08 v4l2_fourcc('A', 'B', '0', '8')

typedef EGLImageKHR (*create_image_fn)(EGLDisplay, EGLContext, EGLenum, EGLClientBuffer,
                                       const EGLint *);
typedef EGLBoolean (*destroy_image_fn)(EGLDisplay, EGLImageKHR);
typedef void (*image_target_texture_fn)(GLenum, GLeglImageOES);

struct egl_env {
    EGLDisplay dpy;
    EGLContext ctx;
    EGLSurface surf;
};

static create_image_fn g_create_image;
static destroy_image_fn g_destroy_image;
static image_target_texture_fn g_image_target_texture;

static void print_fourcc(uint32_t f, char out[5]) {
    out[0] = (char)(f & 0xff);
    out[1] = (char)((f >> 8) & 0xff);
    out[2] = (char)((f >> 16) & 0xff);
    out[3] = (char)((f >> 24) & 0xff);
    out[4] = 0;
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
                "驱动把 %s 回退成了 %s：当前内核很可能没有 rkvenc RGB AFBC 补丁"
                "（kernel/rkvenc-v1/0010），请重新编译并刷入内核/启动镜像\n",
                want, name);
        return -1;
    }
    return 0;
}

static int egl_setup(struct egl_env *env) {
    memset(env, 0, sizeof(*env));
    env->dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (env->dpy == EGL_NO_DISPLAY) {
        fprintf(stderr, "eglGetDisplay failed: 0x%x\n", eglGetError());
        return -1;
    }
    EGLint major = 0;
    EGLint minor = 0;
    if (eglInitialize(env->dpy, &major, &minor) != EGL_TRUE) {
        fprintf(stderr, "eglInitialize failed: 0x%x\n", eglGetError());
        return -1;
    }
    g_create_image = (create_image_fn)eglGetProcAddress("eglCreateImageKHR");
    g_destroy_image = (destroy_image_fn)eglGetProcAddress("eglDestroyImageKHR");
    g_image_target_texture =
            (image_target_texture_fn)eglGetProcAddress("glEGLImageTargetTexture2DOES");
    if (!g_create_image || !g_destroy_image || !g_image_target_texture) {
        fprintf(stderr, "缺少 EGL dma-buf import 扩展\n");
        return -1;
    }

    const EGLint cfg_attrs[] = {
            EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
            EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
            EGL_NONE,
    };
    EGLConfig cfg;
    EGLint n_cfg = 0;
    if (eglChooseConfig(env->dpy, cfg_attrs, &cfg, 1, &n_cfg) != EGL_TRUE || n_cfg == 0) {
        fprintf(stderr, "eglChooseConfig failed: 0x%x\n", eglGetError());
        return -1;
    }
    const EGLint pb_attrs[] = {EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE};
    env->surf = eglCreatePbufferSurface(env->dpy, cfg, pb_attrs);
    if (env->surf == EGL_NO_SURFACE) {
        fprintf(stderr, "eglCreatePbufferSurface failed: 0x%x\n", eglGetError());
        return -1;
    }
    const EGLint ctx_attrs[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE};
    env->ctx = eglCreateContext(env->dpy, cfg, EGL_NO_CONTEXT, ctx_attrs);
    if (env->ctx == EGL_NO_CONTEXT) {
        fprintf(stderr, "eglCreateContext failed: 0x%x\n", eglGetError());
        return -1;
    }
    if (eglMakeCurrent(env->dpy, env->surf, env->surf, env->ctx) != EGL_TRUE) {
        fprintf(stderr, "eglMakeCurrent failed: 0x%x\n", eglGetError());
        return -1;
    }
    eglBindAPI(EGL_OPENGL_ES_API);
    printf("GL: renderer=%s version=%s\n", (const char *)glGetString(GL_RENDERER),
           (const char *)glGetString(GL_VERSION));
    return 0;
}

static void egl_teardown(struct egl_env *env) {
    if (env->dpy != NULL) {
        eglMakeCurrent(env->dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        if (env->ctx != EGL_NO_CONTEXT) {
            eglDestroyContext(env->dpy, env->ctx);
        }
        if (env->surf != EGL_NO_SURFACE) {
            eglDestroySurface(env->dpy, env->surf);
        }
        eglTerminate(env->dpy);
    }
}

static int draw_quadrants(uint32_t w, uint32_t h) {
    glViewport(0, 0, (GLsizei)w, (GLsizei)h);
    glDisable(GL_BLEND);
    glDisable(GL_DITHER);
    glDisable(GL_DEPTH_TEST);
    glEnable(GL_SCISSOR_TEST);
    const GLint half_w = (GLint)(w / 2);
    const GLint half_h = (GLint)(h / 2);
    const struct {
        GLint x, y, w, h;
        GLfloat r, g, b;
    } rects[] = {
            {0, 0, half_w, half_h, 1.0f, 0.0f, 0.0f},
            {half_w, 0, (GLint)(w - (uint32_t)half_w), half_h, 0.0f, 1.0f, 0.0f},
            {0, half_h, half_w, (GLint)(h - (uint32_t)half_h), 0.0f, 0.0f, 1.0f},
            {half_w, half_h, (GLint)(w - (uint32_t)half_w), (GLint)(h - (uint32_t)half_h), 1.0f,
             1.0f, 1.0f},
    };
    for (size_t i = 0; i < sizeof(rects) / sizeof(rects[0]); i++) {
        glScissor(rects[i].x, rects[i].y, rects[i].w, rects[i].h);
        glClearColor(rects[i].r, rects[i].g, rects[i].b, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
    }
    glFinish();
    GLenum err = glGetError();
    if (err != GL_NO_ERROR) {
        fprintf(stderr, "GL error: 0x%x\n", err);
        return -1;
    }
    return 0;
}

/* 把 dma-buf 变成 FBO 并画四象限。 */
static int egl_render_into_dmabuf(struct egl_env *env, int dmabuf, uint32_t w, uint32_t h,
                                  uint32_t format, uint64_t modifier, uint32_t pitch,
                                  uint32_t offset) {
    EGLint attrs[32];
    int n = 0;
    attrs[n++] = EGL_WIDTH;
    attrs[n++] = (EGLint)w;
    attrs[n++] = EGL_HEIGHT;
    attrs[n++] = (EGLint)h;
    attrs[n++] = EGL_LINUX_DRM_FOURCC_EXT;
    attrs[n++] = (EGLint)format;
    attrs[n++] = EGL_DMA_BUF_PLANE0_FD_EXT;
    attrs[n++] = dmabuf;
    attrs[n++] = EGL_DMA_BUF_PLANE0_OFFSET_EXT;
    attrs[n++] = (EGLint)offset;
    attrs[n++] = EGL_DMA_BUF_PLANE0_PITCH_EXT;
    attrs[n++] = (EGLint)pitch;
    attrs[n++] = EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT;
    attrs[n++] = (EGLint)(modifier & 0xffffffffu);
    attrs[n++] = EGL_DMA_BUF_PLANE0_MODIFIER_HI_EXT;
    attrs[n++] = (EGLint)(uint32_t)(modifier >> 32);
    attrs[n++] = EGL_NONE;

    EGLImageKHR img =
            g_create_image(env->dpy, EGL_NO_CONTEXT, EGL_LINUX_DMA_BUF_EXT, NULL, attrs);
    if (img == EGL_NO_IMAGE_KHR) {
        fprintf(stderr, "eglCreateImageKHR(dma-buf) failed: 0x%x\n", eglGetError());
        return -1;
    }
    GLuint tex = 0;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    g_image_target_texture(GL_TEXTURE_2D, (GLeglImageOES)img);
    if (glGetError() != GL_NO_ERROR) {
        fprintf(stderr, "glEGLImageTargetTexture2DOES failed\n");
        glDeleteTextures(1, &tex);
        g_destroy_image(env->dpy, img);
        return -1;
    }
    GLuint fbo = 0;
    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        fprintf(stderr, "FBO incomplete\n");
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glDeleteFramebuffers(1, &fbo);
        glDeleteTextures(1, &tex);
        g_destroy_image(env->dpy, img);
        return -1;
    }
    int rc = draw_quadrants(w, h);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glDeleteFramebuffers(1, &fbo);
    glDeleteTextures(1, &tex);
    g_destroy_image(env->dpy, img);
    return rc;
}

int main(int argc, char **argv) {
    if (argc < 3) {
        fprintf(stderr, "usage: %s <hevc|h264> <out.h264|out.h265> [width] [height]\n", argv[0]);
        return 2;
    }
    const bool h264 = strcmp(argv[1], "h264") == 0;
    if (!h264 && strcmp(argv[1], "hevc") != 0) {
        fprintf(stderr, "unknown codec: %s\n", argv[1]);
        return 2;
    }
    const uint32_t width = (argc > 3) ? (uint32_t)atoi(argv[3]) : 1280;
    const uint32_t height = (argc > 4) ? (uint32_t)atoi(argv[4]) : 720;
    const uint32_t coded = h264 ? V4L2_PIX_FMT_H264 : V4L2_PIX_FMT_HEVC;

    int drm_fd = open("/dev/dri/card0", O_RDWR | O_CLOEXEC);
    if (drm_fd < 0) {
        fprintf(stderr, "open /dev/dri/card0 failed: %s\n", strerror(errno));
        return 1;
    }
    struct gbm_device *gbm_dev = gbm_create_device(drm_fd);
    if (gbm_dev == NULL) {
        fprintf(stderr, "gbm_create_device failed\n");
        return 1;
    }
    struct gbm_bo *bo = gbm_bo_create_with_modifiers(gbm_dev, width, height, DRM_FORMAT_ABGR8888,
                                                     (const uint64_t[]){AFBC_MOD_RGB}, 1);
    if (bo == NULL) {
        fprintf(stderr, "gbm 分配 ABGR8888 AFBC 失败: %s\n", strerror(errno));
        return 1;
    }
    const uint64_t bo_modifier = gbm_bo_get_modifier(bo);
    const uint32_t bo_stride = gbm_bo_get_stride(bo);
    const uint32_t bo_offset = gbm_bo_get_offset(bo, 0);
    int dmabuf = gbm_bo_get_fd(bo);
    printf("gbm: format=%08x modifier=0x%016" PRIx64 " stride=%u offset=%u fd=%d\n",
           gbm_bo_get_format(bo), bo_modifier, bo_stride, bo_offset, dmabuf);
    if (bo_modifier != AFBC_MOD_RGB) {
        fprintf(stderr, "minigbm 没有按 AFBC 分配（modifier=0x%016" PRIx64 "）\n", bo_modifier);
        return 1;
    }
    off_t bo_size = lseek(dmabuf, 0, SEEK_END);
    if (bo_size <= 0) {
        fprintf(stderr, "lseek dmabuf failed\n");
        return 1;
    }

    struct egl_env env;
    if (egl_setup(&env) != 0) {
        return 1;
    }
    if (egl_render_into_dmabuf(&env, dmabuf, width, height, DRM_FORMAT_ABGR8888, bo_modifier,
                               bo_stride, bo_offset) != 0) {
        fprintf(stderr, "GPU 写 AFBC 失败\n");
        return 1;
    }
    printf("GPU 写 AFBC 完成: %ux%u\n", width, height);

    int enc_fd = find_encoder();
    if (enc_fd < 0) {
        fprintf(stderr, "找不到 rkvenc 设备\n");
        return 1;
    }
    if (set_fmt(enc_fd, V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE, V4L2_PIX_FMT_AB08, width, height,
                false) < 0) {
        return 1;
    }
    struct v4l2_selection sel;
    memset(&sel, 0, sizeof(sel));
    sel.type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
    sel.target = V4L2_SEL_TGT_CROP;
    sel.r.width = width;
    sel.r.height = height;
    if (xioctl(enc_fd, VIDIOC_S_SELECTION, &sel, "VIDIOC_S_SELECTION") < 0) {
        return 1;
    }
    if (set_fmt(enc_fd, V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE, coded, width, height, true) < 0) {
        return 1;
    }
    struct v4l2_control ctrl;
    memset(&ctrl, 0, sizeof(ctrl));
    ctrl.id = V4L2_CID_MPEG_VIDEO_BITRATE;
    ctrl.value = 8000000;
    ioctl(enc_fd, VIDIOC_S_CTRL, &ctrl);

    struct v4l2_requestbuffers req;
    memset(&req, 0, sizeof(req));
    req.count = 1;
    req.type = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE;
    req.memory = V4L2_MEMORY_DMABUF;
    if (xioctl(enc_fd, VIDIOC_REQBUFS, &req, "REQBUFS(OUTPUT)") < 0) {
        return 1;
    }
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
    out_plane.m.fd = dmabuf;
    out_plane.length = (uint32_t)bo_size;
    out_plane.bytesused = (uint32_t)bo_size;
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
        fprintf(stderr, "等待编码结果超时（ready=%d, %s）\n", ready, strerror(errno));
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
    FILE *out = fopen(argv[2], "wb");
    if (!out) {
        fprintf(stderr, "open %s failed: %s\n", argv[2], strerror(errno));
        return 1;
    }
    if (fwrite(cap_map, 1, cap_plane.bytesused, out) != cap_plane.bytesused) {
        fprintf(stderr, "write %s failed\n", argv[2]);
        fclose(out);
        return 1;
    }
    fclose(out);
    printf("wrote %u bytes to %s\n", cap_plane.bytesused, argv[2]);

    munmap(cap_map, cap_plane.length);
    close(enc_fd);
    egl_teardown(&env);
    gbm_bo_destroy(bo);
    gbm_device_destroy(gbm_dev);
    close(drm_fd);
    return 0;
}
