/*
 * Project 6 A-core mutual test (items 1-6)
 *
 * Usage (in shell):
 *     exec mutual_test
 *
 * It creates its own files under /mt_* and removes them at the end.
 * Item 2 / 5 / 6 also print statfs before/after; compare the numbers
 * (expected deltas are noted in the prompts).
 */
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static char wbuf[16000];
static char rbuf[16000];

static int checks = 0;
static int fails  = 0;
static const char *fail_notes[64];
static int nfail_notes = 0;

static void check(int cond, const char *name)
{
    checks++;
    if (!cond) {
        fails++;
        if (nfail_notes < 64) fail_notes[nfail_notes++] = name;
        printf("[FAIL] %s\n", name);
    }
}

static char pat_byte(int i, int seed)
{
    return (char)((i * 37 + seed + (i >> 8) * 13) & 0xff);
}

static void fill_pat(char *b, int len, int seed)
{
    for (int i = 0; i < len; i++)
        b[i] = pat_byte(i, seed);
}

static int buf_eq(const char *a, const char *b, int len)
{
    for (int i = 0; i < len; i++)
        if (a[i] != b[i]) return 0;
    return 1;
}

static int is_zero(const char *b, int len)
{
    for (int i = 0; i < len; i++)
        if (b[i] != 0) return 0;
    return 1;
}

static int read_at(int fd, int off, char *dst, int len)
{
    if (sys_lseek(fd, off, SEEK_SET) < 0) return -1;
    return sys_read(fd, dst, len);
}

/* 只用相对路径回到根：根目录的 ".." 指向根自己，连续 .. 最终一定停在根 */
static void goto_root(void)
{
    for (int i = 0; i < 16; i++)
        sys_cd("..");
}

/* 只删确实存在的路径，避免清理时刷一堆 "not found" */
static void try_rmfile(const char *path)
{
    int fd = sys_open((char *)path, O_RDONLY);
    if (fd >= 0) {
        sys_close(fd);
        sys_rm((char *)path);
    }
}

static void try_rmdir(const char *path)
{
    goto_root();
    if (sys_cd((char *)path) == 0) {
        goto_root();
        sys_rmdir((char *)path);
    }
}

static void cleanup_all(void)
{
    goto_root();
    try_rmfile("mt_rw.txt");

    try_rmfile("mt_d2/f");
    try_rmdir("mt_d2");
    try_rmfile("mt_f2");

    try_rmfile("mt_e3");
    try_rmdir("mt_e3d");

    try_rmfile("mt_d4/a/b/c/deep.txt");
    try_rmfile("mt_d4/a/b/b_file");
    try_rmdir("mt_d4/a/b/c");
    try_rmdir("mt_d4/a/b");
    try_rmdir("mt_d4/a");
    try_rmdir("mt_d4");

    try_rmfile("mt_h1");
    try_rmfile("mt_h2");
    try_rmfile("mt_h3");
    try_rmdir("mt_ldir");
    try_rmfile("mt_ldir2");

    try_rmfile("mt_big");
    goto_root();
}

/* ---------------- item 1: cross-block & unaligned R/W ---------------- */
static void test1(void)
{
    printf("== [1] cross-block / unaligned R/W ==\n");
    goto_root();
    sys_touch("mt_rw.txt");
    int fd = sys_open("mt_rw.txt", O_RDWR);
    check(fd >= 0, "1.1 open new file");

    fill_pat(wbuf, 9000, 7);
    check(sys_lseek(fd, 123, SEEK_SET) == 123, "1.2 lseek to unaligned 123");
    check(sys_write(fd, wbuf, 9000) == 9000, "1.3 write 9000B across blocks");

    check(sys_lseek(fd, 123, SEEK_SET) == 123, "1.4 rewind to 123");
    memset(rbuf, 0, 9000);
    check(sys_read(fd, rbuf, 9000) == 9000, "1.5 read back 9000B");
    check(buf_eq(rbuf, wbuf, 9000), "1.6 cross-block data match");

    check(sys_lseek(fd, 0, SEEK_SET) == 0, "1.7 seek 0");
    memset(rbuf, 0x5a, 123);
    check(sys_read(fd, rbuf, 123) == 123, "1.8 read prefix");
    check(is_zero(rbuf, 123), "1.9 prefix before write is zero (hole)");

    /* unaligned overwrite crossing a block boundary */
    fill_pat(wbuf, 5000, 99);
    check(sys_lseek(fd, 4000, SEEK_SET) == 4000, "1.10 seek 4000");
    check(sys_write(fd, wbuf, 5000) == 5000, "1.11 overwrite 5000B unaligned");
    memset(rbuf, 0, 5000);
    check(read_at(fd, 4000, rbuf, 5000) == 5000, "1.12 read overwritten range");
    check(buf_eq(rbuf, wbuf, 5000), "1.13 overwritten data match");

    memset(rbuf, 0, 123);
    int n = read_at(fd, 9000, rbuf, 123);
    int tail_ok = (n == 123);
    for (int i = 0; i < 123 && tail_ok; i++) {
        int idx = 8877 + i;                 /* original offset in first pattern */
        if (rbuf[i] != pat_byte(idx, 7)) tail_ok = 0;
    }
    check(tail_ok, "1.14 tail beyond overwrite intact");

    check(sys_lseek(fd, 0, SEEK_END) == 9123, "1.15 file size is 9123");
    check(sys_read(fd, rbuf, 10) == 0, "1.16 read at EOF returns 0");
    sys_close(fd);

    fd = sys_open("mt_rw.txt", O_RDONLY);
    check(fd >= 0, "1.17 reopen read-only");
    fill_pat(wbuf, 5000, 99);
    memset(rbuf, 0, 5000);
    check(read_at(fd, 4000, rbuf, 5000) == 5000 && buf_eq(rbuf, wbuf, 5000),
          "1.18 data persisted after reopen");
    if (fd >= 0) sys_close(fd);
    sys_rm("mt_rw.txt");
}

/* ---------------- item 2: allocation & reclaim ---------------- */
static void test2(void)
{
    printf("== [2] allocation / reclaim ==\n");
    goto_root();
    printf("statfs BEFORE:\n");
    sys_statfs();

    int ok = 1;
    for (int i = 0; i < 5; i++) {
        if (sys_mkdir("mt_d2") != 0) ok = 0;
        if (sys_touch("mt_d2/f") != 0) ok = 0;
        int fd = sys_open("mt_d2/f", O_RDWR);
        if (fd < 0) { ok = 0; break; }
        fill_pat(wbuf, 5000, i);
        if (sys_write(fd, wbuf, 5000) != 5000) ok = 0;
        sys_close(fd);

        fd = sys_open("mt_d2/f", O_RDONLY);
        memset(rbuf, 0, 5000);
        if (fd < 0 || sys_read(fd, rbuf, 5000) != 5000 || !buf_eq(rbuf, wbuf, 5000))
            ok = 0;
        if (fd >= 0) sys_close(fd);

        if (sys_rm("mt_d2/f") != 0) ok = 0;
        if (sys_rmdir("mt_d2") != 0) ok = 0;
    }
    check(ok, "2.1 5x mkdir/touch/write/read/rm/rmdir");

    ok = 1;
    for (int i = 0; i < 10; i++) {
        if (sys_touch("mt_f2") != 0) ok = 0;
        if (sys_rm("mt_f2") != 0) ok = 0;
    }
    check(ok, "2.2 10x touch/rm same file");
    printf("statfs AFTER (must equal BEFORE, no resource leak):\n");
    sys_statfs();
}

/* ---------------- item 3: exceptions & boundaries ---------------- */
static void test3(void)
{
    printf("== [3] exceptions / boundaries ==\n");
    goto_root();
    int fd;

    check(sys_open("no_such_file", O_RDONLY) < 0, "3.1 open nonexistent -> -1");
    check(sys_touch("no_dir/file") != 0, "3.2 touch bad parent path -> fail");
    check(sys_touch("mt_e3") == 0, "3.3 touch");
    check(sys_touch("mt_e3") != 0, "3.4 duplicate touch -> fail");
    check(sys_mkdir("mt_e3d") == 0, "3.5 mkdir");
    check(sys_mkdir("mt_e3d") != 0, "3.6 duplicate mkdir -> fail");
    check(sys_open("mt_e3d", O_RDONLY) < 0, "3.7 open directory -> -1");
    check(sys_rm("mt_e3d") != 0, "3.8 rm directory -> fail");
    check(sys_rmdir("mt_e3") != 0, "3.9 rmdir file -> fail");
    check(sys_rm("no_such") != 0 && sys_rmdir("no_such") != 0,
          "3.10 rm/rmdir nonexistent -> fail");

    fd = sys_open("mt_e3", O_RDWR);
    check(fd >= 0, "3.11 open O_RDWR");
    check(sys_read(-1, rbuf, 10) < 0 && sys_write(-1, wbuf, 10) < 0,
          "3.12 read/write fd -1 -> -1");
    check(sys_read(100, rbuf, 10) < 0 && sys_write(100, wbuf, 10) < 0,
          "3.13 read/write huge fd -> -1");
    check(sys_read(fd, rbuf, 0) == 0 && sys_write(fd, wbuf, 0) == 0,
          "3.14 size 0 -> 0");
    check(sys_read(fd, rbuf, -1) < 0 && sys_write(fd, wbuf, -1) < 0,
          "3.15 size < 0 -> -1");
    check(sys_lseek(fd, 0, 99) < 0, "3.16 bad whence -> -1");
    check(sys_lseek(fd, -1, SEEK_SET) < 0, "3.17 negative offset -> -1");
    sys_close(fd);
    check(sys_read(fd, rbuf, 1) < 0 && sys_write(fd, wbuf, 1) < 0,
          "3.18 read/write closed fd -> -1");
    sys_close(100);
    int fd_chk = sys_open("mt_e3", O_RDONLY);
    check(fd_chk >= 0, "3.19 close bad fd does not crash");
    if (fd_chk >= 0) sys_close(fd_chk);
    check(sys_ln("no_such", "mt_x") != 0, "3.20 ln missing source -> fail");

    fd = sys_open("mt_e3", O_RDONLY);
    check(fd >= 0 && sys_write(fd, wbuf, 4) < 0, "3.21 write O_RDONLY -> -1");
    if (fd >= 0) sys_close(fd);
    fd = sys_open("mt_e3", O_WRONLY);
    check(fd >= 0 && sys_read(fd, rbuf, 4) < 0, "3.22 read O_WRONLY -> -1");
    if (fd >= 0) sys_close(fd);

    fd = sys_open("mt_e3", O_RDWR);
    check(fd >= 0 && sys_write(fd, "ok", 2) == 2 &&
          sys_lseek(fd, 0, SEEK_SET) == 0 &&
          sys_read(fd, rbuf, 2) == 2 && rbuf[0] == 'o' && rbuf[1] == 'k',
          "3.23 fs still usable after errors");
    if (fd >= 0) sys_close(fd);

    sys_rm("mt_e3");
    sys_rmdir("mt_e3d");
}

/* ---------------- item 4: multi-level dirs & path -- */
static void test4(void)
{
    printf("== [4] multi-level dirs / paths ==\n");
    goto_root();
    int ok = 1;

    if (sys_mkdir("mt_d4") != 0) ok = 0;
    if (sys_cd("mt_d4") != 0) ok = 0;
    if (sys_mkdir("a") != 0) ok = 0;
    if (sys_cd("a") != 0) ok = 0;
    if (sys_mkdir("b") != 0) ok = 0;
    if (sys_cd("b") != 0) ok = 0;
    if (sys_mkdir("c") != 0) ok = 0;
    if (sys_cd("c") != 0) ok = 0;
    if (sys_touch("deep.txt") != 0) ok = 0;
    int fd = sys_open("deep.txt", O_RDWR);
    int wok = (fd >= 0 && sys_write(fd, "deep-data", 9) == 9);
    if (!wok) ok = 0;
    if (fd >= 0) sys_close(fd);
    check(ok, "4.1 create /mt_d4/a/b/c/deep.txt with relative paths");

    check(sys_cd("..") == 0 && sys_touch("b_file") == 0,
          "4.2 cd .. to parent, touch there");
    check(sys_cd(".") == 0, "4.2a cd . stays in current dir");
    fd = sys_open("./c/deep.txt", O_RDONLY);
    memset(rbuf, 0, 9);
    check(fd >= 0 && sys_read(fd, rbuf, 9) == 9 && buf_eq(rbuf, "deep-data", 9),
          "4.2b open ./c/deep.txt via . path");
    if (fd >= 0) sys_close(fd);

    fd = sys_open("c/deep.txt", O_RDONLY);
    memset(rbuf, 0, 9);
    check(fd >= 0 && sys_read(fd, rbuf, 9) == 9 && buf_eq(rbuf, "deep-data", 9),
          "4.3 open c/deep.txt relative from parent");
    if (fd >= 0) sys_close(fd);

    check(sys_cd("../..") == 0, "4.4 cd ../.. back to /mt_d4");
    fd = sys_open("a/b/c/deep.txt", O_RDONLY);
    int fd2 = sys_open("a/b/b_file", O_RDONLY);
    check(fd >= 0 && fd2 >= 0, "4.5 multi-level relative paths from /mt_d4");
    if (fd >= 0) sys_close(fd);
    if (fd2 >= 0) sys_close(fd2);
    fd = sys_open("a/b/../b/c/deep.txt", O_RDONLY);
    check(fd >= 0, "4.5b relative path containing ..");
    if (fd >= 0) sys_close(fd);

    goto_root();
    fd = sys_open("mt_d4/a/b/c/deep.txt", O_RDONLY);
    check(fd >= 0, "4.6 back to root, open multi-level relative path");
    if (fd >= 0) sys_close(fd);
    fd = sys_open("./mt_d4/a/b/c/deep.txt", O_RDONLY);
    check(fd >= 0, "4.7 relative path with ./ prefix");
    if (fd >= 0) sys_close(fd);

    check(sys_rmdir("mt_d4/a") != 0, "4.8 rmdir non-empty dir rejected");
    check(sys_rmdir("mt_d4/a/b/c/deep.txt") != 0, "4.9 rmdir file rejected");
    check(sys_cd("no/such/dir") != 0, "4.10 cd nonexistent rejected");
    fd = sys_open("mt_d4/a/b/b_file", O_RDONLY);
    check(fd >= 0, "4.11 cwd unchanged after failed cd");
    if (fd >= 0) sys_close(fd);

    check(sys_cd("..") == 0, "4.12 cd .. at root");
    fd = sys_open("mt_d4/a/b/c/deep.txt", O_RDONLY);
    check(fd >= 0, "4.13 still at root after cd ..");
    if (fd >= 0) sys_close(fd);

    sys_rm("mt_d4/a/b/c/deep.txt");
    sys_rm("mt_d4/a/b/b_file");
    sys_rmdir("mt_d4/a/b/c");
    sys_rmdir("mt_d4/a/b");
    sys_rmdir("mt_d4/a");
    check(sys_rmdir("mt_d4") == 0, "4.14 cleanup after emptying");
}

/* ---------------- item 5: hard link & refcount ---------------- */
static void test5(void)
{
    printf("== [5] hard link / refcount ==\n");
    goto_root();
    sys_touch("mt_h1");
    int fd = sys_open("mt_h1", O_RDWR);
    check(fd >= 0 && sys_write(fd, "hardlink-content", 16) == 16,
          "5.1 create file with content");
    if (fd >= 0) sys_close(fd);

    check(sys_ln("mt_h1", "mt_h2") == 0, "5.2 ln h1 -> h2");
    check(sys_ln("mt_h1", "mt_h3") == 0, "5.3 ln h1 -> h3");
    check(sys_ln("mt_h1", "mt_h2") != 0, "5.4 ln to existing name rejected");
    check(sys_mkdir("mt_ldir") == 0 &&
          sys_ln("mt_ldir", "mt_ldir2") != 0,
          "5.5 ln on directory rejected");
    sys_rmdir("mt_ldir");

    printf("ls -l /mt_h1 (expect one inode, nlink=3, size=16):\n");
    sys_ls("mt_h1", 1);
    printf("ls -l /mt_h2 (expect same inode, nlink=3):\n");
    sys_ls("mt_h2", 1);

    check(sys_rm("mt_h1") == 0, "5.6 rm original name h1");
    fd = sys_open("mt_h2", O_RDONLY);
    memset(rbuf, 0, 16);
    check(fd >= 0 && sys_read(fd, rbuf, 16) == 16 &&
          buf_eq(rbuf, "hardlink-content", 16),
          "5.7 content still readable via h2");
    if (fd >= 0) sys_close(fd);

    fd = sys_open("mt_h3", O_RDONLY);
    memset(rbuf, 0, 16);
    check(fd >= 0 && sys_read(fd, rbuf, 16) == 16 &&
          buf_eq(rbuf, "hardlink-content", 16),
          "5.8 content still readable via h3");
    if (fd >= 0) sys_close(fd);

    printf("statfs with 2 links left (inode/blocks still held):\n");
    sys_statfs();

    check(sys_rm("mt_h2") == 0, "5.9 rm second link h2");
    fd = sys_open("mt_h3", O_RDONLY);
    memset(rbuf, 0, 16);
    check(fd >= 0 && sys_read(fd, rbuf, 16) == 16 &&
          buf_eq(rbuf, "hardlink-content", 16),
          "5.10 content readable via last link h3");
    if (fd >= 0) sys_close(fd);

    check(sys_rm("mt_h3") == 0, "5.11 rm last link h3");
    check(sys_open("mt_h3", O_RDONLY) < 0, "5.12 file gone after last link");
    printf("statfs after last rm (inode & data block released):\n");
    sys_statfs();
}

/* ---------------- item 6: big file & indirect index ---------------- */
static void test6(void)
{
    printf("== [6] big file / indirect index / sparse ==\n");
    goto_root();
    sys_rm("mt_big");
    printf("statfs BEFORE big file (baseline):\n");
    sys_statfs();

    check(sys_touch("mt_big") == 0, "6.1 touch big file");
    int fd = sys_open("mt_big", O_RDWR);
    check(fd >= 0, "6.2 open O_RDWR");
    if (fd < 0) return;

    int big_off = 128 * 1024 * 1024;
    check(sys_lseek(fd, 0, SEEK_SET) == 0 && sys_write(fd, "HEAD", 4) == 4,
          "6.3 write direct block");
    check(sys_lseek(fd, 4096 * 12, SEEK_SET) == 4096 * 12 &&
          sys_write(fd, "BLK12", 5) == 5,
          "6.4 write first single-indirect block");
    check(sys_lseek(fd, 4096 * 100, SEEK_SET) == 4096 * 100 &&
          sys_write(fd, "BLK100", 6) == 6,
          "6.5 write single-indirect block 100");
    check(sys_lseek(fd, big_off, SEEK_SET) == big_off &&
          sys_write(fd, "END@128MB", 9) == 9,
          "6.6 write at 128MB offset (double indirect)");

    /* 跨一级间接最后一个块(1035) -> 二级间接第一个块(1036) 边界 */
    int cross_off = 4096 * 1036 - 8;
    check(sys_lseek(fd, cross_off, SEEK_SET) == cross_off &&
          sys_write(fd, "CROSS12BOUNDARY!", 16) == 16,
          "6.6b write across single->double indirect boundary");

    check(read_at(fd, 0, rbuf, 4) == 4 && buf_eq(rbuf, "HEAD", 4),
          "6.7 read back direct block");
    check(read_at(fd, 4096 * 12, rbuf, 5) == 5 && buf_eq(rbuf, "BLK12", 5),
          "6.8 read back indirect block 12");
    check(read_at(fd, 4096 * 100, rbuf, 6) == 6 && buf_eq(rbuf, "BLK100", 6),
          "6.9 read back block 100");
    check(read_at(fd, cross_off, rbuf, 16) == 16 &&
          buf_eq(rbuf, "CROSS12BOUNDARY!", 16),
          "6.9b read back across single->double boundary");
    memset(rbuf, 0x5a, 16);
    check(read_at(fd, 64 * 1024 * 1024, rbuf, 16) == 16 && is_zero(rbuf, 16),
          "6.10 hole at 64MB reads as zeros");
    check(read_at(fd, big_off, rbuf, 9) == 9 && buf_eq(rbuf, "END@128MB", 9),
          "6.11 read back data at 128MB");
    memset(rbuf, 0x5a, 16);
    check(read_at(fd, big_off - 4096, rbuf, 16) == 16 && is_zero(rbuf, 16),
          "6.12 hole before last block reads as zeros");

    check(sys_lseek(fd, 0, SEEK_END) == big_off + 9, "6.13 SEEK_END = 128MB + 9");
    check(sys_lseek(fd, -9, SEEK_CUR) == big_off, "6.14 SEEK_CUR -9");
    check(sys_read(fd, rbuf, 9) == 9 && buf_eq(rbuf, "END@128MB", 9),
          "6.15 read after SEEK_CUR");
    check(sys_read(fd, rbuf, 1) == 0, "6.16 read at EOF returns 0");
    check(sys_lseek(fd, -1, SEEK_SET) < 0, "6.17 lseek to -1 rejected");
    sys_close(fd);

    printf("ls -l /mt_big (expect size=%d):\n", big_off + 9);
    sys_ls("mt_big", 1);
    printf("statfs AFTER write (must be > BEFORE; after rm equals BEFORE):\n");
    sys_statfs();

    check(sys_rm("mt_big") == 0, "6.18 rm big file");
    check(sys_open("mt_big", O_RDONLY) < 0, "6.19 big file gone");
    printf("statfs AFTER rm (indirect blocks reclaimed, equals BEFORE):\n");
    sys_statfs();
}

int main(void)
{
    printf("===== Project 6 A-core mutual test (items 1-6) =====\n");
    cleanup_all();

    test1();
    test2();
    test3();
    test4();
    test5();
    test6();

    cleanup_all();

    /* 清屏后在顶部单独打印结论，避免长输出滚动后最后一行重叠看不清 */
    sys_clear();
    printf("===== Project 6 A-core mutual test (items 1-6) =====\n");
    printf("checks=%d passed=%d failed=%d\n", checks, checks - fails, fails);
    if (fails == 0) {
        printf("RESULT: ALL TESTS PASSED\n");
    } else {
        printf("RESULT: SOME TESTS FAILED\n");
        for (int i = 0; i < nfail_notes; i++)
            printf("  FAIL: %s\n", fail_notes[i]);
    }
    goto_root();
    return fails ? 1 : 0;
}
