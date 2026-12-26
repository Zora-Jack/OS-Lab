#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define CHECK(cond, msg)                                           \
    do {                                                           \
        if (!(cond)) {                                             \
            printf("[FAIL] %s (line %d)\n", (msg), __LINE__);      \
            return 1;                                              \
        }                                                          \
    } while (0)

static char wbuf[5000];
static char rbuf[5000];

static int test_cross_block_rw(void)
{
    printf("[T1] Cross-block & unaligned RW...\n");
    CHECK(sys_touch("t1.bin") == 0, "touch t1.bin");
    int fd = sys_open("t1.bin", O_RDWR);
    CHECK(fd >= 0, "open t1.bin");

    for (int i = 0; i < 5000; i++) {
        wbuf[i] = (char)('A' + (i % 26));
    }
    /* Write across block boundary starting at unaligned offset 13 */
    CHECK(sys_lseek(fd, 13, SEEK_SET) == 13, "lseek 13");
    CHECK(sys_write(fd, wbuf, 5000) == 5000, "write 5000 bytes");

    /* Read back hole [0, 13) and data [13, 5013) */
    CHECK(sys_lseek(fd, 0, SEEK_SET) == 0, "lseek 0");
    char head[13];
    CHECK(sys_read(fd, head, 13) == 13, "read head 13");
    for (int i = 0; i < 13; i++) {
        CHECK(head[i] == 0, "leading hole must be zero");
    }

    memset(rbuf, 0, sizeof(rbuf));
    CHECK(sys_read(fd, rbuf, 5000) == 5000, "read 5000 bytes");
    for (int i = 0; i < 5000; i++) {
        CHECK(rbuf[i] == wbuf[i], "cross-block data mismatch");
    }

    /* Overwrite across the 4096 boundary [4090, 4110) */
    const char *patch = "BOUNDARY_PATCH_12345";
    CHECK(sys_lseek(fd, 4090, SEEK_SET) == 4090, "lseek 4090");
    CHECK(sys_write(fd, (char *)patch, 20) == 20, "write boundary patch");

    char check_buf[20];
    CHECK(sys_lseek(fd, 4090, SEEK_SET) == 4090, "lseek 4090 read");
    CHECK(sys_read(fd, check_buf, 20) == 20, "read boundary patch");
    CHECK(strncmp(check_buf, patch, 20) == 0, "boundary patch mismatch");

    CHECK(sys_close(fd) == 0, "close t1.bin");
    CHECK(sys_rm("t1.bin") == 0, "rm t1.bin");
    printf("[PASS] T1\n");
    return 0;
}

static int test_alloc_reclaim(void)
{
    printf("[T2] Repeated create/delete reclamation...\n");
    for (int i = 0; i < 10; i++) {
        CHECK(sys_mkdir("tmp_dir") == 0, "mkdir tmp_dir");
        CHECK(sys_touch("tmp_dir/f.txt") == 0, "touch tmp_dir/f.txt");
        int fd = sys_open("tmp_dir/f.txt", O_RDWR);
        CHECK(fd >= 0, "open tmp_dir/f.txt");
        CHECK(sys_write(fd, "reclaim_test", 12) == 12, "write tmp_dir/f.txt");
        CHECK(sys_close(fd) == 0, "close tmp_dir/f.txt");
        CHECK(sys_rm("tmp_dir/f.txt") == 0, "rm tmp_dir/f.txt");
        CHECK(sys_rmdir("tmp_dir") == 0, "rmdir tmp_dir");
    }
    printf("[PASS] T2\n");
    return 0;
}

static int test_error_boundaries(void)
{
    printf("[T3] Error & boundary handling...\n");
    CHECK(sys_open("no_such_file.txt", O_RDONLY) < 0, "open nonexistent");
    CHECK(sys_rmdir("no_such_dir") < 0, "rmdir nonexistent");
    CHECK(sys_rm("no_such_file") < 0, "rm nonexistent");
    CHECK(sys_read(-1, rbuf, 10) < 0, "read negative fd");
    CHECK(sys_read(99, rbuf, 10) < 0, "read OOB fd");
    CHECK(sys_write(10, "abc", 3) < 0, "write unopened fd");
    CHECK(sys_lseek(10, 0, SEEK_SET) < 0, "lseek unopened fd");
    CHECK(sys_close(10) < 0, "close unopened fd");

    CHECK(sys_touch("dup.txt") == 0, "touch dup.txt");
    CHECK(sys_touch("dup.txt") < 0, "duplicate touch rejected");
    CHECK(sys_mkdir("dup.txt") < 0, "mkdir colliding with file rejected");
    CHECK(sys_rmdir("dup.txt") < 0, "rmdir on file rejected");

    int fd = sys_open("dup.txt", O_RDONLY);
    CHECK(fd >= 0, "open dup.txt RDONLY");
    CHECK(sys_write(fd, "x", 1) < 0, "write on RDONLY rejected");
    CHECK(sys_lseek(fd, -1, SEEK_SET) < 0, "negative lseek rejected");
    CHECK(sys_close(fd) == 0, "close dup.txt");
    CHECK(sys_rm("dup.txt") == 0, "rm dup.txt");
    printf("[PASS] T3\n");
    return 0;
}

static int test_multilevel_dirs(void)
{
    printf("[T4] Multi-level dirs & relative paths...\n");
    CHECK(sys_mkdir("a") == 0, "mkdir a");
    CHECK(sys_mkdir("a/b") == 0, "mkdir a/b");
    CHECK(sys_mkdir("a/b/c") == 0, "mkdir a/b/c");
    CHECK(sys_rmdir("a") < 0, "rmdir non-empty a rejected");
    CHECK(sys_rmdir("a/b") < 0, "rmdir non-empty a/b rejected");

    CHECK(sys_cd("a/./b/../b/c") == 0, "cd with . and ..");
    CHECK(sys_touch("leaf.txt") == 0, "touch in deep dir");
    CHECK(sys_cd("../../..") == 0, "cd back to root");

    int fd = sys_open("/a/b/c/leaf.txt", O_RDWR);
    CHECK(fd >= 0, "open /a/b/c/leaf.txt");
    CHECK(sys_write(fd, "deep", 4) == 4, "write deep");
    CHECK(sys_close(fd) == 0, "close deep");

    CHECK(sys_rmdir("a/b/c") < 0, "rmdir dir with file rejected");
    CHECK(sys_rm("a/b/c/leaf.txt") == 0, "rm leaf.txt");
    CHECK(sys_rmdir("a/b/c") == 0, "rmdir a/b/c");
    CHECK(sys_rmdir("a/b") == 0, "rmdir a/b");
    CHECK(sys_rmdir("a") == 0, "rmdir a");
    printf("[PASS] T4\n");
    return 0;
}

static int test_hard_links(void)
{
    printf("[T5] Hard links & refcount...\n");
    CHECK(sys_touch("orig.txt") == 0, "touch orig.txt");
    int fd = sys_open("orig.txt", O_RDWR);
    CHECK(fd >= 0, "open orig.txt");
    CHECK(sys_write(fd, "hardlink_ok", 11) == 11, "write orig.txt");
    CHECK(sys_close(fd) == 0, "close orig.txt");

    CHECK(sys_ln("orig.txt", "link1.txt") == 0, "ln link1");
    CHECK(sys_ln("orig.txt", "link2.txt") == 0, "ln link2");
    CHECK(sys_ln("orig.txt", "link1.txt") < 0, "duplicate ln rejected");

    /* Remove original; content must still be readable via link1 */
    CHECK(sys_rm("orig.txt") == 0, "rm orig.txt");
    CHECK(sys_open("orig.txt", O_RDONLY) < 0, "orig.txt gone");

    fd = sys_open("link1.txt", O_RDONLY);
    CHECK(fd >= 0, "open link1.txt");
    char buf[16];
    memset(buf, 0, sizeof(buf));
    CHECK(sys_read(fd, buf, 11) == 11, "read link1.txt");
    CHECK(strcmp(buf, "hardlink_ok") == 0, "link1 content mismatch");
    CHECK(sys_close(fd) == 0, "close link1.txt");

    /* Remove remaining links -> inode and blocks must be reclaimed */
    CHECK(sys_rm("link1.txt") == 0, "rm link1.txt");
    CHECK(sys_rm("link2.txt") == 0, "rm link2.txt");
    printf("[PASS] T5\n");
    return 0;
}

static int test_large_sparse_file(void)
{
    printf("[T6] 128MB sparse file & indirect blocks...\n");
    const int off_direct = 0;
    const int off_ind1   = 64 * 1024;          /* 64 KiB -> indirect1 */
    const int off_ind2   = 128 * 1024 * 1024;  /* 128 MiB -> indirect2 */

    CHECK(sys_touch("big.bin") == 0, "touch big.bin");
    int fd = sys_open("big.bin", O_RDWR);
    CHECK(fd >= 0, "open big.bin");

    const char *s0 = "DIRECT_0_OK";
    const char *s1 = "INDIRECT1_64K_OK";
    const char *s2 = "INDIRECT2_128M_OK";

    CHECK(sys_lseek(fd, off_direct, SEEK_SET) == off_direct, "seek direct");
    CHECK(sys_write(fd, (char *)s0, 11) == 11, "write direct");

    CHECK(sys_lseek(fd, off_ind1, SEEK_SET) == off_ind1, "seek ind1");
    CHECK(sys_write(fd, (char *)s1, 16) == 16, "write ind1");

    CHECK(sys_lseek(fd, off_ind2, SEEK_SET) == off_ind2, "seek ind2 128MB");
    CHECK(sys_write(fd, (char *)s2, 17) == 17, "write ind2 128MB");

    /* Verify SEEK_END and SEEK_CUR */
    CHECK(sys_lseek(fd, 0, SEEK_END) == off_ind2 + 17, "SEEK_END == 128MB+17");
    CHECK(sys_lseek(fd, -17, SEEK_CUR) == off_ind2, "SEEK_CUR -17 == 128MB");

    /* Read back all 3 regions + a hole in the middle */
    char buf[32];
    memset(buf, 0, sizeof(buf));
    CHECK(sys_read(fd, buf, 17) == 17, "read 128MB");
    CHECK(strcmp(buf, s2) == 0, "128MB content mismatch");

    CHECK(sys_lseek(fd, off_ind1, SEEK_SET) == off_ind1, "seek ind1 verify");
    memset(buf, 0, sizeof(buf));
    CHECK(sys_read(fd, buf, 16) == 16, "read ind1");
    CHECK(strcmp(buf, s1) == 0, "ind1 content mismatch");

    CHECK(sys_lseek(fd, off_direct, SEEK_SET) == off_direct, "seek direct verify");
    memset(buf, 0, sizeof(buf));
    CHECK(sys_read(fd, buf, 11) == 11, "read direct");
    CHECK(strcmp(buf, s0) == 0, "direct content mismatch");

    /* Check hole at 64 MiB reads as zero */
    CHECK(sys_lseek(fd, 64 * 1024 * 1024, SEEK_SET) == 64 * 1024 * 1024, "seek 64MB hole");
    memset(buf, 0x5A, sizeof(buf));
    CHECK(sys_read(fd, buf, 32) == 32, "read 64MB hole");
    for (int i = 0; i < 32; i++) {
        CHECK(buf[i] == 0, "64MB hole must be zero");
    }

    CHECK(sys_close(fd) == 0, "close big.bin");
    CHECK(sys_rm("big.bin") == 0, "rm big.bin (free direct + ind1 + ind2)");
    printf("[PASS] T6\n");
    return 0;
}

int main(void)
{
    printf("=== Project 6 A-core Test Suite (T1-T6) ===\n");
    if (test_cross_block_rw() != 0) return 1;
    if (test_alloc_reclaim() != 0) return 1;
    if (test_error_boundaries() != 0) return 1;
    if (test_multilevel_dirs() != 0) return 1;
    if (test_hard_links() != 0) return 1;
    if (test_large_sparse_file() != 0) return 1;
    printf("=== ALL A-CORE TESTS (T1-T6) PASSED! ===\n");
    return 0;
}
