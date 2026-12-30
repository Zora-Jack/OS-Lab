/* Run "exec test_echo" alone on a dual-core system with all 32 fd slots free.
 * The shell parser is exercised separately with the commands in test_echo.md. */
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define CHECK(expr) do { if (!(expr)) { \
    printf("[FAIL] echo line %d: %s\n", __LINE__, #expr); return 1; \
} } while (0)

#define NAME "echo_test/file"
#define LINK "echo_test/alias"
#define RECORDS 24

static int check_modes(void)
{
    CHECK(sys_open(NAME, O_WRONLY | O_APPEND) == -1);
    CHECK(sys_touch(NAME) == 0);
    int fd = sys_open(NAME, O_WRONLY);
    CHECK(fd >= 0 && sys_write(fd, "original", 8) == 8);
    sys_close(fd);
    int invalid[] = {0, O_APPEND, O_TRUNC, O_RDONLY | O_TRUNC, O_RDONLY | O_APPEND,
                     O_RDWR | O_TRUNC | O_APPEND, O_WRONLY | O_TRUNC | 0x400};
    for (unsigned i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++)
        CHECK(sys_open(NAME, invalid[i]) == -1);
    CHECK(sys_open("echo_test", O_RDWR | O_TRUNC) == -1);

    int slots[32];
    for (int i = 0; i < 32; i++) {
        slots[i] = sys_open(NAME, O_RDONLY);
        CHECK(slots[i] >= 0);
    }
    CHECK(sys_open(NAME, O_WRONLY | O_TRUNC) == -1);
    char buf[16] = {0};
    CHECK(sys_read(slots[0], buf, sizeof(buf)) == 8 && !strcmp(buf, "original"));
    for (int i = 0; i < 32; i++) sys_close(slots[i]);

    CHECK(sys_ln(NAME, LINK) == 0);
    int a = sys_open(NAME, O_RDWR | O_APPEND);
    int b = sys_open(LINK, O_WRONLY | O_APPEND);
    CHECK(a >= 0 && b >= 0 && sys_read(b, buf, 1) == -1);
    CHECK(sys_write(a, "A", 1) == 1 && sys_write(b, "B", 1) == 1);
    CHECK(sys_lseek(a, 0, SEEK_SET) == 0);
    CHECK(sys_write(a, "C", 1) == 1 && sys_lseek(a, 0, SEEK_CUR) == 11);
    CHECK(sys_lseek(a, 0, SEEK_SET) == 0);
    CHECK(sys_read(a, buf, sizeof(buf)) == 11 && !strcmp(buf, "originalABC"));

    fd = sys_open(LINK, O_WRONLY | O_TRUNC);
    CHECK(fd >= 0 && sys_read(fd, buf, 1) == -1);
    CHECK(sys_lseek(a, 0, SEEK_END) == 0);
    CHECK(sys_write(fd, "x", 1) == 1 && sys_write(b, "y", 1) == 1);
    CHECK(sys_read(a, buf, sizeof(buf)) == 2 && buf[0] == 'x' && buf[1] == 'y');
    sys_close(fd);
    sys_close(a);
    sys_close(b);
    CHECK(sys_rm(LINK) == 0);
    return 0;
}

static int check_blocks(void)
{
    int fd = sys_open(NAME, O_RDWR | O_TRUNC);
    uint32_t blocks, inodes, b, i;
    CHECK(fd >= 0 && sys_statfs_usage(&blocks, &inodes) == 0);
    CHECK(sys_lseek(fd, 4094, SEEK_SET) == 4094 && sys_write(fd, "x", 1) == 1);
    int a = sys_open(NAME, O_WRONLY | O_APPEND);
    CHECK(a >= 0 && sys_write(a, "abc", 3) == 3);
    char buf[5] = {0};
    CHECK(sys_lseek(fd, 4094, SEEK_SET) == 4094);
    CHECK(sys_read(fd, buf, 4) == 4 && !strcmp(buf, "xabc"));
    int offsets[] = {64 * 1024, 128 * 1024 * 1024, 0x7ffffffe};
    for (int j = 0; j < 3; j++) {
        CHECK(sys_lseek(fd, offsets[j], SEEK_SET) == offsets[j]);
        CHECK(sys_write(fd, "x", 1) == 1);
    }
    CHECK(sys_write(a, "!", 1) == -1);
    CHECK(sys_lseek(a, 0, SEEK_CUR) == 4098);
    sys_close(a);
    sys_close(fd);
    CHECK(sys_statfs_usage(&b, &i) == 0 && b > blocks && i == inodes);
    fd = sys_open(NAME, O_RDWR | O_TRUNC);
    CHECK(fd >= 0 && sys_lseek(fd, 0, SEEK_END) == 0);
    CHECK(sys_statfs_usage(&b, &i) == 0 && b == blocks && i == inodes);
    sys_close(fd);
    return 0;
}

/* Each write must publish a whole record, in order within each writer. */
static int append_records(char tag)
{
    int fd = sys_open(NAME, O_WRONLY | O_APPEND);
    CHECK(fd >= 0);
    for (int i = 0; i < RECORDS; i++) {
        char rec[] = {tag, 'a' + i, '\n'};
        CHECK(sys_write(fd, rec, sizeof(rec)) == sizeof(rec));
        sys_yield();
    }
    sys_close(fd);
    return 0;
}

int main(int argc, char **argv)
{
    if (argc == 2 && !strcmp(argv[1], "child")) return append_records('B');
    CHECK(argc == 1 && sys_mkdir("echo_test") == 0);
    CHECK(check_modes() == 0);
    printf("[PASS] echo flags, fd exhaustion, hard links and seek\n");
    CHECK(check_blocks() == 0);
    printf("[PASS] echo cross-block append and sparse truncation\n");

    CHECK(sys_set_affinity(sys_getpid(), 1) == 1);
    char *args[] = {"test_echo", "child"};
    pid_t child = sys_exec_affinity(args[0], 2, args, 2);
    CHECK(child > 0 && append_records('A') == 0);
    sys_waitpid(child);
    int fd = sys_open(NAME, O_RDONLY);
    char buf[2 * RECORDS * 3 + 1];
    CHECK(fd >= 0 && sys_read(fd, buf, sizeof(buf)) == 2 * RECORDS * 3);
    sys_close(fd);
    int seen[2] = {0};
    for (int i = 0; i < 2 * RECORDS * 3; i += 3) {
        int writer = buf[i] - 'A';
        CHECK((writer == 0 || writer == 1) && buf[i + 2] == '\n');
        CHECK(buf[i + 1] == 'a' + seen[writer]++);
    }
    CHECK(seen[0] == RECORDS && seen[1] == RECORDS);
    CHECK(sys_rm(NAME) == 0 && sys_rmdir("echo_test") == 0);
    printf("[PASS] echo concurrent append and cleanup\n");
    return 0;
}
