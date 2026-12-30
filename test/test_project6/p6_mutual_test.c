/* Run with exec p6_mutual_test. Leave the active cache policy unchanged. */
#include <stdio.h>
#include <unistd.h>
#include <stdint.h>

#define BLOCK 4096
#define MB (1024 * 1024)
#define ROOT "/mt_p6"
#define COUNT(a) ((int)(sizeof(a) / sizeof((a)[0])))
#define CHECK(test) do { if (!(test)) { \
    printf("FAIL line %d: %s\n", __LINE__, #test); return 0; \
} } while (0)

static char expected[3 * BLOCK], actual[3 * BLOCK];
/* Only one descriptor is live at a time, including on failed checks. */
static int fd = -1;

static int finish(void)
{
    sys_close(fd);
    fd = -1;
    return 1;
}

static void pattern(int n, uint32_t seed)
{
    for (int i = 0; i < n; i++) {
        seed = seed * 1664525u + 1013904223u;
        expected[i] = (char)(seed >> 24);
    }
}

static int compare(int n)
{
    for (int i = 0; i < n; i++) {
        if (actual[i] != expected[i]) {
            printf("byte %d: expected %d got %d\n", i,
                   (int)(unsigned char)expected[i], (int)(unsigned char)actual[i]);
            return 0;
        }
    }
    return 1;
}

static int read_match(int n)
{
    /* Poison the destination so stale data cannot make a short copy pass. */
    for (int i = 0; i < n; i++) actual[i] = ~expected[i];
    CHECK(sys_read(fd, actual, n) == n);
    return compare(n);
}

static int create(char *path, int n, int seed)
{
    pattern(n, seed);
    CHECK(sys_touch(path) >= 0);
    fd = sys_open(path, O_RDWR);
    CHECK(fd >= 0);
    CHECK(sys_write(fd, expected, n) == n);
    return finish();
}

static int verify(char *path, int n)
{
    fd = sys_open(path, O_RDONLY);
    CHECK(fd >= 0);
    CHECK(sys_lseek(fd, 0, SEEK_SET) == 0);
    CHECK(read_match(n));
    CHECK(sys_read(fd, actual, 1) == 0);
    return finish();
}

static int patch(int pos, int n)
{
    for (int i = pos; i < pos + n; i++) expected[i] ^= 0x5a;
    CHECK(sys_lseek(fd, pos, SEEK_SET) == pos);
    CHECK(sys_write(fd, expected + pos, n) == n);
    return 1;
}

static int unaligned(void)
{
    int chunks[] = {513, 1021, 4099};
    int offsets[] = {17, 509, 4091, 8189};
    int n = sizeof(expected);
    pattern(n, 1);
    CHECK(sys_touch("blocks") >= 0);
    fd = sys_open("blocks", O_RDWR);
    CHECK(fd >= 0);
    CHECK(sys_write(fd, expected, n) == n);
    CHECK(sys_lseek(fd, 0, SEEK_SET) == 0);
    for (int pos = 0, i = 0; pos < n; i++) {
        int len = chunks[i % COUNT(chunks)];
        if (len > n - pos) len = n - pos;
        CHECK(sys_read(fd, actual + pos, len) == len);
        pos += len;
    }
    CHECK(compare(n));
    for (int i = 0; i < COUNT(offsets); i++) CHECK(patch(offsets[i], 37));
    CHECK(sys_lseek(fd, 0, SEEK_SET) == 0);
    CHECK(read_match(n));
    CHECK(finish());
    CHECK(sys_rm("blocks") >= 0);
    return 1;
}

static char *files[] = {"cycle/a", "cycle/b", "cycle/c", "cycle/d"};

static int allocation(void)
{
    printf("[Case 2] statfs BEFORE\n");
    sys_statfs();
    for (int r = 0; r < 12; r++) {
        CHECK(sys_mkdir("cycle") >= 0);
        for (int i = 0; i < COUNT(files); i++)
            CHECK(create(files[i], 3 * BLOCK, 100 + r * 4 + i));
        CHECK(verify(files[3], 3 * BLOCK));
        for (int i = 0; i < COUNT(files); i++) CHECK(sys_rm(files[i]) >= 0);
        CHECK(sys_rmdir("cycle") >= 0);
    }
    printf("[Case 2] statfs AFTER\n");
    sys_statfs();
    return 1;
}

static int rejected(char *path, int mode)
{
    fd = sys_open(path, mode);
    if (fd < 0) return 1;
    finish();
    return 0;
}

static int invalid_io(int bad)
{
    CHECK(sys_read(bad, actual, 1) < 0);
    CHECK(sys_write(bad, expected, 1) < 0);
    return 1;
}

static int errors(void)
{
    CHECK(rejected("missing", O_RDONLY));
    CHECK(rejected("missing", O_RDWR));
    CHECK(create("perm", 1, 3));
    CHECK(sys_touch("perm") < 0);
    CHECK(sys_mkdir("dir") >= 0);
    CHECK(sys_mkdir("dir") < 0);
    CHECK(rejected("dir", O_RDONLY));
    CHECK(sys_rmdir("missing") < 0);
    CHECK(sys_rm("missing") < 0);
    CHECK(sys_cd("missing") < 0);
    CHECK(invalid_io(-1));
    CHECK(invalid_io(63));
    fd = sys_open("perm", O_RDONLY);
    CHECK(fd >= 0);
    CHECK(sys_write(fd, expected, 1) < 0);
    CHECK(finish());
    fd = sys_open("perm", O_WRONLY);
    CHECK(fd >= 0);
    CHECK(sys_read(fd, actual, 1) < 0);
    CHECK(sys_lseek(fd, -1, SEEK_SET) < 0);
    int closed = fd;
    CHECK(finish());
    CHECK(invalid_io(closed));
    CHECK(sys_rm("perm") >= 0);
    CHECK(sys_rmdir("dir") >= 0);
    return 1;
}

static char *dirs[] = {"d1", "d1/d2", "d1/d2/d3", "d1/d2/d3/d4"};
#define DEEP "d1/d2/d3/d4/deep.txt"

static int paths(void)
{
    for (int i = 0; i < COUNT(dirs); i++) CHECK(sys_mkdir(dirs[i]) >= 0);
    CHECK(sys_cd("d1/d2") >= 0);
    CHECK(sys_cd("./d3/../d3/d4") >= 0);
    CHECK(create("../d4/deep.txt", 256, 4));
    CHECK(verify("deep.txt", 256));
    CHECK(verify("../d4/deep.txt", 256));
    CHECK(sys_cd("../../../..") >= 0);
    CHECK(verify(DEEP, 256));
    fd = sys_open(DEEP, O_RDWR);
    CHECK(fd >= 0);
    CHECK(patch(17, 31));
    CHECK(finish());
    CHECK(verify(DEEP, 256));
    CHECK(sys_rmdir(dirs[3]) < 0);
    CHECK(sys_rmdir(dirs[2]) < 0);
    CHECK(sys_rm(DEEP) >= 0);
    for (int i = COUNT(dirs) - 1; i >= 0; i--) CHECK(sys_rmdir(dirs[i]) >= 0);
    return 1;
}

static int links(void)
{
    int n = 10 * 1024;
    printf("[Case 5] statfs BEFORE\n");
    sys_statfs();
    CHECK(create("hl_orig.txt", n, 5));
    CHECK(sys_ln("hl_orig.txt", "hl_a.txt") >= 0);
    CHECK(sys_ln("hl_orig.txt", "hl_b.txt") >= 0);
    sys_ls(".", 1);
    CHECK(sys_rm("hl_orig.txt") >= 0);
    CHECK(rejected("hl_orig.txt", O_RDONLY));
    CHECK(verify("hl_a.txt", n));
    CHECK(verify("hl_b.txt", n));
    fd = sys_open("hl_a.txt", O_RDWR);
    CHECK(fd >= 0);
    CHECK(patch(4091, 111));
    CHECK(finish());
    CHECK(verify("hl_b.txt", n));
    CHECK(sys_rm("hl_a.txt") >= 0);
    CHECK(verify("hl_b.txt", n));
    CHECK(sys_rm("hl_b.txt") >= 0);
    CHECK(rejected("hl_b.txt", O_RDONLY));
    printf("[Case 5] statfs AFTER\n");
    sys_statfs();
    return 1;
}

static int large_file(void)
{
    int offsets[] = {0, 12 * BLOCK + 13, 5 * MB + 4091,
                     128 * MB - 5, 128 * MB + 4093};
    int n = 97;
    printf("[Case 6] statfs BEFORE\n");
    sys_statfs();
    CHECK(sys_touch("big128m.bin") >= 0);
    fd = sys_open("big128m.bin", O_RDWR);
    CHECK(fd >= 0);
    for (int i = 0; i < COUNT(offsets); i++) {
        pattern(n, 60 + i);
        CHECK(sys_lseek(fd, offsets[i], SEEK_SET) == offsets[i]);
        CHECK(sys_write(fd, expected, n) == n);
    }
    CHECK(sys_lseek(fd, 0, SEEK_SET) == 0);
    for (int i = 0; i < COUNT(offsets); i++) {
        pattern(n, 60 + i);
        CHECK(sys_lseek(fd, offsets[i], SEEK_SET) == offsets[i]);
        CHECK(read_match(n));
    }
    CHECK(sys_lseek(fd, -n, SEEK_END) == offsets[4]);
    CHECK(read_match(n));
    CHECK(sys_lseek(fd, 0, SEEK_SET) == 0);
    CHECK(sys_lseek(fd, 64 * MB + 31, SEEK_CUR) == 64 * MB + 31);
    CHECK(sys_lseek(fd, -31, SEEK_CUR) == 64 * MB);
    for (int i = 0; i < BLOCK; i++) expected[i] = 0;
    CHECK(read_match(BLOCK));
    printf("[Case 6] statfs WITH_BIG_FILE\n");
    sys_statfs();
    CHECK(finish());
    CHECK(sys_rm("big128m.bin") >= 0);
    printf("[Case 6] statfs AFTER_RM\n");
    sys_statfs();
    return 1;
}

static int consistency(void)
{
    for (int r = 0; r < 5; r++) {
        CHECK(create("data", 2 * BLOCK, 70 + r));
        fd = sys_open("data", O_RDWR);
        CHECK(fd >= 0);
        CHECK(patch(4091, 81 + r));
        CHECK(finish());
        CHECK(sys_ln("data", "alias") >= 0);
        CHECK(sys_rm("data") >= 0);
        CHECK(rejected("data", O_RDONLY));
        CHECK(verify("alias", 2 * BLOCK));
        CHECK(sys_rm("alias") >= 0);
        CHECK(sys_mkdir("temp") >= 0);
        CHECK(sys_rmdir("temp") >= 0);
    }
    return 1;
}

/* Remove known leftovers only. The standard API has no readdir. */
static int cleanup(void)
{
    char *names[] = {"blocks", "perm", "missing", DEEP, "hl_orig.txt",
                     "hl_a.txt", "hl_b.txt", "big128m.bin", "data", "alias"};
    CHECK(sys_cd("/") >= 0);
    if (sys_cd(ROOT) < 0) return 1;
    for (int i = 0; i < COUNT(names); i++) sys_rm(names[i]);
    for (int i = 0; i < COUNT(files); i++) sys_rm(files[i]);
    for (int i = COUNT(dirs) - 1; i >= 0; i--) sys_rmdir(dirs[i]);
    sys_rmdir("dir");
    sys_rmdir("cycle");
    sys_rmdir("temp");
    CHECK(sys_cd("/") >= 0);
    CHECK(sys_rmdir(ROOT) >= 0);
    return 1;
}

int main(int argc, char **argv)
{
    if (argc != 1) {
        printf("Usage: exec p6_mutual_test\n");
        return 1;
    }
    int (*cases[])(void) = {unaligned, allocation, errors, paths, links,
                            large_file, consistency};
    int passed = 0;
    if (!cleanup() || sys_mkdir(ROOT) < 0) {
        printf("FAIL preparing " ROOT "\n");
        return 1;
    }
    for (int i = 0; i < COUNT(cases); i++) {
        int ok = sys_cd(ROOT) >= 0 && cases[i]();
        if (fd >= 0) finish();
        printf("[Case %d] %s\n", i + 1, ok ? "PASS" : "FAIL");
        passed += ok;
    }
    int removed = cleanup();
    printf("[Summary] %d/%d PASS, cleanup %s\n", passed, COUNT(cases),
           removed ? "PASS" : "FAIL");
    return passed != COUNT(cases) || !removed;
}
