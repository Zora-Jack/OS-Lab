#include <stdio.h>
#include <unistd.h>

#define CHECK(expr) do { if (!(expr)) { \
    printf("[FAIL] dcache line %d: %s\n", __LINE__, #expr); return 1; \
} } while (0)

static int create_file(const char *path, char value)
{
    if (sys_touch(path) < 0) return -1;
    int fd = sys_open(path, O_RDWR);
    if (fd < 0) return -1;
    int n = sys_write(fd, &value, 1);
    sys_close(fd);
    return n == 1 ? 0 : -1;
}

static int read_byte(const char *path)
{
    int fd = sys_open(path, O_RDONLY);
    if (fd < 0) return -1;
    char value;
    int n = sys_read(fd, &value, 1);
    sys_close(fd);
    return n == 1 ? value : -1;
}

int main(void)
{
    CHECK(sys_mkdir("dctest") == 0 && sys_cd("dctest") == 0);
    CHECK(sys_mkdir("a") == 0 && sys_mkdir("b") == 0);
    CHECK(sys_open("a/same", O_RDONLY) == -1);
    CHECK(sys_open("a/same", O_RDONLY) == -1);
    CHECK(create_file("a/same", 'A') == 0);
    CHECK(create_file("b/same", 'B') == 0);
    CHECK(read_byte("a/same") == 'A' && read_byte("b/same") == 'B');
    CHECK(sys_touch("a/same") == -1);

    /* Reuse an empty directory's inode under a different parent. */
    CHECK(sys_mkdir("a/k") == 0 && read_byte("a/k/../same") == 'A');
    CHECK(sys_rmdir("a/k") == 0 && sys_mkdir("b/k") == 0);
    CHECK(sys_cd("a/k") == -1 && read_byte("b/k/../same") == 'B');
    CHECK(sys_rmdir("b/k") == 0);

    /* A new name binding must not change an old descriptor or hard link. */
    int old = sys_open("a/same", O_RDONLY);
    CHECK(old >= 0 && sys_ln("a/same", "b/alias") == 0);
    CHECK(read_byte("b/alias") == 'A');
    CHECK(sys_rm("a/same") == 0 && sys_open("a/same", O_RDONLY) == -1);
    CHECK(create_file("a/same", 'C') == 0 && read_byte("a/same") == 'C');
    CHECK(read_byte("b/alias") == 'A' && read_byte("b/same") == 'B');
    CHECK(sys_rm("b/alias") == 0 && sys_open("b/alias", O_RDONLY) == -1);
    char value;
    CHECK(sys_read(old, &value, 1) == 1 && value == 'A');
    sys_close(old);

    CHECK(sys_rm("a/same") == 0 && sys_rm("b/same") == 0);
    CHECK(sys_rmdir("a") == 0 && sys_rmdir("b") == 0);
    CHECK(sys_cd("..") == 0 && sys_rmdir("dctest") == 0);
    printf("[PASS] dcache names, misses, inode reuse, links and recreation\n");
    return 0;
}
