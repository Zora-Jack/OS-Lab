#include <stdio.h>
#include <string.h>
#include <unistd.h>

#ifndef SEEK_SET
#define SEEK_SET 0
#endif

#define BLK   4096
#define MB128 (128 * 1024 * 1024)

static char wbuf[3 * BLK];
static char rbuf[3 * BLK];
static int bad;

static void check(int ok, char *what)
{
    if (!ok)
    {
        bad++;
        if (bad <= 3)
        {
            printf("  FAIL: %s\n", what);
        }
    }
}

static void report(int id, char *what)
{
    printf("[%s] %d. %s\n", bad ? "FAIL" : "PASS", id, what);
    bad = 0;
}

static int same(char *a, char *b, int n)
{
    for (int i = 0; i < n; i++)
    {
        if (a[i] != b[i])
        {
            return 0;
        }
    }
    return 1;
}

static int zero(char *a, int n)
{
    for (int i = 0; i < n; i++)
    {
        if (a[i] != 0)
        {
            return 0;
        }
    }
    return 1;
}

static int exists(char *name)
{
    int fd = sys_open(name, O_RDONLY);
    if (fd < 0)
    {
        return 0;
    }
    sys_close(fd);
    return 1;
}

// 新建文件并写入 wbuf 的前 n 字节
static int create(char *name, int n)
{
    sys_touch(name);
    int fd = sys_open(name, O_WRONLY);
    if (fd < 0)
    {
        return 0;
    }
    int ok = n == 0 || sys_write(fd, wbuf, n) == n;
    sys_close(fd);
    return ok;
}

// 文件内容恰好是 wbuf 的前 n 字节
static int holds(char *name, int n)
{
    int fd = sys_open(name, O_RDONLY);
    if (fd < 0)
    {
        return 0;
    }
    int ok = sys_read(fd, rbuf, n + 100) == n && same(rbuf, wbuf, n);
    sys_close(fd);
    return ok;
}

// 删除后名字可以重新使用，新文件是空的
static int reusable(char *name)
{
    int ok = create(name, 0) && holds(name, 0) && create(name, 10) && holds(name, 10);
    sys_rm(name);
    return ok && !exists(name);
}

static void test_unaligned(void)
{
    int total = 10000, start = BLK - 6, got = 0, n;
    sys_touch("t1");
    int fd = sys_open("t1", O_RDWR);
    check(fd >= 0, "open");
    sys_lseek(fd, start, SEEK_SET);
    for (int i = 0; i < total; i += 777)
    {
        n = total - i < 777 ? total - i : 777;
        check(sys_write(fd, wbuf + i, n) == n, "write");
    }
    sys_lseek(fd, 0, SEEK_SET);
    check(sys_read(fd, rbuf, start) == start && zero(rbuf, start), "hole");
    while (got < total + 1 && (n = sys_read(fd, rbuf + got, 1001)) > 0)
    {
        got += n;
    }
    check(got == total && same(rbuf, wbuf, total), "data");

    sys_lseek(fd, start + 100, SEEK_SET);
    check(sys_write(fd, "XYZ", 3) == 3, "overwrite");
    sys_lseek(fd, start + 99, SEEK_SET);
    check(sys_read(fd, rbuf, 5) == 5 && rbuf[0] == wbuf[99] && rbuf[1] == 'X' &&
          rbuf[2] == 'Y' && rbuf[3] == 'Z' && rbuf[4] == wbuf[103], "overwrite data");
    sys_lseek(fd, start + total - 5, SEEK_SET);
    check(sys_read(fd, rbuf, 100) == 5, "size after overwrite");
    sys_close(fd);
    sys_rm("t1");
    check(!exists("t1"), "rm");
    report(1, "unaligned and cross-block read/write");
}

static void test_recycle(void)
{
    for (int i = 0; i < 40; i++)
    {
        sys_mkdir("t2");
        sys_cd("t2");
        check(create("f", 0) && holds("f", 0), "new file is empty");
        check(create("f", 2 * BLK + 1) && holds("f", 2 * BLK + 1), "data");
        sys_rm("f");
        check(!exists("f"), "rm");
        sys_cd("..");
        sys_rmdir("t2");
    }
    check(reusable("t2"), "rmdir");
    report(2, "create and delete 40 times");
}

static void test_errors(void)
{
    check(sys_open("none", O_RDWR) < 0, "open missing file");
    sys_rm("none");
    sys_rmdir("none");

    check(create("t3", 5000), "create");
    sys_cd("none");
    check(exists("t3"), "cd to missing directory");
    sys_touch("t3");
    check(holds("t3", 5000), "touch twice keeps data");
    sys_mkdir("t3");
    check(holds("t3", 5000), "mkdir over file keeps data");

    sys_mkdir("d3");
    sys_cd("d3");
    create("in", 10);
    sys_cd("..");
    sys_mkdir("d3");
    sys_cd("d3");
    check(holds("in", 10), "mkdir twice keeps directory");
    sys_rm("in");
    sys_cd("..");

    check(sys_read(-1, rbuf, 1) <= 0 && sys_write(-1, wbuf, 1) <= 0, "fd -1");
    check(sys_read(1000, rbuf, 1) <= 0 && sys_write(1000, wbuf, 1) <= 0, "fd 1000");
    sys_close(-1);
    sys_close(1000);
    int fd = sys_open("t3", O_RDONLY);
    check(sys_write(fd, "#", 1) <= 0, "write on read-only fd");
    sys_close(fd);
    check(sys_read(fd, rbuf, 1) <= 0, "read after close");
    check(holds("t3", 5000), "data unchanged");

    sys_rm("t3");
    check(!exists("t3"), "one rm is enough");
    sys_rmdir("d3");
    check(reusable("d3"), "one rmdir is enough");
    report(3, "errors are handled");
}

static void test_dirs(void)
{
    sys_mkdir("t4");
    sys_cd("t4");
    sys_mkdir("a");
    sys_cd("a");
    sys_mkdir("b");
    sys_cd("b");
    sys_mkdir("c");
    check(create("fb", 20), "create in t4/a/b");
    sys_cd("c");
    check(create("fc", 30), "create in t4/a/b/c");
    sys_cd("../../../..");
    check(!exists("fb") && !exists("fc"), "cd ../../../..");

    sys_cd("t4/a/./b/../b/c");
    check(holds("fc", 30) && !exists("fb"), "cd t4/a/./b/../b/c");
    sys_cd("./..");
    check(holds("fb", 20) && !exists("fc"), "cd ./..");
    sys_cd("../../..");

    sys_rmdir("t4");
    sys_cd("t4/a");
    sys_rmdir("b");
    sys_cd("b/c");
    check(holds("fc", 30), "rmdir non-empty is refused");

    sys_rm("fc");
    sys_cd("..");
    sys_rm("fb");
    sys_rmdir("c");
    check(reusable("c"), "rmdir c");
    sys_cd("..");
    sys_rmdir("b");
    sys_cd("..");
    sys_rmdir("a");
    sys_cd("..");
    sys_rmdir("t4");
    check(reusable("t4"), "rmdir t4");
    report(4, "nested directories and paths");
}

static void test_link(void)
{
    check(create("t5", 5000), "create");
    sys_ln("t5", "t5a");
    sys_ln("t5a", "t5b");
    sys_ln("none", "t5x");
    check(!exists("t5x"), "ln missing file");

    int fd = sys_open("t5a", O_WRONLY);
    sys_lseek(fd, 5000, SEEK_SET);
    check(sys_write(fd, wbuf + 5000, 1000) == 1000, "write link");
    sys_close(fd);
    check(holds("t5", 6000) && holds("t5b", 6000), "links share data");

    sys_rm("t5");
    check(!exists("t5") && holds("t5a", 6000) && holds("t5b", 6000), "rm original");
    sys_rm("t5a");
    check(!exists("t5a") && holds("t5b", 6000), "rm second");
    sys_rm("t5b");
    check(!exists("t5b"), "rm last");
    report(5, "hard links");
}

static void test_big(void)
{
    // 每组连续跨越 16 个块边界，直接块数量不同时也能覆盖直接与间接索引的交界
    int first[3] = {0, 512, 1024};
    sys_touch("t6");
    int fd = sys_open("t6", O_RDWR);
    check(fd >= 0, "open");
    for (int g = 0; g < 3; g++)
    {
        for (int i = 1; i <= 16; i++)
        {
            sys_lseek(fd, (first[g] + i) * BLK - 5, SEEK_SET);
            check(sys_write(fd, wbuf + g * 100 + i, 10) == 10, "write");
        }
    }
    sys_lseek(fd, MB128 - 5, SEEK_SET);
    check(sys_write(fd, wbuf, 100) == 100, "write at 128MB");
    sys_close(fd);

    fd = sys_open("t6", O_RDONLY);
    for (int g = 0; g < 3; g++)
    {
        for (int i = 1; i <= 16; i++)
        {
            sys_lseek(fd, (first[g] + i) * BLK - 5, SEEK_SET);
            check(sys_read(fd, rbuf, 10) == 10 && same(rbuf, wbuf + g * 100 + i, 10), "read");
        }
    }
    sys_lseek(fd, MB128 - 5, SEEK_SET);
    check(sys_read(fd, rbuf, 200) == 100 && same(rbuf, wbuf, 100), "read at 128MB");
    sys_lseek(fd, MB128 / 2, SEEK_SET);
    check(sys_read(fd, rbuf, BLK) == BLK && zero(rbuf, BLK), "hole");
    sys_close(fd);
    sys_rm("t6");
    check(!exists("t6"), "rm");
    report(6, "128MB file and indirect blocks");
}

int main(void)
{
    for (int i = 0; i < 3 * BLK; i++)
    {
        wbuf[i] = 'a' + (i * 7 + i / BLK) % 26;
    }
    sys_move_cursor(0, 0);
    printf("statfs before:\n");
    sys_statfs();
    test_unaligned();
    test_recycle();
    test_errors();
    test_dirs();
    test_link();
    test_big();
    printf("statfs after, used blocks and inodes should be the same:\n");
    sys_statfs();
    printf("fstest finished\n");
    return 0;
}
