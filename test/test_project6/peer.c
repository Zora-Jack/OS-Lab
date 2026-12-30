/*
 * Project 6 C-Core 互测，表 P6-6。只依赖用户库，禁止在已有 p6peer 目录上覆盖测试。
 * exec peer         一次跑七项，正常结束后恢复配置并清理。
 * exec peer arm     跑七项，切换直写后停下。不要 sync，按 SRST 后重新启动。
 * exec peer verify  回到相同的起始目录，检查上轮落盘内容，再恢复配置并清理。
 *
 * 无 P6_FS_USAGE 的系统用 statfs 人工核对用量，用 arm + verify 判断落盘。
 * 按统一接口核对状态、实际字节数与定位后的绝对偏移，允许 fd 为 0。
 */
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#if defined(P6_FS_USAGE) && !defined(PEER_PORTABLE)
#define LOCAL_CHECKS
#endif

/* 课程允许配置写入即生效，这类用户库可能不提供显式重载入口。 */
extern int sys_vm_apply(void) __attribute__((weak));

#define WORK "p6peer"
#define VM "/proc/sys/vm"
#define BIG (128 * 1024 * 1024)
#define LEN 8209
#define CHECK(x) do { if (!(x)) return __LINE__; } while (0)

static char io[LEN + 4];
static char saved[128];
static int changed_vm;
static int part;
static int at;

#ifdef LOCAL_CHECKS
static unsigned baseline[2], outside[2];

static int same_usage(unsigned *base)
{
    unsigned used[2];
    if (sys_fs_usage(used) < 0)
        return 0;
    if (base[0] == used[0] && base[1] == used[1])
        return 1;
    printf("usage before %u/%u after %u/%u\n", base[0], base[1], used[0], used[1]);
    return 0;
}
#endif

/* 普通文件允许短传输。到 EOF 停读，写入无进展或返回量越界立即失败。 */
static int read_until_eof(int fd, char *dst, int cap)
{
    int done = 0;
    while (done < cap) {
        int n = sys_read(fd, dst + done, cap - done);
        if (n < 0 || n > cap - done)
            return -1;
        if (!n)
            break;
        done += n;
    }
    return done;
}

static int write_all(int fd, const char *src, int len)
{
    int done = 0;
    while (done < len) {
        int n = sys_write(fd, src + done, len - done);
        if (n <= 0 || n > len - done)
            return -1;
        done += n;
    }
    return done;
}

static int put(char *name, char *bytes, int n)
{
    int fd = sys_open(name, O_RDWR);
    if (fd < 0)
        return 0;
    int done = write_all(fd, bytes, n);
    sys_close(fd);
    return done == n;
}

static int get(char *name, char *bytes, int cap)
{
    int fd = sys_open(name, O_RDONLY);
    if (fd < 0)
        return -1;
    int n = read_until_eof(fd, bytes, cap);
    sys_close(fd);
    return n;
}

static int exact(char *name, char *text)
{
    int n = strlen(text);
    return get(name, io, n + 1) == n && !strncmp(io, text, n);
}

static int absent(char *name)
{
    int fd = sys_open(name, O_RDONLY);
    if (fd < 0)
        return fd == -1;
    sys_close(fd);
    return 0;
}

/* 1. 数据含 NUL，且相邻扇区图样不同。覆盖边界后检查整个文件与读缓冲哨兵。 */
static unsigned char pattern(int i)
{
    return (unsigned char)(37 * i + 13 * (i >> 8));
}

static int io_edges(void)
{
    CHECK(sys_touch("bytes") == 0);
    int fd = sys_open("bytes", O_RDWR);
    CHECK(fd >= 0 && sys_read(fd, io, 1) == 0);
    for (int i = 0; i < LEN; ++i)
        io[i + 1] = pattern(i);
    CHECK(write_all(fd, io + 1, LEN) == LEN);
    /* 从扇区末字节写过两个 4 KiB 边界，再从非对齐地址读回。 */
    CHECK(sys_lseek(fd, 511, SEEK_SET) == 511);
    CHECK(write_all(fd, io + 1, LEN - 511) == LEN - 511);
    CHECK(sys_lseek(fd, 511, SEEK_SET) == 511);
    memset(io, 0x5a, sizeof(io));
    CHECK(read_until_eof(fd, io + 3, LEN - 511) == LEN - 511);
    for (at = 0; at < LEN - 511; ++at)
        CHECK((unsigned char)io[at + 3] == pattern(at));
    CHECK(io[2] == 0x5a && io[LEN - 511 + 3] == 0x5a);
    int offsets[] = { 509, 4093, 8189 };
    for (int i = 0; i < 3; ++i) {
        CHECK(sys_lseek(fd, offsets[i], SEEK_SET) == offsets[i]);
        CHECK(write_all(fd, "1234567", 7) == 7);
    }
    sys_close(fd);
    fd = sys_open("bytes", O_RDONLY);
    CHECK(fd >= 0);
    memset(io, 0x5a, sizeof(io));
    CHECK(read_until_eof(fd, io + 1, LEN + 2) == LEN);
    CHECK(io[0] == 0x5a && io[LEN + 1] == 0x5a && io[LEN + 2] == 0x5a);
    for (int i = 0; i < LEN; ++i) {
        unsigned char expected = pattern(i < 511 ? i : i - 511);
        for (int j = 0; j < 3; ++j)
            if (i >= offsets[j] && i < offsets[j] + 7)
                expected = '1' + i - offsets[j];
        at = i;
        CHECK((unsigned char)io[i + 1] == expected);
    }
    CHECK(sys_read(fd, io, 1) == 0);
    CHECK(sys_lseek(fd, -2, SEEK_END) == LEN - 2 && read_until_eof(fd, io, 7) == 2);
    CHECK((unsigned char)io[0] == pattern(LEN - 2 - 511));
    sys_close(fd);
    CHECK(sys_rm("bytes") == 0);
    return 0;
}

/* 2. 重用同一组名字，删除中间项和末项后重新分配。 */
static int recycle(void)
{
    char name[] = "f0";
    for (at = 0; at < 8; ++at) {
        CHECK(sys_mkdir("round") == 0 && sys_cd("round") == 0);
#ifdef LOCAL_CHECKS
        unsigned live[2];
#endif
        for (int i = 0; i < 8; ++i) {
            name[1] = '0' + i;
            CHECK(sys_touch(name) == 0 && get(name, io, 1) == 0);
            memset(io, i + at, 513);
            CHECK(put(name, io, 513));
        }
#ifdef LOCAL_CHECKS
        CHECK(sys_fs_usage(live) == 0);
        CHECK(live[0] > baseline[0] && live[1] > baseline[1]);
#endif
        for (int i = 0; i < 8; ++i) {
            int id = (i * 3) % 8;
            name[1] = '0' + id;
            memset(io, 0x55, 514);
            CHECK(get(name, io, 514) == 513);
            CHECK(io[0] == id + at && io[512] == id + at);
            CHECK(sys_rm(name) == 0 && absent(name));
        }
        CHECK(sys_cd("..") == 0 && sys_rmdir("round") == 0);
#ifdef LOCAL_CHECKS
        CHECK(same_usage(baseline));
#endif
    }
    return 0;
}

/* 3. 失败后再做一次有效读写，防止只看错误码漏掉副作用。 */
static int errors(void)
{
    CHECK(absent("missing") && sys_rmdir("missing") == -1 && sys_rm("missing") == -1);
    CHECK(sys_touch("same") == 0 && put("same", "keep", 4));
    CHECK(sys_touch("same") == -1 && sys_mkdir("same") == -1);
    CHECK(exact("same", "keep"));
    CHECK(sys_mkdir("dir") == 0 && sys_mkdir("dir") == -1 && sys_touch("dir") == -1);
    CHECK(sys_rmdir("same") == -1 && sys_rm("dir") == -1);
    CHECK(sys_read(-1, io, 1) == -1 && sys_write(-1, io, 1) == -1);
    CHECK(sys_read(999, io, 1) == -1 && sys_write(999, io, 1) == -1);
    CHECK(sys_lseek(-1, 0, SEEK_SET) == -1);
    int fd = sys_open("same", O_RDONLY);
    CHECK(fd >= 0 && sys_write(fd, "!", 1) == -1);
    /* 两次打开同一文件，各自定位。失败的 seek 不应改变读写位置。 */
    int other = sys_open("same", O_RDWR);
    CHECK(other >= 0 && other != fd);
    CHECK(sys_lseek(fd, 3, SEEK_SET) == 3);
    CHECK(sys_lseek(other, 1, SEEK_SET) == 1);
    CHECK(sys_lseek(fd, -1, SEEK_SET) == -1 && sys_lseek(fd, -5, SEEK_END) == -1);
    CHECK(sys_lseek(fd, 0, 9) == -1 && sys_read(fd, io, 0) == 0);
    CHECK(sys_lseek(fd, -4, SEEK_CUR) == -1);
    CHECK(sys_read(fd, io, 1) == 1 && io[0] == 'p');
    CHECK(sys_lseek(other, -2, SEEK_CUR) == -1);
    CHECK(sys_write(other, "X", 1) == 1);
    CHECK(sys_read(fd, io, 1) == 0);
    sys_close(other);
    sys_close(fd);
    CHECK(sys_read(fd, io, 1) == -1 && sys_write(fd, io, 1) == -1);
    fd = sys_open("same", O_WRONLY);
    CHECK(fd >= 0 && sys_read(fd, io, 1) == -1 && sys_write(fd, io, 0) == 0);
    sys_close(fd);
    CHECK(exact("same", "kXep") && put("same", "safe", 4) && exact("same", "safe"));
    CHECK(sys_rm("same") == 0 && sys_rmdir("dir") == 0);
    return 0;
}

/* 4. 同名的父子目录文件应互相独立。失败的 cd 不得改变当前目录。 */
static int paths(void)
{
    CHECK(sys_mkdir("a") == 0 && sys_cd("a") == 0);
    CHECK(sys_touch("id") == 0 && put("id", "top", 3));
    CHECK(sys_mkdir("b") == 0 && sys_cd("./b") == 0);
    CHECK(sys_touch("id") == 0 && put("id", "mid", 3));
    CHECK(sys_mkdir("c") == 0 && sys_cd("c") == 0);
    CHECK(sys_cd("../..") == 0 && exact("id", "top"));
    CHECK(sys_cd("b/./c/..") == 0 && exact("id", "mid"));
    CHECK(sys_cd("none/..") == -1 && exact("id", "mid"));
    CHECK(sys_cd("id") == -1 && exact("id", "mid"));
    CHECK(sys_cd("..") == 0 && sys_rmdir("b") == -1);
    CHECK(sys_cd("b") == 0 && sys_rmdir("c") == 0);
    CHECK(sys_cd("..") == 0 && sys_rmdir("b") == -1);
    CHECK(sys_cd("b") == 0 && exact("id", "mid") && sys_rm("id") == 0);
    CHECK(sys_cd("..") == 0 && sys_rmdir("b") == 0 && sys_rm("id") == 0);
    CHECK(sys_cd("..") == 0 && sys_rmdir("a") == 0);
    return 0;
}

/* 5. 删除原名后通过一个链接写，另一个链接必须看到修改。 */
static int links(void)
{
    CHECK(sys_touch("src") == 0 && put("src", "abcdef", 6));
    CHECK(sys_ln("src", "one") == 0 && sys_ln("one", "two") == 0);
    CHECK(sys_ln("src", "one") == -1 && sys_ln("absent", "bad") == -1);
    CHECK(sys_rm("src") == 0 && absent("src") && exact("one", "abcdef"));
    int fd = sys_open("one", O_RDWR);
    CHECK(fd >= 0 && sys_lseek(fd, 2, SEEK_SET) == 2);
    CHECK(write_all(fd, "XY", 2) == 2);
    sys_close(fd);
    CHECK(exact("two", "abXYef") && sys_rm("one") == 0);
    CHECK(absent("one") && exact("two", "abXYef"));
    CHECK(sys_rm("two") == 0 && absent("two"));
    return 0;
}


/* 6. 取几种常见直接索引边界，并在 128 MiB 前后写不同标记。
 * 不假定别人的 inode 布局与本机相同。 */
static int sparse(void)
{
    static const int pos[] = {
        0, 4096 - 2, 10 * 4096 - 2, 12 * 4096 - 2, 120 * 4096 - 2,
        (120 + 1024) * 4096 - 2, BIG - 2, BIG + 4099
    };
    int count = sizeof(pos) / sizeof(pos[0]);
    CHECK(sys_touch("big") == 0);
    int fd = sys_open("big", O_RDWR);
    CHECK(fd >= 0);
    for (at = 0; at < count; ++at) {
        CHECK(sys_lseek(fd, pos[at], SEEK_SET) == pos[at]);
        char mark[] = { 'A' + at, 0, 'Z' - at, '0' + at };
        CHECK(write_all(fd, mark, 4) == 4);
    }
    sys_close(fd);
    fd = sys_open("big", O_RDONLY);
    CHECK(fd >= 0);
    for (at = count - 1; at >= 0; --at) {
        CHECK(sys_lseek(fd, pos[at], SEEK_SET) == pos[at]);
        CHECK(read_until_eof(fd, io, 4) == 4);
        CHECK(io[0] == 'A' + at && io[1] == 0 && io[2] == 'Z' - at && io[3] == '0' + at);
    }
    /* 同一数据块内未写部分、整块空洞和最后一个索引区域。 */
    int holes[] = { 4, 2 * 4096 + 9, BIG / 2 + 7, BIG + 2 };
    for (at = 0; at < 4; ++at) {
        memset(io, 1, 1025);
        CHECK(sys_lseek(fd, holes[at], SEEK_SET) == holes[at]);
        CHECK(read_until_eof(fd, io, 1025) == 1025);
        for (int i = 0; i < 1025; ++i)
            CHECK(!io[i]);
    }
    CHECK(sys_lseek(fd, BIG - 3, SEEK_SET) == BIG - 3);
    CHECK(sys_lseek(fd, 3, SEEK_CUR) == BIG && read_until_eof(fd, io, 2) == 2);
    CHECK(io[0] == 'Z' - (count - 2) && io[1] == '0' + (count - 2));
    CHECK(sys_lseek(fd, -1, SEEK_END) == pos[count - 1] + 3 && read_until_eof(fd, io, 4) == 1);
    CHECK(io[0] == '0' + count - 1 && sys_read(fd, io, 1) == 0);
    sys_close(fd);
    CHECK(sys_rm("big") == 0 && absent("big"));
    /* 重用刚释放的名字和块，原内容不得出现在新文件的空洞里。 */
    CHECK(sys_touch("big") == 0 && get("big", io, 1) == 0);
    fd = sys_open("big", O_RDWR);
    CHECK(fd >= 0 && sys_lseek(fd, 513, SEEK_SET) == 513);
    CHECK(sys_write(fd, "X", 1) == 1 && sys_lseek(fd, 0, SEEK_SET) == 0);
    CHECK(read_until_eof(fd, io, 515) == 514 && io[513] == 'X');
    for (int i = 0; i < 513; ++i)
        CHECK(!io[i]);
    sys_close(fd);
    CHECK(sys_rm("big") == 0);
    return 0;
}

/* 7. 先保存配置，测试期间只写两个规定的键。verify 必须在原目录重启后运行。 */
#define MARK "p6-ccore-v1"
#define BACK "page_cache_policy = write back\nwrite_back_freq = 300\n"
#define THROUGH "page_cache_policy = write through\nwrite_back_freq = 300\n"

static int load_settings(char *name)
{
    int n = get(name, saved, sizeof(saved));
    if (n <= 0 || n >= (int)sizeof(saved))
        return 0;
    saved[n] = '\0';
    return !strncmp(saved, "page_cache_policy", 17) && (int)strlen(saved) == n;
}

static int set_vm(char *config)
{
    int fd = sys_open(VM, O_WRONLY);
    if (fd < 0)
        return 0;
    int length = strlen(config);
    int n = sys_write(fd, config, length);
    sys_close(fd);
    return n == length && (!sys_vm_apply || sys_vm_apply() == 0);
}

static int cache_case(void)
{
    CHECK(load_settings(VM));
    CHECK(sys_touch("owner") == 0 && put("owner", MARK, strlen(MARK)));
    CHECK(sys_touch("vmorig") == 0 && put("vmorig", saved, strlen(saved)));
    changed_vm = 1;
    CHECK(set_vm(BACK));
#ifdef LOCAL_CHECKS
    CHECK(exact(VM, BACK));
    int before = sys_cache(CACHE_WRITES);
#endif
    CHECK(sys_touch("old") == 0 && put("old", "first", 5));
    CHECK(sys_ln("old", "live") == 0 && exact("live", "first"));
    CHECK(put("live", "second", 6) && exact("old", "second"));
    CHECK(sys_rm("old") == 0 && absent("old"));
    CHECK(sys_touch("old") == 0 && get("old", io, 1) == 0);
    CHECK(put("old", "new", 3) && exact("live", "second"));
    CHECK(put("live", "third!", 6) && exact("live", "third!"));
    CHECK(sys_touch("gone") == 0 && sys_rm("gone") == 0 && absent("gone"));
#ifdef LOCAL_CHECKS
    int dirty = sys_cache(CACHE_DIRTY);
    CHECK(dirty > 0 && sys_cache(CACHE_WRITES) == before);
#endif
    CHECK(set_vm(THROUGH));
#ifdef LOCAL_CHECKS
    /* 必须先取证，不能先 drop 或 sync，否则会掩盖切换没有刷盘的错误。 */
    int after = sys_cache(CACHE_WRITES);
    CHECK(sys_cache(CACHE_DIRTY) == 0 && after >= before + dirty);
    printf("PEER 7 dirty %d -> 0, SD writes +%d\n", dirty, after - before);
#endif
    return 0;
}

static int check_saved(void)
{
#ifdef LOCAL_CHECKS
    CHECK(exact(VM, THROUGH));
#endif
    CHECK(exact("owner", MARK) && exact("live", "third!"));
    CHECK(exact("old", "new") && absent("gone"));
    CHECK(sys_rm("old") == 0 && sys_rm("live") == 0);
    CHECK(set_vm(saved) && exact(VM, saved));
    changed_vm = 0;
    CHECK(sys_rm("vmorig") == 0 && sys_rm("owner") == 0);
    return 0;
}

static int run_peer(int arm, int verify)
{
    if (verify) {
        part = 7;
        CHECK(sys_cd(WORK) == 0);
        CHECK(exact("owner", MARK) && load_settings("vmorig"));
        changed_vm = 1;
    } else {
        int (*tests[])(void) = { io_edges, recycle, errors, paths, links, sparse };
        printf("PEER begin: statfs\n");
        CHECK(sys_statfs() == 0);
#ifdef LOCAL_CHECKS
        CHECK(sys_fs_usage(outside) == 0);
#endif
        /* 即使 mkdir 对已有目录返回成功，也不能复用他人的目录。 */
        if (sys_cd(WORK) == 0) {
            sys_cd("..");
            return __LINE__;
        }
        CHECK(sys_mkdir(WORK) == 0 && sys_cd(WORK) == 0);
#ifdef LOCAL_CHECKS
        CHECK(sys_fs_usage(baseline) == 0);
#else
        printf("PEER work baseline\n");
        CHECK(sys_statfs() == 0);
#endif
        for (part = 1; part <= 6; ++part) {
            at = 0;
            int line = tests[part - 1]();
            if (line)
                return line;
#ifdef LOCAL_CHECKS
            CHECK(same_usage(baseline));
#else
            if (part == 2 || part == 5 || part == 6) {
                printf("PEER compare baseline after %d\n", part);
                CHECK(sys_statfs() == 0);
            }
#endif
            printf("PEER %d OK\n", part);
        }
        at = 0;
        int line = cache_case();
        if (line)
            return line;
        if (arm) {
            printf("PEER 7 ARMED: SRST now, then exec peer verify\n");
            return 0;
        }
#ifdef LOCAL_CHECKS
        CHECK(sys_cache(CACHE_DROP) == 0);
#endif
    }
    int line = check_saved();
    if (line)
        return line;
    CHECK(sys_cd("..") == 0 && sys_rmdir(WORK) == 0);
#ifdef LOCAL_CHECKS
    CHECK(sys_cache(CACHE_SYNC) == 0);
    if (!verify)
        CHECK(same_usage(outside));
#endif
    printf("PEER end: statfs\n");
    CHECK(sys_statfs() == 0);
    if (verify)
        printf("PEER 7 RESET PASS: compare final statfs with begin\n");
    else {
#ifdef LOCAL_CHECKS
        printf("P6 PEER PASS 7/7\n");
#else
        printf("PEER 7 readback OK; compare statfs and run arm + verify\n");
#endif
    }
    return 0;
}

int main(int argc, char **argv)
{
    int arm = argc == 2 && !strcmp(argv[1], "arm");
    int verify = argc == 2 && !strcmp(argv[1], "verify");
    if (argc > 1 && !arm && !verify) {
        printf("Usage: exec peer [arm|verify]\n");
        return 1;
    }
    int line = run_peer(arm, verify);
    if (line) {
        printf("P6 PEER FAIL case %d line %d at %d\n", part, line, at);
        if (changed_vm && (!set_vm(saved) || !exact(VM, saved)))
            printf("Cannot restore vm. Check /proc/sys/vm and vmorig\n");
        return 1;
    }
    return 0;
}
