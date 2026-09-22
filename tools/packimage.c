/*
 * P1 任务五：双镜像组装工具（宿主机 C 语言参考版本）。
 *
 * 用法：packimage <构建目录>
 * 例如：packimage ./build
 * 输入：<目录>/kernel_image、<目录>/app_image
 * 输出：<目录>/image（会覆盖已有文件）
 *
 * 与 packimage.py 使用相同的布局：
 * [kernel_image][补齐扇区][app_image][补齐最后一个扇区]
 * 应用起点读取自 kernel_image 偏移 0x1f2 的四字节小端字段。
 * 这是开发机工具，使用宿主机 gcc 编译，不使用 RISC-V 交叉编译器。
 */
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SECTOR_SIZE 512U
#define APP_BASE_LOC 0x1f2L
#define COPY_BUFFER_SIZE 4096U

static void fail(const char *message)
{
    fprintf(stderr, "packimage: %s\n", message);
    exit(EXIT_FAILURE);
}

/* 将目录与文件名连接；返回的内存由调用方 free。 */
static char *make_path(const char *directory, const char *name)
{
    size_t size = strlen(directory) + strlen(name) + 2;
    char *path = malloc(size);
    if (path == NULL)
        fail("cannot allocate path");
    snprintf(path, size, "%s/%s", directory, name);
    return path;
}

static FILE *open_file(const char *path, const char *mode)
{
    FILE *file = fopen(path, mode);
    if (file == NULL) {
        perror(path);
        exit(EXIT_FAILURE);
    }
    return file;
}

/* 本实验 Linux 宿主机上 long 为 64 位；这里使用熟悉的 fseek/ftell。 */
static uint64_t file_size(FILE *file)
{
    if (fseek(file, 0, SEEK_END) != 0)
        fail("cannot seek to file end");
    long size = ftell(file);
    if (size < 0)
        fail("cannot determine file size");
    if (fseek(file, 0, SEEK_SET) != 0)
        fail("cannot rewind input file");
    return (uint64_t)size;
}

/* 一次读四个字节，再组合成整数，不依赖宿主机的字节序。 */
static uint32_t read_app_base(FILE *kernel)
{
    unsigned char bytes[4];
    if (fseek(kernel, APP_BASE_LOC, SEEK_SET) != 0)
        fail("cannot seek to application base field");
    if (fread(bytes, 1, sizeof(bytes), kernel) != sizeof(bytes))
        fail("cannot read application base field");
    return (uint32_t)bytes[0]
         | ((uint32_t)bytes[1] << 8)
         | ((uint32_t)bytes[2] << 16)
         | ((uint32_t)bytes[3] << 24);
}

/* 分批复制，避免为了组装镜像而一次把整个文件读入内存。 */
static void copy_file(FILE *input, FILE *output, uint64_t size)
{
    unsigned char buffer[COPY_BUFFER_SIZE];
    if (fseek(input, 0, SEEK_SET) != 0)
        fail("cannot rewind input before copying");
    while (size > 0) {
        size_t count = size > sizeof(buffer) ? sizeof(buffer) : (size_t)size;
        if (fread(buffer, 1, count, input) != count)
            fail("cannot read input contents");
        if (fwrite(buffer, 1, count, output) != count)
            fail("cannot write disk image");
        size -= count;
    }
}

static void write_zeros(FILE *output, uint64_t count)
{
    const unsigned char zeros[SECTOR_SIZE] = {0};
    while (count > 0) {
        size_t chunk = count > sizeof(zeros) ? sizeof(zeros) : (size_t)count;
        if (fwrite(zeros, 1, chunk, output) != chunk)
            fail("cannot write padding");
        count -= chunk;
    }
}

int main(int argc, char **argv)
{
    if (argc != 2) {
        fprintf(stderr, "Usage: %s <build-directory>\n", argv[0]);
        return EXIT_FAILURE;
    }

    char *kernel_path = make_path(argv[1], "kernel_image");
    char *app_path = make_path(argv[1], "app_image");
    char *image_path = make_path(argv[1], "image");
    FILE *kernel = open_file(kernel_path, "rb");
    FILE *apps = open_file(app_path, "rb");
    uint64_t kernel_bytes = file_size(kernel);
    uint64_t app_bytes = file_size(apps);

    if (kernel_bytes < SECTOR_SIZE)
        fail("kernel_image is smaller than one sector");

    /* 位置以元数据为准，并验证它符合当前动态紧邻布局。 */
    uint32_t app_base_sector = read_app_base(kernel);
    uint64_t app_start = (uint64_t)app_base_sector * SECTOR_SIZE;
    uint64_t expected_start =
        (kernel_bytes / SECTOR_SIZE + (kernel_bytes % SECTOR_SIZE != 0))
        * SECTOR_SIZE;
    if (app_start != expected_start)
        fail("application base does not match kernel_image size");
    if (app_bytes > UINT64_MAX - app_start - (SECTOR_SIZE - 1))
        fail("disk image size overflow");

    /* 所有布局检查通过后，才创建或清空最终输出文件。 */
    FILE *disk = open_file(image_path, "wb");
    copy_file(kernel, disk, kernel_bytes);
    write_zeros(disk, app_start - kernel_bytes);
    copy_file(apps, disk, app_bytes);

    uint64_t used_bytes = app_start + app_bytes;
    uint64_t tail_padding =
        (SECTOR_SIZE - used_bytes % SECTOR_SIZE) % SECTOR_SIZE;
    write_zeros(disk, tail_padding);

    /* fclose 会刷新输出缓冲区，因此这里也检查写入是否最终成功。 */
    if (fclose(disk) != 0)
        fail("cannot finish disk image");
    fclose(kernel);
    fclose(apps);

    printf("kernel_image: %" PRIu64 " bytes\n", kernel_bytes);
    printf("app_image: %" PRIu64 " bytes\n", app_bytes);
    printf("application base: sector %" PRIu32 "\n", app_base_sector);
    printf("disk image: %" PRIu64 " bytes\n", used_bytes + tail_padding);

    free(kernel_path);
    free(app_path);
    free(image_path);
    return EXIT_SUCCESS;
}

//gcc -std=c11 -Wall -Wextra -O2 tools/packimage.c -o build/packimage
//./build/packimage ./build