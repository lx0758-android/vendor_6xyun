// Copyright 2026 6xyun
//
// rkvdec_shim 的最小验证程序：
//   rkvdec_shim_test <h264|hevc> <input> <output.nv12>
//
// 把整个 Annex-B 文件喂给 shim，flush 后按显示顺序写出所有紧凑 NV12 帧。

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "rkvdec_shim.h"

static int write_all(int fd, const void* data, size_t len) {
    const uint8_t* p = data;
    while (len > 0) {
        ssize_t n = write(fd, p, len);
        if (n <= 0) {
            if (n < 0 && errno == EINTR) continue;
            return -1;
        }
        p += n;
        len -= (size_t)n;
    }
    return 0;
}

int main(int argc, char** argv) {
    if (argc != 4) {
        fprintf(stderr, "usage: %s <h264|hevc> <input> <output.nv12>\n", argv[0]);
        return 2;
    }

    uint32_t codec;
    if (strcmp(argv[1], "h264") == 0) {
        codec = RKVDEC_CODEC_H264;
    } else if (strcmp(argv[1], "hevc") == 0) {
        codec = RKVDEC_CODEC_HEVC;
    } else {
        fprintf(stderr, "unknown codec: %s\n", argv[1]);
        return 2;
    }

    int in_fd = open(argv[2], O_RDONLY);
    if (in_fd < 0) {
        perror("open input");
        return 1;
    }
    off_t input_size = lseek(in_fd, 0, SEEK_END);
    if (input_size <= 0 || lseek(in_fd, 0, SEEK_SET) < 0) {
        perror("seek input");
        close(in_fd);
        return 1;
    }
    uint8_t* input = malloc((size_t)input_size);
    if (!input) {
        close(in_fd);
        return 1;
    }
    size_t read_total = 0;
    while (read_total < (size_t)input_size) {
        ssize_t n = read(in_fd, input + read_total, (size_t)input_size - read_total);
        if (n <= 0) break;
        read_total += (size_t)n;
    }
    close(in_fd);

    int out_fd = open(argv[3], O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (out_fd < 0) {
        perror("open output");
        free(input);
        return 1;
    }

    RkvdecDecoder* decoder = rkvdec_create(codec);
    if (!decoder) {
        fprintf(stderr, "rkvdec_create failed\n");
        free(input);
        close(out_fd);
        return 1;
    }

    uint32_t width = 0, height = 0;
    size_t capacity = 4096 * 2304 * 3 / 2;
    uint8_t* frame = malloc(capacity);
    if (!frame) {
        rkvdec_destroy(decoder);
        free(input);
        close(out_fd);
        return 1;
    }

    if (rkvdec_queue(decoder, input, read_total, 0) != RKVDEC_OK) {
        fprintf(stderr, "queue failed\n");
        goto done;
    }

    int frames = 0;
    int flushed = 0;
    for (int iter = 0; iter < 100000; iter++) {
        RkvdecFrameInfo info;
        int rc = rkvdec_dequeue(decoder, frame, capacity, &info);
        if (rc == RKVDEC_OK) {
            if (width == 0) {
                rkvdec_get_size(decoder, &width, &height);
                fprintf(stderr, "stream size: %ux%u\n", width, height);
            }
            size_t frame_size = (size_t)info.width * info.height * 3 / 2;
            if (write_all(out_fd, frame, frame_size) != 0) {
                perror("write");
                goto done;
            }
            frames++;
            flushed = 0;
            continue;
        }
        if (rc == RKVDEC_TRY_AGAIN) {
            if (!flushed) {
                int frc = rkvdec_flush(decoder);
                if (frc == RKVDEC_OK) {
                    flushed = 1;
                    continue;
                }
                if (frc == RKVDEC_TRY_AGAIN) {
                    continue;
                }
                fprintf(stderr, "flush failed\n");
            }
            break;
        }
        fprintf(stderr, "dequeue failed\n");
        break;
    }

    fprintf(stderr, "decoded frames: %d\n", frames);

done:
    rkvdec_destroy(decoder);
    free(frame);
    free(input);
    close(out_fd);
    return 0;
}
