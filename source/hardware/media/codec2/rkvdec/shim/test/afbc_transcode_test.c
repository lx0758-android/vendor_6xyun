// Copyright 2026 6xyun
//
// MediaCodec 零拷贝转码测试：解码输出 surface 直接交给编码器，验证
// v4l2_codec2 的 AFBC 输入识别与首帧重协商（补丁 v4l2_codec2/0005）。
//
// 数据流：
//   mp4 -> MediaCodec 解码器 -> 编码器 input surface -> MediaCodec 编码器
//        -> Annex-B H.264/HEVC
//
// 如果解码器的 C2 CAPTURE 是 AFBC（默认 debug.rkvdec.c2.afbc=1），编码器
// 应该收到 HAL 格式 0x160 的 graphic block；logcat 里应出现：
//   V4L2EncodeComponent: Input frame format: NV12 (AFBC)
//   V4L2Encoder: set input format to YU08
//
// 构建（系统可执行文件，手动推送，不进入产品镜像）：
//   m afbc_transcode_test
//   adb push $OUT/system/bin/afbc_transcode_test /data/local/tmp/
//
// 运行：
//   /data/local/tmp/afbc_transcode_test <in.mp4> <out.h264|out.h265> [h264|h265]

#define LOG_TAG "afbc_transcode_test"

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <android/binder_process.h>
// NdkMediaCodec.h 已前向声明 ANativeWindow；不能依赖系统专用头文件
// <android/native_window.h> 或 libandroid.so（vendor 命名空间不可用）。
#include <media/NdkMediaCodec.h>
#include <media/NdkMediaExtractor.h>
#include <media/NdkMediaFormat.h>

#include <log/log.h>

#define DECODER_INPUT_TIMEOUT_US 5000

static int64_t nowUs(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000LL + ts.tv_nsec / 1000;
}

static bool mimeIsVideo(const char *mime) {
    return mime && strncmp(mime, "video/", 6) == 0;
}

// 把编码器输出格式里的 csd-0/1/2 写到码流开头（部分编码器只在
// INFO_OUTPUT_FORMAT_CHANGED 里给参数集）。
static void writeCsd(AMediaCodec *codec, FILE *out) {
    AMediaFormat *fmt = AMediaCodec_getOutputFormat(codec);
    if (!fmt) {
        return;
    }
    const char *keys[] = {"csd-0", "csd-1", "csd-2"};
    for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
        void *data = NULL;
        size_t size = 0;
        if (AMediaFormat_getBuffer(fmt, keys[i], &data, &size) && data && size) {
            fwrite(data, 1, size, out);
            printf("csd: %s %zu bytes\n", keys[i], size);
        }
    }
    AMediaFormat_delete(fmt);
}

int main(int argc, char **argv) {
    if (argc < 3) {
        fprintf(stderr, "usage: %s <in.mp4> <out.h264|out.h265> [h264|h265]\n", argv[0]);
        return 2;
    }

    const char *inputPath = argv[1];
    const char *outputPath = argv[2];
    bool hevc = (argc > 3) ? (strcmp(argv[3], "h265") == 0 || strcmp(argv[3], "hevc") == 0)
                           : true;
    const char *outMime = hevc ? "video/hevc" : "video/avc";

    /*
     * 纯 native 进程必须自己启动 binder 线程池。
     * AIDL Codec2（mediaswcodec / media.c2 服务）的 bufferpool2 通过 binder
     * 回调归还 buffer、通知 death；没有线程池时回调收不到，buffer 无法流转，
     * 表现为解码器吃进几个输入 buffer 后卡死（fed=3 dec=0）。Java 应用由
     * framework 自动启动线程池，所以真实播放正常、只有这个探针卡。
     */
    ABinderProcess_setThreadPoolMaxThreadCount(4);
    ABinderProcess_startThreadPool();

    /*
     * 不能用 AMediaExtractor_setDataSource(path)：这个 AOSP 版本的 NDK
     * 实现会通过 JNI 创建 Java MediaHTTPService，纯 native 可执行文件没有
     * JVM，直接返回 unsupported（表现为 open input failed，且没有日志）。
     * 改用 fd 数据源；NuMediaExtractor 会 dup(fd)，这里打开后即可关闭。
     */
    int inputFd = open(inputPath, O_RDONLY | O_CLOEXEC);
    if (inputFd < 0) {
        fprintf(stderr, "open input failed: %s: %s\n", inputPath, strerror(errno));
        return 1;
    }

    struct stat inputStat;
    if (fstat(inputFd, &inputStat) != 0 || !S_ISREG(inputStat.st_mode)) {
        fprintf(stderr, "stat input failed: %s: %s\n", inputPath, strerror(errno));
        close(inputFd);
        return 1;
    }

    AMediaExtractor *extractor = AMediaExtractor_new();
    media_status_t extractorStatus =
            extractor ? AMediaExtractor_setDataSourceFd(extractor, inputFd, 0,
                                                        (off64_t)inputStat.st_size)
                      : AMEDIA_ERROR_UNKNOWN;
    close(inputFd);
    if (!extractor || extractorStatus != AMEDIA_OK) {
        fprintf(stderr, "open input failed: %s: status=%d\n", inputPath, extractorStatus);
        return 1;
    }

    size_t trackCount = AMediaExtractor_getTrackCount(extractor);
    AMediaFormat *inFormat = NULL;
    const char *inMime = NULL;
    int32_t width = 0, height = 0;
    for (size_t i = 0; i < trackCount; i++) {
        AMediaFormat *fmt = AMediaExtractor_getTrackFormat(extractor, i);
        if (!fmt) {
            continue;
        }
        const char *mime = NULL;
        if (AMediaFormat_getString(fmt, AMEDIAFORMAT_KEY_MIME, &mime) && mimeIsVideo(mime)) {
            AMediaFormat_getInt32(fmt, AMEDIAFORMAT_KEY_WIDTH, &width);
            AMediaFormat_getInt32(fmt, AMEDIAFORMAT_KEY_HEIGHT, &height);
            AMediaExtractor_selectTrack(extractor, i);
            inFormat = fmt;
            inMime = mime;
            break;
        }
        AMediaFormat_delete(fmt);
    }
    if (!inFormat || width <= 0 || height <= 0) {
        fprintf(stderr, "no video track found\n");
        return 1;
    }
    printf("input: %s %dx%d mime=%s\n", inputPath, width, height, inMime);
    // 确保解码器输入 buffer 装得下最大的压缩帧（IDR 可能几百 KB）。
    // 不设 max-input-size 时 CCodec 可能给出偏小的 input buffer，大帧被截断后
    // 解码器会一直等“还没收完的帧”，表现为喂了几帧就不出帧、不还 buffer。
    AMediaFormat_setInt32(inFormat, AMEDIAFORMAT_KEY_MAX_INPUT_SIZE, 4 * 1024 * 1024);
    printf("input format: %s\n", AMediaFormat_toString(inFormat));

    // 1) 编码器：先 configure，再创建 input surface。
    // 可用 TRANSCODE_ENCODER 指定组件名做对照，例如：
    //   TRANSCODE_ENCODER=c2.android.avc.encoder
    const char *encoderName = getenv("TRANSCODE_ENCODER");
    AMediaCodec *encoder = encoderName ? AMediaCodec_createCodecByName(encoderName)
                                       : AMediaCodec_createEncoderByType(outMime);
    if (!encoder) {
        fprintf(stderr, "create encoder %s failed\n", encoderName ? encoderName : outMime);
        return 1;
    }
    printf("probe v3 encoder: %s\n", encoderName ? encoderName : outMime);
    AMediaFormat *encFormat = AMediaFormat_new();
    AMediaFormat_setString(encFormat, AMEDIAFORMAT_KEY_MIME, outMime);
    AMediaFormat_setInt32(encFormat, AMEDIAFORMAT_KEY_WIDTH, width);
    AMediaFormat_setInt32(encFormat, AMEDIAFORMAT_KEY_HEIGHT, height);
    AMediaFormat_setInt32(encFormat, AMEDIAFORMAT_KEY_BIT_RATE, 8000000);
    AMediaFormat_setInt32(encFormat, AMEDIAFORMAT_KEY_FRAME_RATE, 30);
    AMediaFormat_setInt32(encFormat, AMEDIAFORMAT_KEY_I_FRAME_INTERVAL, 1);
    /*
     * 必须声明 Surface 输入。不写时 CCodec 默认成 YUV420Flexible，
     * 编码器输入面会被当成 CPU 缓冲区路径，解码器交付到 input surface
     * 时没有消费者，表现为 fed 停在 3、dec/enc 都为 0。
     */
    AMediaFormat_setInt32(encFormat, AMEDIAFORMAT_KEY_COLOR_FORMAT, 0x7F000789);
    if (AMediaCodec_configure(encoder, encFormat, NULL, NULL,
                              AMEDIACODEC_CONFIGURE_FLAG_ENCODE) != AMEDIA_OK) {
        fprintf(stderr, "configure encoder failed\n");
        return 1;
    }

    ANativeWindow *inputSurface = NULL;
    if (AMediaCodec_createInputSurface(encoder, &inputSurface) != AMEDIA_OK || !inputSurface) {
        fprintf(stderr, "create encoder input surface failed\n");
        return 1;
    }

    // 2) 解码器：输出直接渲染到编码器 input surface。
    // 可用 TRANSCODE_DECODER 指定组件名做对照，例如：
    //   TRANSCODE_DECODER=c2.android.hevc.decoder
    // TRANSCODE_NO_SURFACE=1 时不接 surface，直接输出 ByteBuffer：
    // 用于区分“解码器解不出帧”和“渲染到 surface 拿不到 buffer”。
    const char *decoderName = getenv("TRANSCODE_DECODER");
    const bool noSurface = getenv("TRANSCODE_NO_SURFACE") != NULL;
    AMediaCodec *decoder =
            decoderName ? AMediaCodec_createCodecByName(decoderName)
                        : AMediaCodec_createDecoderByType(inMime);
    if (decoderName) {
        printf("decoder: %s\n", decoderName);
    }
    if (noSurface) {
        printf("decoder output: no surface (ByteBuffer mode)\n");
    }
    if (!decoder ||
        AMediaCodec_configure(decoder, inFormat, noSurface ? NULL : inputSurface, NULL, 0) !=
                AMEDIA_OK) {
        fprintf(stderr, "configure decoder failed\n");
        return 1;
    }

    AMediaFormat *encInputFormat = AMediaCodec_getInputFormat(encoder);
    if (encInputFormat) {
        printf("encoder input format: %s\n", AMediaFormat_toString(encInputFormat));
        AMediaFormat_delete(encInputFormat);
    }

    if (AMediaCodec_start(encoder) != AMEDIA_OK || AMediaCodec_start(decoder) != AMEDIA_OK) {
        fprintf(stderr, "start codec failed\n");
        return 1;
    }

    FILE *out = fopen(outputPath, "wb");
    if (!out) {
        fprintf(stderr, "open output failed: %s\n", outputPath);
        return 1;
    }

    bool inputDone = false;
    bool decoderEos = false;
    bool encoderEos = false;
    bool eosSignaled = false;
    int64_t startUs = nowUs();
    int idleRounds = 0;
    int64_t lastStatsUs = startUs;
    uint64_t fedSamples = 0;
    uint64_t decoderFrames = 0;
    uint64_t encoderFrames = 0;

    while (!encoderEos && !(noSurface && decoderEos)) {
        bool progress = false;

        // ---- 喂解码器 ----
        if (!inputDone) {
            ssize_t idx = AMediaCodec_dequeueInputBuffer(decoder, DECODER_INPUT_TIMEOUT_US);
            if (idx >= 0) {
                size_t bufSize = 0;
                uint8_t *buf = AMediaCodec_getInputBuffer(decoder, (size_t)idx, &bufSize);
                if (!buf) {
                    fprintf(stderr, "decoder input buffer null\n");
                    break;
                }
                ssize_t declared = AMediaExtractor_getSampleSize(extractor);
                ssize_t sampleSize = AMediaExtractor_readSampleData(extractor, buf, bufSize);
                if (fedSamples < 10 || declared != sampleSize) {
                    fprintf(stderr, "feed #%" PRIu64 ": declared=%zd read=%zd buf=%zu\n",
                            fedSamples, declared, sampleSize, bufSize);
                }
                if (sampleSize < 0) {
                    AMediaCodec_queueInputBuffer(decoder, (size_t)idx, 0, 0, nowUs(),
                                                 AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM);
                    inputDone = true;
                } else {
                    int64_t pts = AMediaExtractor_getSampleTime(extractor);
                    media_status_t qrc = AMediaCodec_queueInputBuffer(
                            decoder, (size_t)idx, 0, (size_t)sampleSize, pts, 0);
                    AMediaExtractor_advance(extractor);
                    if (fedSamples < 10 || qrc != AMEDIA_OK) {
                        fprintf(stderr, "queue #%" PRIu64 ": idx=%zd size=%zd rc=%d\n",
                                fedSamples, idx, sampleSize, qrc);
                    }
                    ++fedSamples;
                }
                progress = true;
            }
        }

        AMediaCodecBufferInfo info;
        ssize_t idx;

        // ---- 编码器输出 ----
        while ((idx = AMediaCodec_dequeueOutputBuffer(encoder, &info, 0)) >= 0) {
            if (idx == AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED) {
                writeCsd(encoder, out);
                progress = true;
                continue;
            }
            size_t bufSize = 0;
            uint8_t *buf = AMediaCodec_getOutputBuffer(encoder, (size_t)idx, &bufSize);
            if (buf && info.size > 0) {
                fwrite(buf + info.offset, 1, (size_t)info.size, out);
                ++encoderFrames;
            }
            AMediaCodec_releaseOutputBuffer(encoder, (size_t)idx, false);
            if (info.flags & AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM) {
                encoderEos = true;
            }
            progress = true;
        }
        if (idx == AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED) {
            writeCsd(encoder, out);
            progress = true;
        }

        // ---- 取解码结果：render=true 直接进编码器 surface ----
        while ((idx = AMediaCodec_dequeueOutputBuffer(decoder, &info, 0)) >= 0) {
            if (decoderFrames < 5) {
                fprintf(stderr, "dec release enter idx=%zd size=%zu flags=0x%x\n", idx,
                        (size_t)info.size, info.flags);
            }
            AMediaCodec_releaseOutputBuffer(decoder, (size_t)idx, !noSurface);
            if (decoderFrames < 5) {
                fprintf(stderr, "dec release done\n");
            }
            if (info.flags & AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM) {
                decoderEos = true;
            }
            ++decoderFrames;
            progress = true;
        }
        if (idx < 0 && idx != AMEDIACODEC_INFO_TRY_AGAIN_LATER && decoderFrames < 5) {
            fprintf(stderr, "dec dequeue info=%zd\n", idx);
        }
        static int decTryAgain = 0;
        if (idx == AMEDIACODEC_INFO_TRY_AGAIN_LATER && (++decTryAgain % 200) == 0) {
            fprintf(stderr, "dec dequeue try_again x%d (fed=%" PRIu64 ")\n", decTryAgain,
                    fedSamples);
        }
        if (idx == AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED) {
            progress = true;
        }

        // ---- 解码器 EOS 后通知编码器没有更多输入帧 ----
        if (decoderEos && !eosSignaled) {
            if (AMediaCodec_signalEndOfInputStream(encoder) == AMEDIA_OK) {
                eosSignaled = true;
            }
        }

        if (!progress) {
            if (++idleRounds > 2000) {  // ~10s 无进展
                fprintf(stderr, "transcode stalled\n");
                break;
            }
            usleep(5000);
        } else {
            idleRounds = 0;
        }

        int64_t now = nowUs();
        if (now - lastStatsUs >= 1000000) {
            fprintf(stderr,
                    "stats: fed=%" PRIu64 " dec=%" PRIu64 " enc=%" PRIu64
                    " inputDone=%d decEos=%d idle=%d\n",
                    fedSamples, decoderFrames, encoderFrames, inputDone, decoderEos,
                    idleRounds);
            lastStatsUs = now;
        }
    }

    fclose(out);

    fprintf(stderr,
            "final: fed=%" PRIu64 " dec=%" PRIu64 " enc=%" PRIu64
            " inputDone=%d decEos=%d encoderEos=%d\n",
            fedSamples, decoderFrames, encoderFrames, inputDone, decoderEos, encoderEos);
    printf("done: %s (%.2fs)\n", outputPath, (nowUs() - startUs) / 1e6);
    fflush(stdout);
    fflush(stderr);

    /*
     * 直接 _exit：AIDL Codec2 的 input surface 在 AMediaCodec_delete() 之后
     * 仍可能有 binder 回调在跑，正常析构会与已销毁的 mutex 相撞
     * （FORTIFY + SIGABRT）。进程马上结束，资源由内核回收，跳过释放更稳。
     */
    _exit(encoderEos ? 0 : 1);
}
