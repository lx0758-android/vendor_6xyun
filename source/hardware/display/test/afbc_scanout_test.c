// Copyright 2026 6xyun
//
// VOP2 AFBC 直出探针（不经过 Android 图形栈）。
//
// 目的：在一次运行里钉死 AFBC 接入的三个契约：
//   G0  Mesa/Panfrost 是否为 ABGR8888/ARGB8888 广告 AFBC modifier；
//   G1  minigbm 按 AFBC modifier 分配的缓冲能否被 GPU 写入并被 VOP2 扫描；
//   G2  只开 Cluster 平面（关主平面）时能否整屏出图；
//   G3  颜色与几何是否正确（R/B 交换、边缘块、非 16 对齐宽度）。
//
// 做法：
//   1. 用 minigbm 的 gbm_bo_create_with_modifiers() 按 AFBC modifier 分配；
//   2. 通过 EGLImage 把 dma-buf 变成 GL 纹理/FBO，用 glClear 画四象限；
//   3. glReadPixels 自检 GPU 侧写入是否正确（与显示通路解耦）；
//   4. drmModeAddFB2WithModifiers 建 framebuffer，提交到选中的平面；
//   5. 默认先 SetCrtc 一个黑色线性主平面，再把 AFBC 层叠到 overlay；
//      --cluster-only 时改用原子提交，只开目标平面，验证"无主平面"路径。
//
// 运行前必须先释放 DRM master：
//   stop surfaceflinger
//   stop vendor.hwcomposer-3      # 设备上的实际服务名以 init 为准
// 运行后恢复：
//   start vendor.hwcomposer-3
//   start surfaceflinger
//
// 典型用法：
//   /vendor/bin/afbc_scanout_test                         # 1280x720 AFBC
//   /vendor/bin/afbc_scanout_test --cluster-only          # 只开 AFBC 平面
//   /vendor/bin/afbc_scanout_test --width 1276            # 4 对齐、非 16 对齐
//   /vendor/bin/afbc_scanout_test --width 1278            # 非 4 对齐（看边缘）
//   /vendor/bin/afbc_scanout_test --linear                # 线性基线对照
//   /vendor/bin/afbc_scanout_test --format argb8888
//
// 输出中以 "RESULT " 开头的行可直接 grep，用于记录 G0–G3 结论。

#define LOG_TAG "afbc_scanout"

#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <glob.h>
#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/mount.h>

#include <drm_fourcc.h>
#include <gbm.h>
#include <xf86drm.h>
#include <xf86drmMode.h>

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>

/* 与 minigbm rockchip 后端的 DRM_FORMAT_MOD_ROCKCHIP_AFBC、内核
 * format_modifiers_afbc、Mesa pan_format 中的对应项保持一致：
 * 16x16 超级块 + 稀疏布局 + 无损颜色变换（RGB 必须带 YTR）。 */
#define AFBC_MOD_16X16_YTR_SPARSE                                                     \
    DRM_FORMAT_MOD_ARM_AFBC(AFBC_FORMAT_MOD_BLOCK_SIZE_16x16 |                       \
                            AFBC_FORMAT_MOD_SPARSE | AFBC_FORMAT_MOD_YTR)

/* 供 eglQueryDmaBufModifiersEXT / IN_FORMATS 打印使用。 */
#define MAX_MODIFIERS 64
#define MAX_IN_FORMATS 256

struct options {
    const char *card;
    int crtc_index;      /* -1 表示自动选择 */
    uint32_t width;
    uint32_t height;
    uint32_t format;
    uint64_t modifier;
    bool linear;
    bool cluster_only;
    bool no_scanout;
    bool policy;
    int hold_seconds;
};

struct plane_cap {
    uint32_t plane_id;
    const char *type;
    uint32_t possible_crtcs;
    int n_formats;
    struct {
        uint32_t format;
        uint64_t modifier;
    } entries[MAX_IN_FORMATS];
    bool have_in_formats;
};

static void usage(const char *prog) {
    printf(
        "用法: %s [选项]\n"
        "  --card PATH         DRM 设备，默认 /dev/dri/card0\n"
        "  --crtc N            强制 CRTC 序号（0 起），默认按 connector 自动选\n"
        "  --width N           AFBC 源宽，默认 1280（minigbm 上限 2560）\n"
        "  --height N          AFBC 源高，默认 720\n"
        "  --format NAME       abgr8888（默认，对应 HAL RGBA_8888）|\n"
        "                      argb8888（对应 HAL RGBX_8888）| xrgb8888 |\n"
        "                      xbgr8888 | rgb565 | bgr888 | abgr2101010 |\n"
        "                      xbgr2101010（565/888/2101010 自动 AFBC 已关闭，\n"
        "                      仅用于显式 --modifier 的硬件实验）\n"
        "  --modifier 0x...    自定义 modifier；--linear 等价于 LINEAR\n"
        "  --linear            线性基线对照（不走 AFBC）\n"
        "  --cluster-only      原子提交，只开目标平面（验证无主平面路径）\n"
        "  --no-scanout        不提交显示，只验证分配 + GPU 写入（无需停 SurfaceFlinger）\n"
        "  --policy            只跑 gralloc 准入矩阵（按 usage 断言 AFBC/线性，不碰显示）\n"
        "  --hold N            上屏后保持秒数，默认 8\n",
        prog);
}

static uint32_t parse_fourcc(const char *name) {
    if (strcmp(name, "abgr8888") == 0) {
        return DRM_FORMAT_ABGR8888;
    }
    if (strcmp(name, "argb8888") == 0) {
        return DRM_FORMAT_ARGB8888;
    }
    if (strcmp(name, "xrgb8888") == 0) {
        return DRM_FORMAT_XRGB8888;
    }
    if (strcmp(name, "xbgr8888") == 0) {
        return DRM_FORMAT_XBGR8888;
    }
    if (strcmp(name, "rgb565") == 0) {
        return DRM_FORMAT_RGB565;
    }
    if (strcmp(name, "bgr888") == 0) {
        return DRM_FORMAT_BGR888;
    }
    if (strcmp(name, "abgr2101010") == 0) {
        return DRM_FORMAT_ABGR2101010;
    }
    if (strcmp(name, "xbgr2101010") == 0) {
        return DRM_FORMAT_XBGR2101010;
    }
    return 0;
}

static int parse_args(int argc, char **argv, struct options *opt) {
    memset(opt, 0, sizeof(*opt));
    opt->card = "/dev/dri/card0";
    opt->crtc_index = -1;
    opt->width = 1280;
    opt->height = 720;
    opt->format = DRM_FORMAT_ABGR8888;
    opt->modifier = AFBC_MOD_16X16_YTR_SPARSE;
    opt->hold_seconds = 8;

    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "--card") == 0 && i + 1 < argc) {
            opt->card = argv[++i];
        } else if (strcmp(a, "--crtc") == 0 && i + 1 < argc) {
            opt->crtc_index = atoi(argv[++i]);
        } else if (strcmp(a, "--width") == 0 && i + 1 < argc) {
            opt->width = (uint32_t)strtoul(argv[++i], NULL, 0);
        } else if (strcmp(a, "--height") == 0 && i + 1 < argc) {
            opt->height = (uint32_t)strtoul(argv[++i], NULL, 0);
        } else if (strcmp(a, "--format") == 0 && i + 1 < argc) {
            opt->format = parse_fourcc(argv[++i]);
            if (opt->format == 0) {
                fprintf(stderr, "未知格式: %s\n", argv[i]);
                return -1;
            }
        } else if (strcmp(a, "--modifier") == 0 && i + 1 < argc) {
            opt->modifier = strtoull(argv[++i], NULL, 0);
            opt->linear = (opt->modifier == DRM_FORMAT_MOD_LINEAR);
        } else if (strcmp(a, "--linear") == 0) {
            opt->linear = true;
            opt->modifier = DRM_FORMAT_MOD_LINEAR;
        } else if (strcmp(a, "--cluster-only") == 0) {
            opt->cluster_only = true;
        } else if (strcmp(a, "--no-scanout") == 0) {
            opt->no_scanout = true;
        } else if (strcmp(a, "--policy") == 0) {
            opt->policy = true;
        } else if (strcmp(a, "--hold") == 0 && i + 1 < argc) {
            opt->hold_seconds = atoi(argv[++i]);
        } else if (strcmp(a, "--help") == 0 || strcmp(a, "-h") == 0) {
            usage(argv[0]);
            exit(0);
        } else {
            fprintf(stderr, "未知参数: %s\n", a);
            usage(argv[0]);
            return -1;
        }
    }
    return 0;
}

static void print_fourcc(uint32_t f, char out[5]) {
    out[0] = (char)(f & 0xff);
    out[1] = (char)((f >> 8) & 0xff);
    out[2] = (char)((f >> 16) & 0xff);
    out[3] = (char)((f >> 24) & 0xff);
    out[4] = 0;
}

/* 从平面的 IN_FORMATS blob 里取出 (format, modifier) 组合。 */
static bool load_in_formats(int fd, uint32_t plane_id, struct plane_cap *cap) {
    drmModeObjectProperties *props =
        drmModeObjectGetProperties(fd, plane_id, DRM_MODE_OBJECT_PLANE);
    if (props == NULL) {
        return false;
    }
    bool found = false;
    for (uint32_t i = 0; i < props->count_props && !found; i++) {
        drmModePropertyRes *prop = drmModeGetProperty(fd, props->props[i]);
        if (prop == NULL) {
            continue;
        }
        if (strcmp(prop->name, "IN_FORMATS") == 0) {
            drmModePropertyBlobRes *blob = drmModeGetPropertyBlob(fd, props->prop_values[i]);
            if (blob != NULL && blob->length >= sizeof(struct drm_format_modifier_blob)) {
                const struct drm_format_modifier_blob *head =
                    (const struct drm_format_modifier_blob *)blob->data;
                const uint32_t *formats =
                    (const uint32_t *)((const char *)blob->data + head->formats_offset);
                const struct drm_format_modifier *mods =
                    (const struct drm_format_modifier *)((const char *)blob->data +
                                                         head->modifiers_offset);
                cap->have_in_formats = true;
                for (uint32_t m = 0; m < head->count_modifiers; m++) {
                    for (uint32_t bit = 0; bit < 64; bit++) {
                        if ((mods[m].formats & (1ULL << bit)) == 0) {
                            continue;
                        }
                        const uint32_t idx = mods[m].offset + bit;
                        if (idx >= head->count_formats) {
                            continue;
                        }
                        if (cap->n_formats >= MAX_IN_FORMATS) {
                            continue;
                        }
                        cap->entries[cap->n_formats].format = formats[idx];
                        cap->entries[cap->n_formats].modifier = mods[m].modifier;
                        cap->n_formats++;
                    }
                }
                found = true;
            }
            if (blob != NULL) {
                drmModeFreePropertyBlob(blob);
            }
        }
        drmModeFreeProperty(prop);
    }
    drmModeFreeObjectProperties(props);
    return found;
}

static bool plane_supports(const struct plane_cap *cap, uint32_t format, uint64_t modifier) {
    for (int i = 0; i < cap->n_formats; i++) {
        if (cap->entries[i].format == format && cap->entries[i].modifier == modifier) {
            return true;
        }
    }
    return false;
}

/* 打印所有平面的能力，并挑选支持目标 (format, modifier) 的平面。
 * 找不到精确匹配时回退到"支持该 fourcc"的平面，并打印告警——这本身
 * 就是有用的信息（说明驱动没有 advertise 该组合）。 */
static int select_plane(int fd, uint32_t crtc_index, uint32_t format, uint64_t modifier,
                        uint32_t *out_plane, bool *out_exact) {
    drmModePlaneRes *planes = drmModeGetPlaneResources(fd);
    if (planes == NULL) {
        fprintf(stderr, "drmModeGetPlaneResources failed: %s\n", strerror(errno));
        return -1;
    }
    printf("drm: %u 个平面，目标 crtc_index=%u，format=%08x modifier=%016" PRIx64 "\n",
           planes->count_planes, crtc_index, format, modifier);
    uint32_t fallback = 0;
    uint32_t exact = 0;
    for (uint32_t i = 0; i < planes->count_planes; i++) {
        drmModePlane *plane = drmModeGetPlane(fd, planes->planes[i]);
        if (plane == NULL) {
            continue;
        }
        const bool crtc_ok = (plane->possible_crtcs & (1u << crtc_index)) != 0;
        struct plane_cap cap;
        memset(&cap, 0, sizeof(cap));
        cap.plane_id = plane->plane_id;
        cap.possible_crtcs = plane->possible_crtcs;
        cap.type = "?";
        drmModeObjectProperties *props =
            drmModeObjectGetProperties(fd, plane->plane_id, DRM_MODE_OBJECT_PLANE);
        if (props != NULL) {
            for (uint32_t p = 0; p < props->count_props; p++) {
                drmModePropertyRes *prop = drmModeGetProperty(fd, props->props[p]);
                if (prop != NULL && strcmp(prop->name, "type") == 0) {
                    if (props->prop_values[p] == DRM_PLANE_TYPE_PRIMARY) {
                        cap.type = "PRIMARY";
                    } else if (props->prop_values[p] == DRM_PLANE_TYPE_OVERLAY) {
                        cap.type = "OVERLAY";
                    } else if (props->prop_values[p] == DRM_PLANE_TYPE_CURSOR) {
                        cap.type = "CURSOR";
                    }
                }
                if (prop != NULL) {
                    drmModeFreeProperty(prop);
                }
            }
            drmModeFreeObjectProperties(props);
        }
        (void)load_in_formats(fd, plane->plane_id, &cap);

        bool fourcc_ok = false;
        for (uint32_t f = 0; f < plane->count_formats; f++) {
            if (plane->formats[f] == format) {
                fourcc_ok = true;
            }
        }
        printf("plane %u type=%s crtc_ok=%d in_formats=%d 组合数=%d", plane->plane_id, cap.type,
               crtc_ok, cap.have_in_formats, cap.n_formats);
        if (cap.have_in_formats) {
            printf("（本格式: ");
            bool first = true;
            for (int k = 0; k < cap.n_formats; k++) {
                if (cap.entries[k].format != format) {
                    continue;
                }
                printf("%s%016" PRIx64, first ? "" : ",", cap.entries[k].modifier);
                first = false;
            }
            printf("%s）", first ? "无" : "");
        }
        printf("\n");

        if (crtc_ok && plane_supports(&cap, format, modifier)) {
            exact = plane->plane_id;
        } else if (crtc_ok && fourcc_ok && fallback == 0) {
            fallback = plane->plane_id;
        }
        drmModeFreePlane(plane);
        if (exact != 0) {
            break;
        }
    }
    drmModeFreePlaneResources(planes);

    if (exact != 0) {
        *out_plane = exact;
        *out_exact = true;
        return 0;
    }
    if (fallback != 0) {
        *out_plane = fallback;
        *out_exact = false;
        return 0;
    }
    return -1;
}

struct scan_target {
    uint32_t connector_id;
    uint32_t crtc_id;
    uint32_t crtc_index;
    drmModeModeInfo mode;
};

static int pick_scan_target(int fd, drmModeRes *res, int want_crtc, struct scan_target *out) {
    memset(out, 0, sizeof(*out));
    uint32_t crtc_id = 0;
    uint32_t enc_possible_crtcs = 0;

    for (int pass = 0; pass < 2 && out->connector_id == 0; pass++) {
        for (int i = 0; i < res->count_connectors; i++) {
            drmModeConnector *conn = drmModeGetConnector(fd, res->connectors[i]);
            if (conn == NULL) {
                continue;
            }
            printf("connector %u type=%u status=%s modes=%d\n", conn->connector_id,
                   conn->connector_type,
                   conn->connection == DRM_MODE_CONNECTED ? "connected" : "disconnected",
                   conn->count_modes);
            const bool usable =
                conn->count_modes > 0 && (pass == 1 || conn->connection == DRM_MODE_CONNECTED);
            if (usable && out->connector_id == 0) {
                out->connector_id = conn->connector_id;
                out->mode = conn->modes[0];
                for (int e = 0; e < conn->count_encoders; e++) {
                    drmModeEncoder *enc = drmModeGetEncoder(fd, conn->encoders[e]);
                    if (enc == NULL) {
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
            }
            drmModeFreeConnector(conn);
        }
    }
    if (out->connector_id == 0) {
        fprintf(stderr, "找不到可用的 connector\n");
        return -1;
    }
    if (want_crtc >= 0) {
        if (want_crtc >= res->count_crtcs) {
            fprintf(stderr, "无效 crtc index %d（共 %d）\n", want_crtc, res->count_crtcs);
            return -1;
        }
        crtc_id = res->crtcs[want_crtc];
        printf("按 --crtc 强制 index=%d (crtc=%u)\n", want_crtc, crtc_id);
    } else if (crtc_id != 0) {
        printf("encoder 已绑定 crtc=%u，直接沿用\n", crtc_id);
    } else if (enc_possible_crtcs != 0) {
        /* SF/HWC 停止后 encoder 会解绑（crtc_id=0）。此时必须用
         * possible_crtcs 挑，而不能用 res->crtcs[0]：RK3566 的 DSI
         * 只挂在 VP1 上，挑到 VP0 会让 SetCrtc 返回 EINVAL。 */
        int idx = __builtin_ctz(enc_possible_crtcs);
        if (idx >= res->count_crtcs) {
            idx = 0;
        }
        crtc_id = res->crtcs[idx];
        printf("encoder 未绑定，按 possible_crtcs=0x%x 选择 index=%d (crtc=%u)\n",
               enc_possible_crtcs, idx, crtc_id);
    } else if (res->count_crtcs > 0) {
        crtc_id = res->crtcs[0];
        printf("encoder 没有 possible_crtcs，回退 res->crtcs[0] (crtc=%u)\n", crtc_id);
    }
    if (crtc_id == 0) {
        fprintf(stderr, "找不到可用的 CRTC\n");
        return -1;
    }

    out->crtc_id = crtc_id;
    out->crtc_index = 0;
    for (int i = 0; i < res->count_crtcs; i++) {
        if (res->crtcs[i] == crtc_id) {
            out->crtc_index = (uint32_t)i;
        }
    }
    printf("选中 connector=%u crtc=%u(index=%u) mode=%s %ux%u\n", out->connector_id,
           out->crtc_id, out->crtc_index, out->mode.name, out->mode.hdisplay,
           out->mode.vdisplay);
    return 0;
}

/* ---- EGL：G0 能力打印 + G1/G3 写 AFBC ---- */

typedef EGLImageKHR (*create_image_fn)(EGLDisplay, EGLContext, EGLenum, EGLClientBuffer,
                                       const EGLint *);
typedef EGLBoolean (*destroy_image_fn)(EGLDisplay, EGLImageKHR);
typedef void (*image_target_texture_fn)(GLenum, GLeglImageOES);

struct egl_env {
    EGLDisplay dpy;
    EGLContext ctx;
    EGLSurface surf;
};

static PFNEGLQUERYDMABUFMODIFIERSEXTPROC g_query_modifiers;
static create_image_fn g_create_image;
static destroy_image_fn g_destroy_image;
static image_target_texture_fn g_image_target_texture;

static int egl_setup(struct egl_env *env, uint32_t width, uint32_t height) {
    memset(env, 0, sizeof(*env));
    env->dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (env->dpy == EGL_NO_DISPLAY) {
        fprintf(stderr, "eglGetDisplay(EGL_DEFAULT_DISPLAY) failed: 0x%x\n", eglGetError());
        return -1;
    }
    EGLint major = 0;
    EGLint minor = 0;
    if (eglInitialize(env->dpy, &major, &minor) != EGL_TRUE) {
        fprintf(stderr, "eglInitialize failed: 0x%x（检查 ro.hardware.egl 与 /vendor/lib64/egl）\n",
                eglGetError());
        return -1;
    }
    printf("EGL: vendor=%s version=%s %d.%d\n", eglQueryString(env->dpy, EGL_VENDOR),
           eglQueryString(env->dpy, EGL_VERSION), major, minor);
    Dl_info egl_info;
    if (dladdr((void *)eglGetDisplay, &egl_info) != 0) {
        printf("libEGL 实际加载：%s\n", egl_info.dli_fname);
    }

    const char *exts = eglQueryString(env->dpy, EGL_EXTENSIONS);
    const char *client_exts = eglQueryString(EGL_NO_DISPLAY, EGL_EXTENSIONS);
    /* EGL 1.5 起 display 的扩展串只含 display 扩展；DMA-BUF 导入属于
     * client 扩展，要去 EGL_NO_DISPLAY 查，否则会误报不支持。 */
    const bool dma_import =
        (client_exts != NULL && strstr(client_exts, "EGL_EXT_image_dma_buf_import") != NULL) ||
        (exts != NULL && strstr(exts, "EGL_EXT_image_dma_buf_import") != NULL);
    const bool dma_mods =
        (client_exts != NULL &&
         strstr(client_exts, "EGL_EXT_image_dma_buf_import_modifiers") != NULL) ||
        (exts != NULL && strstr(exts, "EGL_EXT_image_dma_buf_import_modifiers") != NULL);
    printf("EGL: 支持 EXT_image_dma_buf_import=%d modifiers=%d\n", dma_import, dma_mods);

    g_query_modifiers = (PFNEGLQUERYDMABUFMODIFIERSEXTPROC)eglGetProcAddress(
        "eglQueryDmaBufModifiersEXT");
    g_create_image = (create_image_fn)eglGetProcAddress("eglCreateImageKHR");
    g_destroy_image = (destroy_image_fn)eglGetProcAddress("eglDestroyImageKHR");
    g_image_target_texture = (image_target_texture_fn)eglGetProcAddress(
        "glEGLImageTargetTexture2DOES");
    if (g_create_image == NULL || g_destroy_image == NULL ||
        g_image_target_texture == NULL) {
        fprintf(stderr, "缺少 eglCreateImageKHR/eglDestroyImageKHR/glEGLImageTargetTexture2DOES\n");
        return -1;
    }

    const EGLint cfg_attrs[] = {
        EGL_SURFACE_TYPE, EGL_PBUFFER_BIT,
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
        EGL_RED_SIZE, 8,
        EGL_GREEN_SIZE, 8,
        EGL_BLUE_SIZE, 8,
        EGL_ALPHA_SIZE, 8,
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
    (void)width;
    (void)height;
    return 0;
}

static void egl_teardown(struct egl_env *env) {
    if (env->dpy == NULL) {
        return;
    }
    eglMakeCurrent(env->dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    if (env->ctx != EGL_NO_CONTEXT) {
        eglDestroyContext(env->dpy, env->ctx);
    }
    if (env->surf != EGL_NO_SURFACE) {
        eglDestroySurface(env->dpy, env->surf);
    }
    eglTerminate(env->dpy);
    env->dpy = NULL;
}

/* G0：把 format 的 modifier 列表打出来。返回是否包含目标 modifier。 */
static bool egl_dump_modifiers(struct egl_env *env, uint32_t format, uint64_t wanted) {
    if (g_query_modifiers == NULL) {
        printf("RESULT G0 无法查询 modifier（缺少 eglQueryDmaBufModifiersEXT）\n");
        return false;
    }
    EGLuint64KHR mods[MAX_MODIFIERS];
    EGLBoolean ext_only[MAX_MODIFIERS];
    EGLint n = 0;
    if (g_query_modifiers(env->dpy, (EGLint)format, MAX_MODIFIERS, mods, ext_only, &n) !=
        EGL_TRUE) {
        printf("RESULT G0 eglQueryDmaBufModifiersEXT(format=%08x) 失败: 0x%x\n", format,
               eglGetError());
        return false;
    }
    bool found = false;
    printf("G0 format=%08x modifier 数=%d\n", format, n);
    for (EGLint i = 0; i < n; i++) {
        printf("  modifier=0x%016" PRIx64 " external_only=%d%s\n", (uint64_t)mods[i],
               (int)ext_only[i], (uint64_t)mods[i] == wanted ? "  <== 目标" : "");
        if ((uint64_t)mods[i] == wanted) {
            found = true;
        }
    }
    printf("RESULT G0 AFBC_MODIFIER=%s\n", found ? "yes" : "no");
    return found;
}

/* 在给定纹理/FBO 上画四象限图案；返回 0 成功。 */
static int draw_quadrants(uint32_t w, uint32_t h) {
    glViewport(0, 0, (GLsizei)w, (GLsizei)h);
    glDisable(GL_BLEND);
    glDisable(GL_DITHER);
    glDisable(GL_DEPTH_TEST);
    glEnable(GL_SCISSOR_TEST);

    const GLint half_w = (GLint)(w / 2);
    const GLint half_h = (GLint)(h / 2);
    const struct {
        GLint x, y;
        GLsizei w, h;
        GLfloat r, g, b, a;
        const char *name;
    } rects[] = {
        {0, 0, half_w, half_h, 1.0f, 0.0f, 0.0f, 1.0f, "bottom-left  red"},
        {half_w, 0, (GLsizei)(w - (uint32_t)half_w), half_h, 0.0f, 1.0f, 0.0f, 1.0f,
         "bottom-right green"},
        {0, half_h, half_w, (GLsizei)(h - (uint32_t)half_h), 0.0f, 0.0f, 1.0f, 1.0f,
         "top-left     blue"},
        {half_w, half_h, (GLsizei)(w - (uint32_t)half_w), (GLsizei)(h - (uint32_t)half_h), 1.0f,
         1.0f, 1.0f, 1.0f, "top-right    white"},
        /* 方向标记：左下角 16x16 品红方块，用于肉眼区分上下/左右翻转。 */
        {4, 4, 16, 16, 1.0f, 0.0f, 1.0f, 1.0f, "marker       magenta"},
    };
    for (size_t i = 0; i < sizeof(rects) / sizeof(rects[0]); i++) {
        glScissor(rects[i].x, rects[i].y, rects[i].w, rects[i].h);
        glClearColor(rects[i].r, rects[i].g, rects[i].b, rects[i].a);
        glClear(GL_COLOR_BUFFER_BIT);
        printf("  GL 画 %s\n", rects[i].name);
    }
    glFinish();
    GLenum err = glGetError();
    if (err != GL_NO_ERROR) {
        fprintf(stderr, "GL error: 0x%x\n", err);
        return -1;
    }
    return 0;
}

static bool color_close(const uint8_t got[4], int r, int g, int b, int tol) {
    return abs((int)got[0] - r) <= tol && abs((int)got[1] - g) <= tol &&
           abs((int)got[2] - b) <= tol;
}

/* G3：从 FBO 读回采样点，确认 GPU 侧真的把图案写进了压缩缓冲。 */
static int verify_readback(uint32_t w, uint32_t h) {
    struct {
        uint32_t x, y;
        int r, g, b;
        const char *name;
    } points[] = {
        {w / 4, h / 4, 255, 0, 0, "bottom-left red"},
        {w * 3 / 4, h / 4, 0, 255, 0, "bottom-right green"},
        {w / 4, h * 3 / 4, 0, 0, 255, "top-left blue"},
        {w * 3 / 4, h * 3 / 4, 255, 255, 255, "top-right white"},
        {8, 8, 255, 0, 255, "marker magenta"},
        {w - 2, h * 3 / 4, 255, 255, 255, "last column (top half)"},
    };
    int failures = 0;
    for (size_t i = 0; i < sizeof(points) / sizeof(points[0]); i++) {
        uint8_t px[4] = {0, 0, 0, 0};
        glReadPixels((GLint)points[i].x, (GLint)points[i].y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE,
                     px);
        const bool ok = color_close(px, points[i].r, points[i].g, points[i].b, 8);
        printf("  读回 (%u,%u) %-26s 期望 (%3d,%3d,%3d) 实际 (%3u,%3u,%3u) %s\n", points[i].x,
               points[i].y, points[i].name, points[i].r, points[i].g, points[i].b, px[0], px[1],
               px[2], ok ? "OK" : "MISMATCH");
        if (!ok) {
            failures++;
        }
    }
    printf("RESULT G3 GPU_WRITE_AFBC=%s（%d 处不匹配）\n", failures == 0 ? "pass" : "fail",
           failures);
    return failures == 0 ? 0 : -1;
}

/* G1/G3：把 dma-buf 变成 FBO，画图并自检。 */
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

    EGLImageKHR img = g_create_image(env->dpy, EGL_NO_CONTEXT, EGL_LINUX_DMA_BUF_EXT, NULL,
                                     attrs);
    if (img == EGL_NO_IMAGE_KHR) {
        fprintf(stderr, "eglCreateImageKHR(dma-buf) 失败: 0x%x\n", eglGetError());
        printf("RESULT G1 GPU_IMPORT_AFBC=fail\n");
        return -1;
    }
    printf("EGLImage 创建成功（modifier=0x%016" PRIx64 "）\n", modifier);

    GLuint tex = 0;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    g_image_target_texture(GL_TEXTURE_2D, (GLeglImageOES)img);
    GLenum gl_err = glGetError();
    if (gl_err != GL_NO_ERROR) {
        fprintf(stderr, "glEGLImageTargetTexture2DOES 失败: 0x%x\n", gl_err);
        printf("RESULT G1 GPU_IMPORT_AFBC=fail\n");
        glDeleteTextures(1, &tex);
        g_destroy_image(env->dpy, img);
        return -1;
    }

    GLuint fbo = 0;
    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
    const GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    if (status != GL_FRAMEBUFFER_COMPLETE) {
        fprintf(stderr, "FBO 不完整: 0x%x\n", status);
        printf("RESULT G1 GPU_IMPORT_AFBC=fail\n");
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glDeleteFramebuffers(1, &fbo);
        glDeleteTextures(1, &tex);
        g_destroy_image(env->dpy, img);
        return -1;
    }
    printf("RESULT G1 GPU_IMPORT_AFBC=pass\n");

    int rc = draw_quadrants(w, h);
    if (rc == 0) {
        rc = verify_readback(w, h);
    }

    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glDeleteFramebuffers(1, &fbo);
    glDeleteTextures(1, &tex);
    /* glFinish 已保证内容写入 dma-buf，此时释放 EGLImage 是安全的。 */
    g_destroy_image(env->dpy, img);
    return rc;
}

/* ---- 远程可判读的状态采集 ---- */

static bool read_text_file(const char *path, char *buf, size_t size) {
    FILE *f = fopen(path, "r");
    if (f == NULL) {
        return false;
    }
    size_t n = fread(buf, 1, size - 1, f);
    buf[n] = '\0';
    fclose(f);
    return true;
}

/* 把内核里这块 framebuffer 的实际 modifier 读回来，证明 AFBC 没有在
 * AddFB 阶段被静默降级。 */
static int verify_fb_modifier(int fd, uint32_t fb_id, uint32_t format, uint64_t modifier) {
    drmModeFB2Ptr fb2 = drmModeGetFB2(fd, fb_id);
    if (fb2 == NULL) {
        printf("RESULT G1 KERNEL_FB_MODIFIER=skip（drmModeGetFB2 不可用）\n");
        return -1;
    }
    printf("内核 FB: %ux%u fourcc=%08x modifier=0x%016" PRIx64 " pitch=%u\n", fb2->width,
           fb2->height, fb2->pixel_format, fb2->modifier, fb2->pitches[0]);
    const bool ok = fb2->pixel_format == format && fb2->modifier == modifier;
    printf("RESULT G1 KERNEL_FB_MODIFIER=%s\n", ok ? "pass" : "fail");
    drmModeFreeFB2(fb2);
    return ok ? 0 : -1;
}

/* 打印 VOP2 的平面状态，并做可自动判定的断言：
 *   - 平面格式是否带 [AFBC]；
 *   - 内核记录的源矩形是否等于请求尺寸；
 *   - 内核记录的 pitch 是否等于分配器的 stride。
 * 这些是"显示通路确实被按 AFBC 配置"的证据；它不能证明面板像素正确，
 * 但能把"分配错 / 平面选错 / 驱动没启用 AFBC / pitch 不一致"全部排除。 */
static int verify_kernel_state(bool expect_afbc, uint32_t width, uint32_t height,
                               uint32_t stride) {
    glob_t g;
    memset(&g, 0, sizeof(g));
    if (glob("/sys/kernel/debug/dri/*/vop2/summary", 0, NULL, &g) != 0 ||
        g.gl_pathc == 0) {
        globfree(&g);
        /* debugfs 每次开机都要重新挂；root 下这里直接挂，省得远程漏一步。 */
        if (mount("none", "/sys/kernel/debug", "debugfs", 0, NULL) == 0) {
            printf("已自动挂载 debugfs 到 /sys/kernel/debug\n");
            memset(&g, 0, sizeof(g));
            if (glob("/sys/kernel/debug/dri/*/vop2/summary", 0, NULL, &g) != 0 ||
                g.gl_pathc == 0) {
                printf("RESULT G2 KERNEL_STATE=skip（挂载后仍找不到 vop2/summary）\n");
                globfree(&g);
                return -1;
            }
        } else {
            printf("RESULT G2 KERNEL_STATE=skip（debugfs 未挂载且自动挂载失败: %s）\n",
                   strerror(errno));
            printf("  请手动执行: mount -t debugfs none /sys/kernel/debug\n");
            return -1;
        }
    }
    static char text[16384];
    const char *path = g.gl_pathv[0];
    if (!read_text_file(path, text, sizeof(text))) {
        printf("RESULT G2 KERNEL_STATE=skip（读取 %s 失败）\n", path);
        globfree(&g);
        return -1;
    }
    printf("---- %s ----\n%s----\n", path, text);

    bool afbc_ok = true;
    if (expect_afbc) {
        afbc_ok = strstr(text, "[AFBC]") != NULL;
    }

    int sx = 0;
    int sy = 0;
    int sw = 0;
    int sh = 0;
    bool geom_ok = false;
    const char *src = strstr(text, "src: pos[");
    if (src != NULL &&
        sscanf(src, "src: pos[%d, %d] rect[%d x %d]", &sx, &sy, &sw, &sh) == 4) {
        geom_ok = (sw == (int)width && sh == (int)height);
    }

    unsigned pitch = 0;
    bool pitch_ok = false;
    const char *p = strstr(text, "pitch:");
    if (p != NULL && sscanf(p, "pitch: %u", &pitch) == 1) {
        pitch_ok = (pitch == stride);
    }

    printf("RESULT G2 KERNEL_AFBC_STATE=%s\n", afbc_ok ? "pass" : "fail");
    printf("RESULT G2 KERNEL_SRC=%s（期望 %ux%u，实际 %dx%d）\n", geom_ok ? "pass" : "fail",
           width, height, sw, sh);
    printf("RESULT G2 KERNEL_PITCH=%s（期望 %u，实际 %u）\n", pitch_ok ? "pass" : "fail",
           stride, pitch);
    if (!geom_ok || !pitch_ok || !afbc_ok) {
        printf("提示: 若 KERNEL_SRC/PITCH 失败，检查选中的平面与提交参数；\n"
               "      若 KERNEL_AFBC_STATE 失败而 AddFB 成功，检查 summary 里的 format 行。\n");
    }
    globfree(&g);
    return (afbc_ok && geom_ok && pitch_ok) ? 0 : -1;
}

/* ---- DRM 提交 ---- */

static int create_black_primary(int fd, uint32_t w, uint32_t h, uint32_t *out_fb) {
    struct drm_mode_create_dumb dumb;
    memset(&dumb, 0, sizeof(dumb));
    dumb.width = w;
    dumb.height = h;
    dumb.bpp = 32;
    if (ioctl(fd, DRM_IOCTL_MODE_CREATE_DUMB, &dumb) != 0) {
        return -1;
    }
    if (drmModeAddFB(fd, w, h, 24, 32, dumb.pitch, dumb.handle, out_fb) != 0) {
        return -1;
    }
    uint64_t off = 0;
    if (drmModeMapDumbBuffer(fd, dumb.handle, &off) == 0) {
        void *p = mmap(NULL, (size_t)dumb.pitch * h, PROT_READ | PROT_WRITE, MAP_SHARED, fd,
                       (off_t)off);
        if (p != MAP_FAILED) {
            memset(p, 0, (size_t)dumb.pitch * h);
            munmap(p, (size_t)dumb.pitch * h);
        }
    }
    return 0;
}

static uint32_t find_prop(int fd, uint32_t obj, uint32_t type, const char *name) {
    uint32_t id = 0;
    drmModeObjectProperties *props = drmModeObjectGetProperties(fd, obj, type);
    if (props == NULL) {
        return 0;
    }
    for (uint32_t i = 0; i < props->count_props; i++) {
        drmModePropertyRes *prop = drmModeGetProperty(fd, props->props[i]);
        if (prop != NULL) {
            if (strcmp(prop->name, name) == 0) {
                id = prop->prop_id;
            }
            drmModeFreeProperty(prop);
        }
        if (id != 0) {
            break;
        }
    }
    drmModeFreeObjectProperties(props);
    return id;
}

/* G2：原子提交，只保留目标平面（不接主平面）。 */
static int commit_cluster_only(int fd, const struct scan_target *t, uint32_t plane_id,
                               uint32_t fb_id, uint32_t src_w, uint32_t src_h) {
    drmModeAtomicReq *req = drmModeAtomicAlloc();
    if (req == NULL) {
        return -1;
    }
    int ret = -1;
    uint32_t blob_id = 0;
    do {
        if (drmModeCreatePropertyBlob(fd, &t->mode, sizeof(t->mode), &blob_id) != 0) {
            fprintf(stderr, "CreatePropertyBlob(MODE_ID) failed: %s\n", strerror(errno));
            break;
        }
        const uint32_t crtc_mode_id = find_prop(fd, t->crtc_id, DRM_MODE_OBJECT_CRTC, "MODE_ID");
        const uint32_t crtc_active = find_prop(fd, t->crtc_id, DRM_MODE_OBJECT_CRTC, "ACTIVE");
        const uint32_t conn_crtc = find_prop(fd, t->connector_id, DRM_MODE_OBJECT_CONNECTOR,
                                             "CRTC_ID");
        const uint32_t p_crtc = find_prop(fd, plane_id, DRM_MODE_OBJECT_PLANE, "CRTC_ID");
        const uint32_t p_fb = find_prop(fd, plane_id, DRM_MODE_OBJECT_PLANE, "FB_ID");
        const uint32_t p_src_x = find_prop(fd, plane_id, DRM_MODE_OBJECT_PLANE, "SRC_X");
        const uint32_t p_src_y = find_prop(fd, plane_id, DRM_MODE_OBJECT_PLANE, "SRC_Y");
        const uint32_t p_src_w = find_prop(fd, plane_id, DRM_MODE_OBJECT_PLANE, "SRC_W");
        const uint32_t p_src_h = find_prop(fd, plane_id, DRM_MODE_OBJECT_PLANE, "SRC_H");
        const uint32_t p_crt_x = find_prop(fd, plane_id, DRM_MODE_OBJECT_PLANE, "CRTC_X");
        const uint32_t p_crt_y = find_prop(fd, plane_id, DRM_MODE_OBJECT_PLANE, "CRTC_Y");
        const uint32_t p_crt_w = find_prop(fd, plane_id, DRM_MODE_OBJECT_PLANE, "CRTC_W");
        const uint32_t p_crt_h = find_prop(fd, plane_id, DRM_MODE_OBJECT_PLANE, "CRTC_H");
        if (!crtc_mode_id || !crtc_active || !conn_crtc || !p_crtc || !p_fb || !p_src_w ||
            !p_src_h || !p_crt_w || !p_crt_h) {
            fprintf(stderr,
                    "缺少原子提交所需属性: mode_id=%u active=%u conn_crtc=%u p_crtc=%u "
                    "p_fb=%u src_w=%u src_h=%u crtc_w=%u crtc_h=%u\n",
                    crtc_mode_id, crtc_active, conn_crtc, p_crtc, p_fb, p_src_w, p_src_h,
                    p_crt_w, p_crt_h);
            break;
        }
        drmModeAtomicAddProperty(req, t->crtc_id, crtc_mode_id, blob_id);
        drmModeAtomicAddProperty(req, t->crtc_id, crtc_active, 1);
        drmModeAtomicAddProperty(req, t->connector_id, conn_crtc, t->crtc_id);
        drmModeAtomicAddProperty(req, plane_id, p_crtc, t->crtc_id);
        drmModeAtomicAddProperty(req, plane_id, p_fb, fb_id);
        if (p_src_x) {
            drmModeAtomicAddProperty(req, plane_id, p_src_x, 0);
        }
        if (p_src_y) {
            drmModeAtomicAddProperty(req, plane_id, p_src_y, 0);
        }
        drmModeAtomicAddProperty(req, plane_id, p_src_w, (uint64_t)src_w << 16);
        drmModeAtomicAddProperty(req, plane_id, p_src_h, (uint64_t)src_h << 16);
        if (p_crt_x) {
            drmModeAtomicAddProperty(req, plane_id, p_crt_x, 0);
        }
        if (p_crt_y) {
            drmModeAtomicAddProperty(req, plane_id, p_crt_y, 0);
        }
        drmModeAtomicAddProperty(req, plane_id, p_crt_w, t->mode.hdisplay);
        drmModeAtomicAddProperty(req, plane_id, p_crt_h, t->mode.vdisplay);
        if (drmModeAtomicCommit(fd, req, DRM_MODE_ATOMIC_ALLOW_MODESET, NULL) != 0) {
            fprintf(stderr, "drmModeAtomicCommit(cluster-only) failed: %s\n", strerror(errno));
            break;
        }
        ret = 0;
    } while (0);
    if (blob_id != 0) {
        drmModeDestroyPropertyBlob(fd, blob_id);
    }
    drmModeAtomicFree(req);
    return ret;
}

/* ---- gralloc 准入矩阵（A1/A2 的自动验证） ----
 *
 * 直接走 minigbm 的 legacy 分配入口 gbm_bo_create()，也就是 Android
 * gralloc 实际走的 backend->bo_create()，按不同 usage 断言结果：
 *   0x25 应用窗               -> AFBC
 *   0x24 客户合成目标         -> AFBC
 *   0x224 带 SW_READ_OFTEN    -> 线性
 *   纯 LINEAR                 -> 线性
 *   宽度非 4 对齐 / >2560     -> 线性
 * 另外按格式族遍历（RGB565 / RGB888 / 4bpp 10-bit），验证布局泛化后
 * 2bpp/3bpp/4bpp 都能拿到 AFBC。不打开 DRM、不需要停 SurfaceFlinger。
 */
struct policy_case {
    const char *name;
    uint32_t usage;
    uint32_t width;
    uint32_t height;
    uint32_t format; /* 0 表示使用 --format 指定的格式 */
    bool expect_afbc;
};

static int run_policy_test(int fd, const struct options *opt) {
    struct gbm_device *gbm_dev = gbm_create_device(fd);
    if (gbm_dev == NULL) {
        fprintf(stderr, "gbm_create_device failed\n");
        return 1;
    }
    const uint32_t fmt = opt->format;
    const struct policy_case cases[] = {
        {"app-window 0x25",
         GBM_BO_USE_SCANOUT | GBM_BO_USE_RENDERING | GBM_BO_USE_TEXTURING, 800, 480, 0, true},
        {"client-target 0x24", GBM_BO_USE_RENDERING | GBM_BO_USE_TEXTURING, 800, 480, 0, true},
        {"sw-read 0x224",
         GBM_BO_USE_RENDERING | GBM_BO_USE_TEXTURING | GBM_BO_USE_SW_READ_OFTEN, 800, 480, 0,
         false},
        {"linear-only", GBM_BO_USE_LINEAR, 800, 480, 0, false},
        {"narrow 15px", GBM_BO_USE_RENDERING | GBM_BO_USE_TEXTURING, 15, 15, 0, false},
        {"wide 2600px", GBM_BO_USE_RENDERING | GBM_BO_USE_TEXTURING, 2600, 480, 0, false},
        /* 格式族覆盖：布局已按 bpp 泛化，但设备实测 VOP2 解码只在 8888 族成立，
         * 所以自动准入对这些格式必须回退线性（见 rockchip_afbc_format_ok）。
         * 显式 modifier 的硬件能力用 `--cluster-only --format ...` 单独探。 */
        {"rgb565 auto-off",
         GBM_BO_USE_SCANOUT | GBM_BO_USE_RENDERING | GBM_BO_USE_TEXTURING, 800, 480,
         DRM_FORMAT_RGB565, false},
        {"rgb888 auto-off",
         GBM_BO_USE_SCANOUT | GBM_BO_USE_RENDERING | GBM_BO_USE_TEXTURING, 800, 480,
         DRM_FORMAT_BGR888, false},
        {"abgr2101010 auto-off",
         GBM_BO_USE_SCANOUT | GBM_BO_USE_RENDERING | GBM_BO_USE_TEXTURING, 800, 480,
         DRM_FORMAT_ABGR2101010, false},
        {"xbgr2101010 auto-off",
         GBM_BO_USE_SCANOUT | GBM_BO_USE_RENDERING | GBM_BO_USE_TEXTURING, 800, 480,
         DRM_FORMAT_XBGR2101010, false},
        {"rgb565 sw-read",
         GBM_BO_USE_RENDERING | GBM_BO_USE_TEXTURING | GBM_BO_USE_SW_READ_OFTEN, 800, 480,
         DRM_FORMAT_RGB565, false},
    };
    int failures = 0;
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        const struct policy_case *c = &cases[i];
        const uint32_t format = c->format ? c->format : fmt;
        char fourcc[5];
        print_fourcc(format, fourcc);
        struct gbm_bo *bo = gbm_bo_create(gbm_dev, c->width, c->height, format, c->usage);
        if (bo == NULL) {
            printf("RESULT POLICY %-18s fmt=%s alloc=fail -> fail\n", c->name, fourcc);
            failures++;
            continue;
        }
        const uint64_t modifier = gbm_bo_get_modifier(bo);
        const bool is_afbc = modifier != DRM_FORMAT_MOD_LINEAR;
        const bool ok = is_afbc == c->expect_afbc;
        printf("RESULT POLICY %-18s fmt=%s stride=%u modifier=0x%016" PRIx64
               " expect=%-6s -> %s\n",
               c->name, fourcc, (uint32_t)gbm_bo_get_stride(bo), modifier,
               c->expect_afbc ? "afbc" : "linear", ok ? "pass" : "fail");
        if (!ok) {
            failures++;
        }
        gbm_bo_destroy(bo);
    }
    gbm_device_destroy(gbm_dev);
    printf("RESULT POLICY SUMMARY=%s（%d 项失败）\n", failures == 0 ? "pass" : "fail",
           failures);
    return failures == 0 ? 0 : 1;
}

int main(int argc, char **argv) {
    struct options opt;
    if (parse_args(argc, argv, &opt) < 0) {
        return 1;
    }
    char fmt_name[5];
    print_fourcc(opt.format, fmt_name);
    printf("== afbc_scanout_test: %ux%u format=%s modifier=0x%016" PRIx64 " linear=%d\n",
           opt.width, opt.height, fmt_name, opt.modifier, opt.linear);

    int fd = open(opt.card, O_RDWR | O_CLOEXEC);
    if (fd < 0) {
        fprintf(stderr, "open %s failed: %s（是否还拿着 DRM master？）\n", opt.card,
                strerror(errno));
        return 1;
    }
    if (drmSetClientCap(fd, DRM_CLIENT_CAP_UNIVERSAL_PLANES, 1) != 0 ||
        drmSetClientCap(fd, DRM_CLIENT_CAP_ATOMIC, 1) != 0) {
        fprintf(stderr, "drmSetClientCap failed: %s\n", strerror(errno));
        return 1;
    }
    drmModeRes *res = drmModeGetResources(fd);
    if (res == NULL) {
        fprintf(stderr, "drmModeGetResources failed: %s\n", strerror(errno));
        return 1;
    }
    printf("drm: %d connector(s), %d crtc(s), %d encoder(s)\n", res->count_connectors,
           res->count_crtcs, res->count_encoders);

    if (opt.policy) {
        printf("== policy 模式：只验证 gralloc 准入矩阵，不触碰显示\n");
        return run_policy_test(fd, &opt);
    }

    struct scan_target target;
    memset(&target, 0, sizeof(target));
    uint32_t plane_id = 0;
    bool plane_exact = false;
    if (!opt.no_scanout) {
        if (pick_scan_target(fd, res, opt.crtc_index, &target) != 0) {
            return 1;
        }
        if (select_plane(fd, target.crtc_index, opt.format, opt.modifier, &plane_id,
                         &plane_exact) != 0) {
            fprintf(stderr, "没有支持 %s 的平面\n", fmt_name);
            return 1;
        }
        if (!plane_exact) {
            fprintf(stderr,
                    "警告: 没有平面声明支持 (format=%s, modifier=0x%016" PRIx64 ")，"
                    "仍尝试提交，失败即说明驱动未 advertise 该组合\n",
                    fmt_name, opt.modifier);
        }
        printf("目标平面=%u（精确匹配=%d）\n", plane_id, plane_exact);
    } else {
        printf("--no-scanout: 跳过 CRTC/平面选择与显示提交，只验证分配与 GPU 写入\n");
        printf("（下面的 IN_FORMATS 用于核对各平面是否 advertise 目标 modifier）\n");
        (void)select_plane(fd, 0, opt.format, opt.modifier, &plane_id, &plane_exact);
    }

    /* GBM 分配：默认 AFBC，--linear 时走线性基线。 */
    struct gbm_device *gbm_dev = gbm_create_device(fd);
    if (gbm_dev == NULL) {
        fprintf(stderr, "gbm_create_device failed\n");
        return 1;
    }
    printf("minigbm backend=%s\n", gbm_device_get_backend_name(gbm_dev));
    Dl_info lib_info;
    if (dladdr((void *)gbm_create_device, &lib_info) != 0) {
        printf("libgbm 实际加载：%s\n", lib_info.dli_fname);
    }

    struct gbm_bo *bo = NULL;
    const uint64_t gbm_usage = GBM_BO_USE_RENDERING | GBM_BO_USE_SCANOUT;
    if (opt.linear) {
        bo = gbm_bo_create(gbm_dev, opt.width, opt.height, opt.format, gbm_usage);
    } else {
        bo = gbm_bo_create_with_modifiers(gbm_dev, opt.width, opt.height, opt.format,
                                          &opt.modifier, 1);
    }
    if (bo == NULL) {
        fprintf(stderr,
                "gbm 分配失败（%s）: %s\n"
                "  若 modifier 为 AFBC：确认 /vendor/lib64/libgbm.so 含 minigbm rockchip 后端，"
                "且宽度 <= 2560\n"
                "  若 --linear 也失败：确认格式在该后端的 scanout 组合里\n",
                opt.linear ? "linear" : "afbc", strerror(errno));
        return 1;
    }
    const uint32_t bo_format = gbm_bo_get_format(bo);
    const uint64_t bo_modifier = gbm_bo_get_modifier(bo);
    const uint32_t bo_stride = gbm_bo_get_stride(bo);
    const uint32_t bo_offset = gbm_bo_get_offset(bo, 0);
    printf("gbm: format=%08x modifier=0x%016" PRIx64 " stride=%u offset=%u\n", bo_format,
           bo_modifier, bo_stride, bo_offset);
    if (!opt.linear && bo_modifier != opt.modifier) {
        fprintf(stderr, "警告: 后端实际 modifier=0x%016" PRIx64 " 与请求不一致\n",
                bo_modifier);
    }
    printf("RESULT G1 ALLOC_AFBC=%s\n",
           (bo_modifier != DRM_FORMAT_MOD_LINEAR) ? "pass" : "linear");

    /* G0 + G1/G3 */
    struct egl_env env;
    if (egl_setup(&env, opt.width, opt.height) != 0) {
        return 1;
    }
    if (!opt.linear) {
        const bool have = egl_dump_modifiers(&env, opt.format, opt.modifier);
        if (!have) {
            printf(
                "提示: G0 未列出目标 modifier。若后端仍返回 AFBC 缓冲，说明驱动内部支持但未 advertise；"
                "以 G1/G3 的实测结果为准。\n");
        }
    }
    const int dmabuf = gbm_bo_get_fd(bo);
    if (dmabuf < 0) {
        fprintf(stderr, "gbm_bo_get_fd failed: %s\n", strerror(errno));
        return 1;
    }
    const int render_rc = egl_render_into_dmabuf(&env, dmabuf, opt.width, opt.height, bo_format,
                                                 bo_modifier, bo_stride, bo_offset);
    egl_teardown(&env);
    if (render_rc != 0) {
        fprintf(stderr, "GPU 写入/自检失败，停止扫描提交\n");
        return 1;
    }

    /* 建 framebuffer */
    uint32_t gem = 0;
    if (drmPrimeFDToHandle(fd, dmabuf, &gem) != 0) {
        fprintf(stderr, "drmPrimeFDToHandle failed: %s\n", strerror(errno));
        return 1;
    }
    uint32_t handles[4] = {gem, 0, 0, 0};
    uint32_t pitches[4] = {bo_stride, 0, 0, 0};
    uint32_t offsets[4] = {bo_offset, 0, 0, 0};
    uint64_t modifiers[4] = {bo_modifier, 0, 0, 0};
    uint32_t fb_id = 0;
    if (drmModeAddFB2WithModifiers(fd, opt.width, opt.height, bo_format, handles, pitches,
                                   offsets, modifiers, &fb_id,
                                   DRM_MODE_FB_MODIFIERS) != 0) {
        fprintf(stderr, "drmModeAddFB2WithModifiers failed: %s\n", strerror(errno));
        printf("RESULT G1 ADDFB=%s\n", "fail");
        return 1;
    }
    printf("RESULT G1 ADDFB=pass（fb=%u modifier=0x%016" PRIx64 "）\n", fb_id, bo_modifier);
    (void)verify_fb_modifier(fd, fb_id, bo_format, bo_modifier);

    if (opt.no_scanout) {
        printf("RESULT G2 SCANOUT=skip（--no-scanout，未触碰显示状态）\n");
        printf("done（rc=0，只验证了 G0/G1/G3）\n");
        return 0;
    }

    int rc = 0;
    if (opt.cluster_only) {
        printf("提交方式：cluster-only（原子提交，不含主平面）\n");
        if (commit_cluster_only(fd, &target, plane_id, fb_id, opt.width, opt.height) != 0) {
            printf("RESULT G2 CLUSTER_ONLY=fail\n");
            rc = 1;
        } else {
            printf("RESULT G2 CLUSTER_ONLY=pass\n");
        }
    } else {        uint32_t primary_fb = 0;
        if (create_black_primary(fd, target.mode.hdisplay, target.mode.vdisplay, &primary_fb) !=
            0) {
            fprintf(stderr, "创建黑色主平面失败: %s\n", strerror(errno));
            return 1;
        }
        if (drmModeSetCrtc(fd, target.crtc_id, primary_fb, 0, 0, &target.connector_id, 1,
                           &target.mode) != 0) {
            fprintf(stderr, "drmModeSetCrtc failed: %s\n", strerror(errno));
            fprintf(stderr,
                    "  提示: connector=%u crtc=%u(index=%u)。若刚停止 SF/HWC，检查上面 "
                    "encoder possible_crtcs；也可用 --crtc <index> 指定\n",
                    target.connector_id, target.crtc_id, target.crtc_index);
            return 1;
        }
        if (drmModeSetPlane(fd, plane_id, target.crtc_id, fb_id, 0, 0, 0, target.mode.hdisplay,
                            target.mode.vdisplay, 0, 0, opt.width << 16,
                            opt.height << 16) != 0) {
            fprintf(stderr, "drmModeSetPlane(AFBC) failed: %s\n", strerror(errno));
            printf("RESULT G2 SCANOUT=%s\n", "fail");
            rc = 1;
        } else {
            printf("RESULT G2 SCANOUT=pass（%ux%u -> %ux%u）\n", opt.width, opt.height,
                   target.mode.hdisplay, target.mode.vdisplay);
        }
    }

    if (rc == 0) {
        (void)verify_kernel_state(!opt.linear, opt.width, opt.height, bo_stride);
        printf(
            "已上屏并保持 %d 秒。屏幕可见时请核对：左下=红、右下=绿、左上=蓝、右上=白，"
            "左下角有品红小方块；右边缘不应缺列或串色。\n",
            opt.hold_seconds);
        printf(
            "远程判读: 若无法看到屏幕，以上 RESULT G1/G2/G3 与 KERNEL_* 就是本次的全部证据；"
            "再执行 `dmesg | grep -iE 'iommu|vop2|afbc'` 确认无异常。\n");
        sleep(opt.hold_seconds);
        drmModeSetPlane(fd, plane_id, target.crtc_id, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
    } else {
        printf("提交失败，请结合上面日志判断是 G1（布局/加 FB）还是 G2（平面/模式）问题。\n");
    }

    printf("done（rc=%d）\n", rc);
    return rc;
}
