#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define CHECK(expr) do { if (!(expr)) { \
    printf("[FAIL] API line %d: %s\n", __LINE__, #expr); return 1; \
} } while (0)

/* The parent stays in the empty directory while its child changes to '..'. */
static int child(void)
{
    CHECK(sys_cd("..") == 0);
    CHECK(sys_rmdir("api_cwd") == -1);
    CHECK(sys_touch("api_cwd/from_child") == 0);
    return 0;
}

int main(int argc, char **argv)
{
    if (argc == 2 && !strcmp(argv[1], "child")) return child();
    CHECK(argc == 1);
    CHECK(sys_mkdir("api_cwd") == 0);
    CHECK(sys_cd("api_cwd") == 0);
    CHECK(sys_ls(NULL, 0) == 0 && sys_ls(NULL, 1) == 0);
    char *args[] = {argv[0], "child"};
    pid_t pid = sys_exec(args[0], 2, args);
    CHECK(pid > 0);
    sys_waitpid(pid);
    const char *name = "from_child";
    int fd = sys_open(name, O_RDWR);
    CHECK(fd >= 0);
    const uint32_t src[] = {0, 0x1234abcd, 0xffffffff};
    uint32_t dst[4] = {1, 1, 1, 0x98765432};
    CHECK(sys_write(fd, src, sizeof(src)) == sizeof(src));
    CHECK(sys_lseek(fd, 0, SEEK_CUR) == sizeof(src));
    CHECK(sys_lseek(fd, -(int)sizeof(src), SEEK_END) == 0);
    CHECK(sys_read(fd, dst, sizeof(dst)) == sizeof(src));
    for (int i = 0; i < 3; i++) CHECK(src[i] == dst[i]);
    CHECK(dst[3] == 0x98765432 && sys_read(fd, dst, 1) == 0);
    sys_close(fd);
    CHECK(sys_read(fd, dst, 1) == -1);
    CHECK(sys_rm(name) == 0);
    CHECK(sys_cd("..") == 0 && sys_rmdir("api_cwd") == 0);
    printf("[PASS] P6 API: cwd inheritance, process isolation and binary IO\n");
    return 0;
}
