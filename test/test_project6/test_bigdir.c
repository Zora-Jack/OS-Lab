#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* Run alone in a directory with room for one more entry. */
#define CHECK(expr) do { if (!(expr)) { \
    printf("[FAIL] bigdir line %d: %s\n", __LINE__, #expr); return 1; \
} } while (0)

static uint32_t base_blocks, base_inodes;

static int usage(uint32_t blocks, uint32_t files)
{
    uint32_t b, i;
    if (sys_statfs_usage(&b, &i) < 0) return 0;
    return b == base_blocks + blocks && i == base_inodes + files;
}

static char *file_name(int i)
{
    static char name[16] = "f";
    itoa(i, name + 1, sizeof(name) - 1, 10);
    return name;
}

int main(int argc, char **argv)
{
    int count = 831;
    if (argc > 1) {
        CHECK(argc == 2 && !strcmp(argv[1], "5000"));
        count = 5000;
    }
    CHECK(sys_statfs_usage(&base_blocks, &base_inodes) == 0);
    CHECK(sys_mkdir("bigdir") == 0 && sys_cd("bigdir") == 0);
    for (int i = 1; i <= count; i++) {
        CHECK(sys_touch(file_name(i)) == 0);
        if (i == 62 || i == 63 || i == 766 || i == 767 ||
            i == 830 || i == 831 || i == 5000) {
            uint32_t data = (i + 2 + 63) / 64;
            uint32_t blocks = data + (data > 12);
            CHECK(usage(blocks, i + 1));
            printf("[PASS] %d files, %u directory blocks incl. index\n", i, blocks);
        }
    }
    CHECK(sys_touch("f767") == -1);
    int fd = sys_open(file_name(count), O_RDWR);
    CHECK(fd >= 0 && sys_write(fd, "tail", 4) == 4);
    sys_close(fd);
    CHECK(sys_cache_sync() == 0);

    /* Remove the entire first indirect data block, but keep the next one. */
    for (int i = 767; i <= 830; i++) CHECK(sys_rm(file_name(i)) == 0);
    CHECK(sys_open("f767", O_RDONLY) == -1);
    uint32_t blocks = (count + 2 + 63) / 64 + 1; /* index and file data, minus hole */
    CHECK(usage(blocks, count + 1 - 64));
    CHECK(sys_touch("reuse") == 0 && usage(blocks, count + 2 - 64));
    CHECK(sys_rm("reuse") == 0);

    for (int i = 1; i <= 766; i++) CHECK(sys_rm(file_name(i)) == 0);
    for (int i = 831; i < count; i++) CHECK(sys_rm(file_name(i)) == 0);
    CHECK(usage(4, 2)); /* first block, one indirect block, index and file data */
    CHECK(sys_ls(NULL, 1) == 0);
    fd = sys_open(file_name(count), O_RDONLY);
    char buf[5] = {0};
    CHECK(fd >= 0 && sys_read(fd, buf, 4) == 4 && !strcmp(buf, "tail"));
    sys_close(fd);
    CHECK(sys_cd("..") == 0 && sys_rmdir("bigdir") == -1);
    CHECK(sys_cd("bigdir") == 0 && sys_rm(file_name(count)) == 0);
    CHECK(usage(1, 1));
    CHECK(sys_cd("..") == 0 && sys_rmdir("bigdir") == 0);
    CHECK(usage(0, 0));
    printf("[PASS] bigdir holes, lookup, rmdir and reclamation\n");
    return 0;
}
