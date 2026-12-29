/*
 * Project 6 文件系统互测快速指南（指导书表 P6-6，Lecture 6 第 23–26 页）
 *
 * 1. 编译和启动
 *    只需将本文件加入被测系统的用户程序镜像，用对方的用户库编译为 test_ccore。
 *    本项目放在 test/test_project6/ 下。首次在宿主机用空构建目录创建独立测试盘：
 *      make DIR_BUILD=./build-ccore-test image
 *      make DIR_BUILD=./build-ccore-test run-smp-persist
 *    在 U-Boot 的 => 提示符输入 loadbootm。以下 exec 命令在被测 OS 的根目录运行。
 *    开始新一轮前确认没有 c6tests 和 c7check 目录，测试期间不要并行修改文件系统。
 *
 * 2. T1–T6 基础测试（只测 A-core 到这里结束，务必带编号）
 *      exec test_ccore 1     跨块与非对齐读写
 *      exec test_ccore 2     空间分配与回收
 *      exec test_ccore 3     异常与边界处理
 *      exec test_ccore 4     多级目录与相对路径
 *      exec test_ccore 5     硬链接与引用计数
 *      exec test_ccore 6     128 MiB 空洞文件与间接索引
 *    逐条执行，查看 [PASS] 或首条 [FAIL]。若 statfs 只能打印，请人工核对 T2、T5、
 *    T6 各自的 Before 和 After，已用块数和 inode 数都应恢复原值。
 *
 * 3. T7 缓存一致性与写策略切换（仅 C-core）
 *    会改写 /proc/sys/vm 并要求中断测试机。先备份测试盘，在盘外记下原配置。
 *    默认完整写入后调用 sys_vm_apply()。没有该接口时编译请定义 P6_VM_EXTERNAL_APPLY。请记下六位 ID。
 *      exec test_ccore       连续运行 T1–T6 后进入 T7
 *      exec test_ccore 7     只运行 T7
 *    看到 CUT NOW 立即停止测试用 QEMU 或给专用测试板断电。不要等满 8 秒，
 *    出现 [EXPIRED] 表示本轮失效。[PENDING] 表示尚未验证落盘。
 *    若配置靠轮询或手动重载，先逐项运行 T1–T6，再依次执行：
 *      exec test_ccore arm       记下编号，确认 write back 和 300 秒写回间隔已生效
 *      exec test_ccore switch    看到 Apply WT now 后使 write through 生效，立即中断
 *
 * 4. 用原盘冷启动并验证。不要 sync、正常关机、重打镜像或 mkfs。
 *    本项目在宿主机只运行 make DIR_BUILD=./build-ccore-test run-smp-persist，
 *    再输入 loadbootm。回到 OS 根目录，将 123456 换成本轮编号：
 *      exec test_ccore verify 123456
 *    [PASS] T7 readback 表示读回正确，程序已清理并恢复原配置。需要时再手动重载。
 *    只有确认策略实际切换并及时中断，才能据此判断即时落盘。始终直写、提前刷盘
 *    或手动模式下关闭文件触发的刷盘也可能使读回成功。勿在同一次启动中验证。
 *    若超时或放弃本轮，且 c7check/saved 有效，可在根目录执行以下命令清理并恢复：
 *      exec test_ccore restore
 *    需要保留现场时先不要 restore。若备份丢失，按盘外记录手动恢复配置。
 */
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>

#define CHECK(cond, msg)                                           \
    do {                                                           \
        if (!(cond)) {                                             \
            printf("[FAIL] %s (line %d)\n", (msg), __LINE__);      \
            return 1;                                              \
        }                                                          \
    } while (0)

/* Cross both common 4 KiB and 8 KiB block sizes. Keep large buffers off the stack. */
#define PAYLOAD 8705
static char wbuf[PAYLOAD];
static char rbuf[PAYLOAD];

typedef struct {
    uint32_t blocks;
    uint32_t inodes;
} usage_t;

enum phase { BEFORE, ALLOCATED, AFTER };

/* With full statfs dumps the two snapshots occupy the entire output area. */
static void show_details(const char *path)
{
#ifdef HAVE_SYS_STATFS_USAGE
    sys_ls(path, 1);
#else
    (void)path;
#endif
}

/* Leave the two print-only snapshots visible together on the 20-row test screen. */
static int snapshot(usage_t *usage, enum phase stage)
{
#ifdef HAVE_SYS_STATFS_USAGE
    (void)stage;
    return sys_statfs_usage(&usage->blocks, &usage->inodes);
#else
    (void)usage;
    if (stage != ALLOCATED) {
        sys_move_cursor(0, stage == BEFORE ? 0 : 9);
        printf("%s  ", stage == BEFORE ? "Before" : "After ");
        return sys_statfs();
    }
    return 0;
#endif
}

static int check_reclaim(const char *name, usage_t *before, usage_t *allocated)
{
    usage_t after;
    CHECK(snapshot(&after, AFTER) == 0, "statfs after");
#ifdef HAVE_SYS_STATFS_USAGE
    printf("%s blocks %u -> %u -> %u, inodes %u -> %u -> %u\n", name,
           before->blocks, allocated->blocks, after.blocks,
           before->inodes, allocated->inodes, after.inodes);
    CHECK(allocated->blocks > before->blocks && allocated->inodes > before->inodes,
          "allocation missing from statfs");
    CHECK(after.blocks == before->blocks && after.inodes == before->inodes,
          "resources not fully reclaimed");
#else
    (void)name;
    (void)before;
    (void)allocated;
#endif
    return 0;
}

static int test_cross_block_rw(void)
{
    CHECK(sys_touch("t1.bin") == 0, "touch t1.bin");
    int fd = sys_open("t1.bin", O_RDWR);
    CHECK(fd >= 0, "open t1.bin");
    for (int i = 0; i < PAYLOAD; i++) {
        wbuf[i] = (char)('A' + (i % 26));
    }
    /* Write across block boundary starting at unaligned offset 13 */
    CHECK(sys_lseek(fd, 13, SEEK_SET) == 13, "lseek 13");
    CHECK(sys_write(fd, wbuf, PAYLOAD) == PAYLOAD, "write payload");

    /* Read back the leading hole and the entire payload. */
    CHECK(sys_lseek(fd, 0, SEEK_SET) == 0, "lseek 0");
    char head[13];
    CHECK(sys_read(fd, head, 13) == 13, "read head 13");
    for (int i = 0; i < 13; i++) {
        CHECK(head[i] == 0, "leading hole must be zero");
    }

    memset(rbuf, 0, sizeof(rbuf));
    CHECK(sys_read(fd, rbuf, PAYLOAD) == PAYLOAD, "read payload");
    for (int i = 0; i < PAYLOAD; i++) {
        CHECK(rbuf[i] == wbuf[i], "cross-block data mismatch");
    }

    /* Overwrite across the 4096 boundary [4090, 4110) */
    const char *patch = "BOUNDARY_PATCH_12345";
    CHECK(sys_lseek(fd, 4090, SEEK_SET) == 4090, "lseek 4090");
    CHECK(sys_write(fd, patch, 20) == 20, "write boundary patch");

    CHECK(sys_lseek(fd, 13, SEEK_SET) == 13, "seek back to payload");
    CHECK(sys_read(fd, rbuf, PAYLOAD) == PAYLOAD, "reread patched payload");
    for (int i = 0; i < PAYLOAD; i++) {
        int j = 13 + i - 4090;
        char expected = (j >= 0 && j < 20) ? patch[j] : wbuf[i];
        CHECK(rbuf[i] == expected, "patch or neighboring data damaged");
    }

    sys_close(fd);
    CHECK(sys_rm("t1.bin") == 0, "rm t1.bin");
    printf("[PASS] T1\n");
    return 0;
}

static int test_alloc_reclaim(void)
{
    usage_t before, allocated;
    CHECK(snapshot(&before, BEFORE) == 0, "statfs before T2");
    for (int i = 0; i < 10; i++) {
        CHECK(sys_mkdir("tmp_dir") == 0, "mkdir tmp_dir");
        CHECK(sys_touch("tmp_dir/f.txt") == 0, "touch tmp_dir/f.txt");
        int fd = sys_open("tmp_dir/f.txt", O_RDWR);
        CHECK(fd >= 0, "open tmp_dir/f.txt");
        CHECK(sys_write(fd, "reclaim_test", 12) == 12, "write tmp_dir/f.txt");
        sys_close(fd);
        if (i == 0) {
            CHECK(snapshot(&allocated, ALLOCATED) == 0, "statfs during T2");
        }
        CHECK(sys_rm("tmp_dir/f.txt") == 0, "rm tmp_dir/f.txt");
        CHECK(sys_rmdir("tmp_dir") == 0, "rmdir tmp_dir");
    }
    CHECK(check_reclaim("T2", &before, &allocated) == 0, "T2 reclaim");
    printf("[PASS] T2\n");
    return 0;
}

static int test_error_boundaries(void)
{
    CHECK(sys_open("no_such_file.txt", O_RDONLY) < 0, "open nonexistent");
    CHECK(sys_rmdir("no_such_dir") < 0, "rmdir nonexistent");
    CHECK(sys_rm("no_such_file") < 0, "rm nonexistent");
    CHECK(sys_read(-1, rbuf, 10) < 0, "read negative fd");
    CHECK(sys_read(99, rbuf, 10) < 0, "read OOB fd");
    CHECK(sys_write(-1, "abc", 3) < 0, "write negative fd");
    CHECK(sys_mkdir("dupdir") == 0, "mkdir dupdir");
    CHECK(sys_mkdir("dupdir") < 0, "duplicate mkdir rejected");
    CHECK(sys_rmdir("dupdir") == 0, "rmdir dupdir");

    CHECK(sys_touch("dup.txt") == 0, "touch dup.txt");
    CHECK(sys_touch("dup.txt") < 0, "duplicate touch rejected");
    int fd = sys_open("dup.txt", O_RDONLY);
    CHECK(fd >= 0, "open dup.txt");
    sys_close(fd);
    CHECK(sys_read(fd, rbuf, 1) < 0, "read closed fd");
    CHECK(sys_write(fd, wbuf, 1) < 0, "write closed fd");
    CHECK(sys_rm("dup.txt") == 0, "rm dup.txt");
    printf("[PASS] T3\n");
    return 0;
}

static int test_multilevel_dirs(void)
{
    CHECK(sys_mkdir("a") == 0, "mkdir a");
    CHECK(sys_mkdir("a/b") == 0, "mkdir a/b");
    CHECK(sys_mkdir("a/b/c") == 0, "mkdir a/b/c");
    CHECK(sys_rmdir("a") < 0, "rmdir non-empty a rejected");
    CHECK(sys_rmdir("a/b") < 0, "rmdir non-empty a/b rejected");

    CHECK(sys_cd("a/./b/../b/c") == 0, "cd with . and ..");
    CHECK(sys_touch("leaf.txt") == 0, "touch in deep dir");
    CHECK(sys_cd("../../..") == 0, "cd back to starting directory");

    int fd = sys_open("a/b/c/leaf.txt", O_RDWR);
    CHECK(fd >= 0, "open a/b/c/leaf.txt");
    CHECK(sys_write(fd, "deep", 4) == 4, "write deep");
    sys_close(fd);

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
    usage_t before, allocated;
    CHECK(snapshot(&before, BEFORE) == 0, "statfs before T5");
    CHECK(sys_touch("orig.txt") == 0, "touch orig.txt");
    int fd = sys_open("orig.txt", O_RDWR);
    CHECK(fd >= 0, "open orig.txt");
    CHECK(sys_write(fd, "hardlink_ok", 11) == 11, "write orig.txt");
    sys_close(fd);

    CHECK(sys_ln("orig.txt", "link1.txt") == 0, "ln link1");
    CHECK(sys_ln("orig.txt", "link2.txt") == 0, "ln link2");
    CHECK(sys_ln("orig.txt", "link1.txt") < 0, "duplicate ln rejected");
    CHECK(snapshot(&allocated, ALLOCATED) == 0, "statfs during T5");
    show_details("orig.txt");

    /* Remove original; content must still be readable via link1 */
    CHECK(sys_rm("orig.txt") == 0, "rm orig.txt");
    CHECK(sys_open("orig.txt", O_RDONLY) < 0, "orig.txt gone");
    show_details("link1.txt");

    fd = sys_open("link1.txt", O_RDWR);
    CHECK(fd >= 0, "open link1.txt");
    char buf[16];
    memset(buf, 0, sizeof(buf));
    CHECK(sys_read(fd, buf, 11) == 11, "read link1.txt");
    CHECK(strcmp(buf, "hardlink_ok") == 0, "link1 content mismatch");
    /* A second copy could also pass the first read. Verify the two names alias. */
    CHECK(sys_lseek(fd, 0, SEEK_SET) == 0, "rewind link1");
    CHECK(sys_write(fd, "shared_link", 11) == 11, "update through link1");
    sys_close(fd);

    /* Remove remaining links -> inode and blocks must be reclaimed */
    CHECK(sys_rm("link1.txt") == 0, "rm link1.txt");
    show_details("link2.txt");
    fd = sys_open("link2.txt", O_RDONLY);
    CHECK(fd >= 0, "open last link");
    memset(buf, 0, sizeof(buf));
    CHECK(sys_read(fd, buf, 11) == 11 && !strcmp(buf, "shared_link"), "last link content");
    sys_close(fd);
    CHECK(sys_rm("link2.txt") == 0, "rm link2.txt");
    CHECK(sys_open("link2.txt", O_RDONLY) < 0, "last link gone");
    CHECK(check_reclaim("T5", &before, &allocated) == 0, "T5 reclaim");
    printf("[PASS] T5\n");
    return 0;
}

static int test_large_sparse_file(void)
{
    usage_t before, allocated;
    CHECK(snapshot(&before, BEFORE) == 0, "statfs before T6");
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
    CHECK(sys_write(fd, s0, 11) == 11, "write direct");

    CHECK(sys_lseek(fd, off_ind1, SEEK_SET) == off_ind1, "seek ind1");
    CHECK(sys_write(fd, s1, 16) == 16, "write ind1");

    CHECK(sys_lseek(fd, off_ind2, SEEK_SET) == off_ind2, "seek ind2 128MB");
    CHECK(sys_write(fd, s2, 17) == 17, "write ind2 128MB");
    CHECK(snapshot(&allocated, ALLOCATED) == 0, "statfs during T6");
    show_details("big.bin");

    /* Check the absolute offset as well as the data reached. */
    CHECK(sys_lseek(fd, 0, SEEK_END) == off_ind2 + 17, "seek end");
    CHECK(sys_lseek(fd, -17, SEEK_CUR) == off_ind2, "back to last extent");

    /* Read back all 3 regions + a hole in the middle */
    char buf[32];
    memset(buf, 0, sizeof(buf));
    CHECK(sys_read(fd, buf, 17) == 17, "read 128MB");
    CHECK(strcmp(buf, s2) == 0, "128MB content mismatch");

    CHECK(sys_read(fd, buf, 1) == 0, "EOF after last extent");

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

    sys_close(fd);
    CHECK(sys_rm("big.bin") == 0, "rm big.bin (free direct + ind1 + ind2)");
    CHECK(check_reclaim("T6", &before, &allocated) == 0, "T6 reclaim");
    printf("[PASS] T6\n");
    return 0;
}


/* T7. The VM file is the only policy interface. Work from the root directory. */
#define T7_DIR   "c7check"
#define SAVE     T7_DIR "/saved"
#define LIVE     T7_DIR "/file"
#define ALIAS    T7_DIR "/alias"
#define GONE     T7_DIR "/gone"
#define LAST     T7_DIR "/final"
#define LATE     T7_DIR "/late"
#define VM_MAX   192
#define WB_TEXT  "page_cache_policy = write back\nwrite_back_freq = 300\n"
#define WT_TEXT  "page_cache_policy = write through\nwrite_back_freq = 300\n"

static char *vm_path;
static char original[VM_MAX + 1];
static char run_id[7];  /* Six printable digits, also used to generate the payload. */

static int write_at(int fd, int off, const void *src, int n)
{
    if (sys_lseek(fd, off, SEEK_SET) != off) return -1;
    return sys_write(fd, src, n) == n ? 0 : -1;
}

/* Check both payload and EOF. The caller positions the reader at offset 0. */
static int matches_fd(int fd, const char *expected, int n)
{
    memset(rbuf, 0, sizeof(rbuf));
    int got = n ? sys_read(fd, rbuf, n) : 0;
    char extra;
    int ok = got == n && sys_read(fd, &extra, 1) == 0;
    for (int i = 0; ok && i < n; ++i)
        ok = rbuf[i] == expected[i];
    return ok;
}

static int matches(char *path, const char *expected, int n)
{
    int fd = sys_open(path, O_RDONLY);
    if (fd < 0) return 0;
    int ok = matches_fd(fd, expected, n);
    sys_close(fd);
    return ok;
}

static int missing(char *path)
{
    int fd = sys_open(path, O_RDONLY);
    if (fd < 0) return 1;
    sys_close(fd);
    return 0;
}

static int read_text(char *path, char *text, int limit)
{
    int fd = sys_open(path, O_RDONLY);
    if (fd < 0) return -1;
    int n = sys_read(fd, text, limit + 1);
    sys_close(fd);
    if (n <= 0 || n > limit) return -1;
    text[n] = '\0';
    return n;
}

/* Accept either key order, CRLF, spaces and blank lines. Refuse to overwrite
 * an unfamiliar config (extra keys, duplicates or a bad frequency). */
static int parse_vm(const char *text, int *wb, int *seconds)
{
    char line[VM_MAX + 1];
    const char *key = "write_back_freq=";
    int keylen = strlen(key);
    *wb = -1;
    *seconds = 0;
    while (*text) {
        int n = 0;
        while (*text && *text != '\n') {
            char c = *text++;
            if (c != ' ' && c != '\t' && c != '\r') line[n++] = c;
        }
        if (*text) ++text;
        line[n] = '\0';
        if (!n) continue;
        if (*wb < 0 && !strcmp(line, "page_cache_policy=writeback")) {
            *wb = 1;
        } else if (*wb < 0 && !strcmp(line, "page_cache_policy=writethrough")) {
            *wb = 0;
        } else if (!*seconds && !strncmp(line, key, keylen)) {
            for (int i = keylen; i < n; ++i) {
                int d = line[i] - '0';
                if (d < 0 || d > 9 || *seconds > (INT32_MAX - d) / 10) return -1;
                *seconds = *seconds * 10 + d;
            }
            if (!*seconds) return -1;
        } else {
            return -1;
        }
    }
    return *wb >= 0 && *seconds > 0 ? 0 : -1;
}

static int vm_is(const char *expected)
{
    int policy, freq, want_policy, want_freq;
    char text[VM_MAX + 1];
    return read_text(vm_path, text, VM_MAX) > 0 &&
           parse_vm(text, &policy, &freq) == 0 &&
           parse_vm(expected, &want_policy, &want_freq) == 0 &&
           policy == want_policy && freq == want_freq;
}

/* The course API has no O_TRUNC. Cover any longer old tail with blank lines. */
static int set_vm(const char *text)
{
    char buf[VM_MAX + 1];
    int old_len = read_text(vm_path, buf, VM_MAX);
    int len = strlen(text);
    if (old_len < 0 || len > VM_MAX) return -1;
    strcpy(buf, text);
    while (len < old_len) buf[len++] = '\n';
    buf[len] = '\0';
    int fd = sys_open(vm_path, O_WRONLY);
    if (fd < 0) return -1;
    int n = sys_write(fd, buf, len);
    sys_close(fd);
    if (n != len || !vm_is(text)) return -1;
#ifndef P6_VM_EXTERNAL_APPLY
    if (sys_vm_apply() != 0) return -1;
#endif
    return 0;
}

static int load_saved(void)
{
    char rec[VM_MAX + 11];
    int n = read_text(SAVE, rec, VM_MAX + 10);
    CHECK(n > 10 && !strncmp(rec, "T7 ", 3) && rec[9] == '\n',
          "missing or invalid T7 record on this disk");
    for (int i = 0; i < 6; ++i) {
        char c = rec[i + 3];
        CHECK(c >= '0' && c <= '9', "invalid T7 ID");
        run_id[i] = c;
    }
    run_id[6] = '\0';
    strcpy(original, rec + 10);
    int wb, freq;
    CHECK(parse_vm(original, &wb, &freq) == 0, "invalid saved vm");
    return 0;
}

static int arm(void)
{
    int wb, freq;
    CHECK(read_text(vm_path, original, VM_MAX) > 0 &&
          parse_vm(original, &wb, &freq) == 0, "unrecognized vm, unchanged");
    CHECK(missing(SAVE) && sys_mkdir(T7_DIR) == 0, "need fresh c7check; verify or restore an older run first");
    char rec[VM_MAX + 11] = "T7 ";
    unsigned id = (unsigned long)sys_get_tick() % 900000UL + 100000U;
    for (int i = 8; i >= 3; --i) {
        rec[i] = '0' + id % 10;
        id /= 10;
    }
    rec[9] = '\n';
    strcpy(rec + 10, original);
    CHECK(sys_touch(SAVE) == 0, "create T7 record");
    int fd = sys_open(SAVE, O_WRONLY);
    CHECK(fd >= 0, "open T7 record");
    int n = sys_write(fd, rec, strlen(rec));
    sys_close(fd);
    CHECK(n == strlen(rec) && matches(SAVE, rec, n), "save original vm");
    rec[9] = '\0';
    printf("[T7] ID %s, original %s/%ds, requesting WB/300s\n", rec + 3, wb ? "WB" : "WT", freq);
    CHECK(set_vm(WB_TEXT) == 0, "cannot configure WB/300s; check vm and restore");
    return 0;
}

/* T7 checks exact lengths, binary data and visibility through several names. */
enum { FIRST = 5000, GROWN = 8500 };

static void pattern(int begin, int end, int version)
{
    for (int i = begin; i < end; ++i)
        wbuf[i] = (char)(1 + (13 * i + run_id[i % 6] + 37 * version) % 251);
}

/* Rebuild the expected bytes solely from the externally recorded run ID. */
static void expected_data(int round)
{
    pattern(0, FIRST, 0);
    if (round >= 1) pattern(4063, 4160, 1);
    if (round >= 2) {
        pattern(4090, 4110, 2);
        pattern(FIRST, GROWN, 2);
    }
    if (round >= 3) {
        pattern(4087, 4112, 3);
        pattern(8187, 8212, 3);
        pattern(GROWN, PAYLOAD, 3);
    }
}

static int check_live_cache(void)
{
    CHECK(sys_touch(LIVE) == 0 && matches(LIVE, "", 0), "new file not empty");
    int fd = sys_open(LIVE, O_RDWR);
    CHECK(fd >= 0, "open writer");
    expected_data(0);
    CHECK(write_at(fd, 0, wbuf, FIRST) == 0, "initial write");
    sys_close(fd);
    CHECK(matches(LIVE, wbuf, FIRST), "warm original data and size");
    CHECK(sys_ln(LIVE, ALIAS) == 0 && matches(ALIAS, wbuf, FIRST), "warm hard link");

    expected_data(1);
    fd = sys_open(ALIAS, O_RDWR);
    CHECK(fd >= 0 && write_at(fd, 4063, wbuf + 4063, 97) == 0, "first patch");
    sys_close(fd);
    CHECK(matches(LIVE, wbuf, FIRST), "stale data after first patch");

    /* Check a previously opened reader before closing the writer. A close
     * that flushes or invalidates caches must not hide stale in-memory state. */
    int reader = sys_open(ALIAS, O_RDONLY);
    CHECK(reader >= 0, "open alias reader");
    expected_data(2);
    fd = sys_open(LIVE, O_RDWR);
    int written = fd >= 0 && write_at(fd, 4090, wbuf + 4090, 20) == 0 &&
                  write_at(fd, FIRST, wbuf + FIRST, GROWN - FIRST) == 0;
    int visible = written && matches_fd(reader, wbuf, GROWN);
    if (fd >= 0) sys_close(fd);
    sys_close(reader);
    CHECK(written, "overlapping patch or extension");
    CHECK(visible, "reader saw stale data or stale EOF before writer closed");
    CHECK(matches(ALIAS, wbuf, GROWN), "stale data or size through alias");

    CHECK(sys_rm(LIVE) == 0 && missing(LIVE), "deleted name still visible");
    CHECK(sys_touch(LIVE) == 0 && matches(LIVE, "", 0), "stale inode on recreation");
    fd = sys_open(LIVE, O_RDWR);
    CHECK(fd >= 0 && write_at(fd, 0, run_id, 6) == 0, "replacement file");
    sys_close(fd);
    CHECK(matches(LIVE, run_id, 6) && matches(ALIAS, wbuf, GROWN), "name reuse");
    CHECK(sys_ln(ALIAS, GONE) == 0 && matches(GONE, wbuf, GROWN), "warm victim");
    CHECK(missing(LAST), "unexpected final name");
    printf("[PASS] T7 live data and metadata consistency\n");
    return 0;
}

static int switch_policy(int manual)
{
    CHECK(load_saved() == 0, "run arm first");
    CHECK(vm_is(WB_TEXT), "expected write back / 300s");
    CHECK(check_live_cache() == 0, "T7 live checks");

    /* Last WB writes are different from every warm read. Hold this fd open
     * across the switch so close cannot flush the test file beforehand. */
    expected_data(3);
    int fd = sys_open(ALIAS, O_RDWR);
    CHECK(fd >= 0, "reopen original inode");
    int prepared = write_at(fd, 4087, wbuf + 4087, 25) == 0 &&
                   write_at(fd, 8187, wbuf + 8187, 25) == 0 &&
                   write_at(fd, GROWN, wbuf + GROWN, PAYLOAD - GROWN) == 0 &&
                   sys_rm(GONE) == 0 && sys_ln(ALIAS, LAST) == 0;
    if (!prepared || set_vm(WT_TEXT) != 0) {
        sys_close(fd);
        printf("[FAIL] T7 %s. Run exec test_ccore restore.\n",
               prepared ? "WT request failed" : "final WB changes failed");
        return 1;
    }
    /* No file probe, explicit sync or cleanup between the switch and CUT. */
    printf("[PENDING] T7 WB->WT. After cold boot: exec test_ccore verify %s\n", run_id);
    if (manual) {
        printf("Apply WT now if needed, then CUT immediately. Keep the same disk.\n");
    } else {
        printf("CUT NOW on test disk, before close. Do not sync or run mkfs.\n");
        sys_sleep(8);
        /* Reject an ordinary warm verify after this process returns. */
        int marked = sys_touch(LATE);
        sys_close(fd);
        CHECK(marked == 0, "window expired; discard this trial");
        printf("[EXPIRED] Run exec test_ccore restore, then repeat T7.\n");
        return 1;
    }
    sys_close(fd);
    return 0;
}

static int restore(void)
{
    /* Delete only known test names under a directory with a valid T7 record. */
    CHECK(load_saved() == 0, "no valid T7 backup");
    char *names[] = { LIVE, ALIAS, LAST, GONE, LATE };
    for (int i = 0; i < (int)(sizeof(names) / sizeof(names[0])); ++i) {
        if (!missing(names[i])) CHECK(sys_rm(names[i]) == 0, "cleanup file");
    }
    CHECK(set_vm(original) == 0, "vm restore failed, saved copy retained");
    CHECK(sys_rm(SAVE) == 0 && sys_rmdir(T7_DIR) == 0, "cleanup T7 directory");
    printf("Original vm settings restored. Reload if required.\n");
    return 0;
}

static int verify_cold(char *id)
{
    CHECK(load_saved() == 0, "T7 state missing after reboot");
    CHECK(!strcmp(id, run_id), "wrong T7 run ID");
    CHECK(missing(LATE), "late or same-boot verification; restore and repeat");
    expected_data(3);
    CHECK(matches(ALIAS, wbuf, PAYLOAD), "WB payload or inode size lost");
    CHECK(matches(LAST, wbuf, PAYLOAD), "last hard link not persisted");
    CHECK(matches(LIVE, run_id, 6), "replacement missing or wrong length");
    CHECK(missing(GONE), "deleted link resurrected");
    if (restore() != 0) return 1;
    printf("[PASS] T7 readback %s (requires immediate cold restart)\n", run_id);
    return 0;
}

/* Use a new directory so the error cases cannot delete somebody else's files. */
static int run_basic(int which)
{
    int (*const tests[])(void) = {
        test_cross_block_rw, test_alloc_reclaim, test_error_boundaries,
        test_multilevel_dirs, test_hard_links, test_large_sparse_file
    };
    CHECK(sys_mkdir("c6tests") == 0, "need fresh c6tests directory");
    CHECK(sys_cd("c6tests") == 0, "enter c6tests");
    for (int i = 0; i < 6; ++i) {
        if ((!which || which == i + 1) && tests[i]() != 0) return 1;
    }
    CHECK(sys_cd("..") == 0 && sys_rmdir("c6tests") == 0, "leave c6tests");
#ifndef HAVE_SYS_STATFS_USAGE
    if (!which) printf("Compare statfs manually in cases 2, 5 and 6.\n");
#endif
    return 0;
}

int main(int argc, char **argv)
{
    char *mode = argc > 1 ? argv[1] : "";
    int all = argc <= 1;
    int verify = argc == 3 && !strcmp(mode, "verify");
    int single = argc == 2 && mode[0] >= '1' && mode[0] <= '7' && !mode[1];
    if (!all && !verify && !single &&
        (argc != 2 || (strcmp(mode, "arm") && strcmp(mode, "switch") &&
                       strcmp(mode, "restore")))) {
        printf("exec test_ccore [1-7|arm|switch|verify ID|restore]\n");
        return 1;
    }
    if (all || (single && mode[0] != '7')) {
        if (run_basic(all ? 0 : mode[0] - '0') != 0) return 1;
        if (!all) return 0;
#ifndef HAVE_SYS_STATFS_USAGE
        sys_clear();
        sys_move_cursor(0, 0);
#endif
        printf("T1-T6 completed. Starting T7.\n");
    }

    vm_path = missing("/proc/sys/vm") ? "proc/sys/vm" : "/proc/sys/vm";
    CHECK(!missing(vm_path), "T7 needs /proc/sys/vm; run from root on C-core");
    if (verify) return verify_cold(argv[2]);
    if (!strcmp(mode, "restore")) return restore();
    if (!strcmp(mode, "switch")) return switch_policy(1);
    if (arm() != 0) return 1;
    if (!strcmp(mode, "arm")) {
        printf("Apply WB/300s, then exec test_ccore switch\n");
        return 0;
    }
    return switch_policy(0);
}
