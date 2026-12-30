/* Local P6 cache experiments. See docs/board/project6.md before cutting power. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define DIR    "/cachebench"
#define RECORD DIR "/state"
#define DATA   DIR "/data"
#define META   DIR "/files"
#define VM     "/proc/sys/vm"
#define WB     "page_cache_policy = write back\nwrite_back_freq = 300\n"
#define WT     "page_cache_policy = write through\nwrite_back_freq = 300\n"

enum { BLOCK = 4096, PAGES = 64, FILES = 500, QUERIES = 16, CHUNK = 32 };
enum mode { READ, LOOKUP, WRITE, BACK, THROUGH };
enum phase { PREPARING, READY, EXPIRED };
static const char *const names[] = {"read", "meta", "write", "wb", "wt"};

/* Persist the original configuration and allocation counts before any policy
 * change. Never use T7's files, or remove a directory without our record. */
struct record {
    char magic[8];
    unsigned mode, phase;
    uint32_t blocks, inodes;
    char vm[256];
    uint32_t checksum;
};
static struct record state;
static unsigned char buf[BLOCK];
static long hz;

#define CHECK(expr) do { if (!(expr)) { \
    printf("[FAIL] cache line %d: %s\n", __LINE__, #expr); return -1; \
} } while (0)

static int exists(const char *name)
{
    int fd = sys_open(name, O_RDONLY);
    if (fd < 0) return 0;
    sys_close(fd);
    return 1;
}

static int read_exact(const char *name, void *data, int n)
{
    int fd = sys_open(name, O_RDONLY);
    if (fd < 0) return -1;
    char extra;
    int ok = sys_read(fd, data, n) == n && sys_read(fd, &extra, 1) == 0;
    sys_close(fd);
    return ok ? 0 : -1;
}

static int overwrite(const char *name, const void *data, int n)
{
    int fd = sys_open(name, O_WRONLY);
    if (fd < 0) return -1;
    int written = sys_write(fd, data, n);
    sys_close(fd);
    return written == n ? 0 : -1;
}

/* A damaged record must not trigger a VM update or test-file deletion. */
static uint32_t record_checksum(void)
{
    uint32_t sum = 0;
    const unsigned char *p = (const unsigned char *)&state;
    for (unsigned i = 0; i < __builtin_offsetof(struct record, checksum); i++)
        sum = sum * 31 + p[i];
    return sum;
}

static int save_phase(unsigned phase)
{
    state.phase = phase;
    state.checksum = record_checksum();
    CHECK(overwrite(RECORD, &state, sizeof(state)) == 0);
    return sys_cache_sync();
}

static int load_state(void)
{
    if (read_exact(RECORD, &state, sizeof(state)) < 0 ||
        strncmp(state.magic, "P6CB01", sizeof(state.magic)) ||
        state.checksum != record_checksum() ||
        state.mode > THROUGH || state.phase > EXPIRED ||
        (state.mode >= WRITE && (!state.vm[0] || state.vm[sizeof(state.vm) - 1]))) {
        printf("[FAIL] Missing or invalid " RECORD ". No files changed.\n");
        return -1;
    }
    return 0;
}

static int set_vm(const char *text)
{
    int len = strlen(text);
    /* A saved configuration may include padding left by another test.
     * Restore its exact length even if the new text is shorter. */
    int fd = sys_open(VM, O_WRONLY | O_TRUNC);
    CHECK(fd >= 0);
    int n = sys_write(fd, text, len);
    sys_close(fd);
    CHECK(n == len);
    CHECK(read_exact(VM, buf, len) == 0);
    CHECK(!strncmp((char *)buf, text, len));
    CHECK(sys_vm_apply() == 0);
    return sys_cache_sync();
}

static char *filename(int i)
{
    static char name[16] = "f";
    itoa(i, name + 1, sizeof(name) - 1, 10);
    return name;
}

static int cleanup(void)
{
    if (state.mode >= WRITE) {
        CHECK(set_vm(state.vm) == 0);
        printf("Original VM settings restored.\n");
    }
    if (state.mode == LOOKUP) {
        if (sys_cd(META) == 0) {
            for (int i = 1; i <= FILES; i++) {
                const char *name = filename(i);
                if (sys_rm(name) < 0 && exists(name)) return -1;
            }
            CHECK(sys_cd("/") == 0 && sys_rmdir(META) == 0);
        }
    } else if (exists(DATA)) {
        CHECK(sys_rm(DATA) == 0);
    }
    CHECK(sys_cache_sync() == 0);
    CHECK(sys_rm(RECORD) == 0 && sys_rmdir(DIR) == 0);
    CHECK(sys_cache_sync() == 0);
    uint32_t blocks, inodes;
    CHECK(sys_statfs_usage(&blocks, &inodes) == 0);
    CHECK(blocks == state.blocks && inodes == state.inodes);
    return 0;
}

static int begin(unsigned mode)
{
    strcpy(state.magic, "P6CB01");
    state.mode = mode;
    CHECK(sys_statfs_usage(&state.blocks, &state.inodes) == 0);
    if (mode >= WRITE) {
        /* Validate the existing file before saving or replacing it. */
        int fd = sys_open(VM, O_RDONLY);
        CHECK(fd >= 0);
        int n = sys_read(fd, state.vm, sizeof(state.vm));
        sys_close(fd);
        CHECK(n > 0 && n < (int)sizeof(state.vm) && strlen(state.vm) == n);
    }
    CHECK(sys_mkdir(DIR) == 0);
    if (mode >= WRITE && sys_vm_apply() < 0) {
        sys_rmdir(DIR);
        printf("[FAIL] Invalid or unapplied VM configuration\n");
        return -1;
    }
    CHECK(sys_touch(RECORD) == 0 && save_phase(PREPARING) == 0);
    return 0;
}

static int prepare_sample(void)
{
    if (state.mode == LOOKUP) {
        CHECK(sys_mkdir(META) == 0 && sys_cd(META) == 0);
        for (int i = 1; i <= FILES; i++) {
            CHECK(sys_touch(filename(i)) == 0);
            if (i % 100 == 0) printf("[meta] %d files\n", i);
        }
        CHECK(sys_cd("/") == 0);
    } else {
        CHECK(sys_touch(DATA) == 0);
        int fd = sys_open(DATA, O_WRONLY);
        CHECK(fd >= 0);
        for (int i = 0; i < PAGES; i++) {
            memset(buf, i + 1, BLOCK);
            if (sys_write(fd, buf, BLOCK) != BLOCK) {
                sys_close(fd);
                return -1;
            }
        }
        sys_close(fd);
    }
    CHECK(save_phase(READY) == 0);
    printf("[READY] Reboot with the same disk, then exec test_cache %s\n",
           names[state.mode]);
    return 0;
}

static long read_sample(void)
{
    int fd = sys_open(DATA, O_RDONLY);
    CHECK(fd >= 0);
    long elapsed = 0;
    for (int i = 0; i < PAGES; i++) {
        long start = sys_get_tick();
        int n = sys_read(fd, buf, BLOCK);
        elapsed += sys_get_tick() - start;
        CHECK(n == BLOCK);
        for (int j = 0; j < BLOCK; j++) CHECK(buf[j] == i + 1);
    }
    CHECK(sys_read(fd, buf, 1) == 0);
    sys_close(fd);
    return elapsed;
}

/* The first reader is the parent. Run the repeat read in a fresh process. */
#define SHM_KEY 0x43423133
static long second_read(void)
{
    long *result = sys_shmpageget(SHM_KEY);
    CHECK(result);
    *result = -1;
    char *args[] = {"test_cache", "reader"};
    pid_t pid = sys_exec(args[0], 2, args);
    CHECK(pid > 0);
    sys_waitpid(pid);
    long ticks = __atomic_load_n(result, __ATOMIC_ACQUIRE);
    sys_shmpagedt(result);
    return ticks;
}

static long lookup_sample(void)
{
    unsigned seed = 13;
    long ticks = 0;
    for (int i = 0; i < QUERIES; i++) {
        seed = seed * 1664525U + 1013904223U;
        const char *name = filename(seed % FILES + 1);
        /* Reuse one row so the board retains both sets of counters. */
        sys_move_cursor(0, 0);
        long start = sys_get_tick();
        int rc = sys_ls(name, 1);
        ticks += sys_get_tick() - start;
        CHECK(rc == 0);
    }
    return ticks;
}

static int compare_reads(void)
{
    long ticks[2];
    if (state.mode == LOOKUP) CHECK(sys_cd(META) == 0);
    for (int i = 0; i < 2; i++) {
        CHECK(sys_cache_stats(1) == 0);
        if (state.mode == LOOKUP) ticks[i] = lookup_sample();
        else ticks[i] = i ? second_read() : read_sample();
        if (state.mode == LOOKUP) sys_move_cursor(0, 1 + i * 6);
        printf("[%s] %s\n", names[state.mode], i ? "repeat" : "first");
        CHECK(ticks[i] >= 0 && sys_cache_stats(0) == 0);
    }
    printf("[%s] first=%ld repeat=%ld ticks hz=%ld\n",
           names[state.mode], ticks[0], ticks[1], hz);
    if (state.mode == LOOKUP) {
        CHECK(sys_cd("/") == 0);
        printf("Removing %d files...\n", FILES);
    }
    CHECK(cleanup() == 0);
    printf("[PASS] %s comparison complete\n", names[state.mode]);
    return 0;
}

/* Reuse one allocated block. Creation, policy changes, checks and the final
 * sync are outside the write timing window. */
static int seed_block(void)
{
    memset(buf, 'O', BLOCK);
    CHECK(overwrite(DATA, buf, BLOCK) == 0);
    CHECK(sys_cache_sync() == 0);
    CHECK(read_exact(DATA, buf, BLOCK) == 0);
    for (int i = 0; i < BLOCK; i++) CHECK(buf[i] == 'O');
    return 0;
}

static int compare_writes(void)
{
    long ticks[2];
    CHECK(sys_touch(DATA) == 0);
    for (int i = 0; i < 2; i++) {
        CHECK(set_vm(i ? WT : WB) == 0);
        CHECK(seed_block() == 0);
        int fd = sys_open(DATA, O_WRONLY);
        CHECK(fd >= 0 && sys_cache_stats(1) == 0);
        memset(buf, 'N', BLOCK);
        long start = sys_get_tick();
        for (int off = 0; off < BLOCK; off += CHUNK) {
            CHECK(sys_write(fd, buf + off, CHUNK) == CHUNK);
        }
        ticks[i] = sys_get_tick() - start;
        sys_close(fd);
        printf("[write] %s 128 x 32 B, ticks=%ld\n", i ? "WT" : "WB", ticks[i]);
        CHECK(sys_cache_stats(0) == 0);
        CHECK(read_exact(DATA, buf, BLOCK) == 0);
        for (int j = 0; j < BLOCK; j++) CHECK(buf[j] == 'N');
        CHECK(sys_cache_sync() == 0);
    }
    CHECK(cleanup() == 0);
    printf("[PASS] write WB=%ld WT=%ld ticks hz=%ld\n", ticks[0], ticks[1], hz);
    return 0;
}

static int power_test(void)
{
    CHECK(sys_touch(DATA) == 0 && seed_block() == 0);
    CHECK(set_vm(state.mode == BACK ? WB : WT) == 0);
    int fd = sys_open(DATA, O_WRONLY);
    CHECK(fd >= 0 && save_phase(READY) == 0);
    printf("[%s] baseline synced. After power cycle: exec test_cache verify\n",
           names[state.mode]);
    CHECK(sys_cache_stats(0) == 0);
    memset(buf, 'N', BLOCK);
    if (sys_write(fd, buf, BLOCK) != BLOCK) {
        sys_close(fd);
        CHECK(save_phase(EXPIRED) == 0);
        printf("[FAIL] Short write. Run exec test_cache restore\n");
        return -1;
    }
    printf("CUT NOW - power off within 8s. No sync!\n");
    sys_sleep(8);
    sys_close(fd);
    CHECK(save_phase(EXPIRED) == 0);
    printf("[EXPIRED] Run exec test_cache restore\n");
    return 0;
}

static int verify(void)
{
    if ((state.mode != BACK && state.mode != THROUGH) || state.phase != READY) {
        printf("[FAIL] No pending power test. Use restore to discard this run.\n");
        return -1;
    }
    const char *config = state.mode == BACK ? WB : WT;
    CHECK(read_exact(VM, buf, strlen(config)) == 0 &&
          !strncmp((char *)buf, config, strlen(config)));
    CHECK(read_exact(DATA, buf, BLOCK) == 0);
    int old = 1, fresh = 1;
    for (int i = 0; i < BLOCK; i++) {
        if (buf[i] != 'O') old = 0;
        if (buf[i] != 'N') fresh = 0;
    }
    if (!old && !fresh) {
        printf("[FAIL] Mixed or damaged data. Test files retained.\n");
        return -1;
    }
    printf("[%s] readback=%s\n", names[state.mode], old ? "OLD" : "NEW");
    if (state.mode == THROUGH && old) {
        printf("[FAIL] WT lost the write. Test files retained.\n");
        return -1;
    }
    CHECK(cleanup() == 0);
    if (state.mode == BACK && fresh)
        printf("[INCONCLUSIVE] WB reached disk before power loss\n");
    else
        printf("[PASS] %s power-loss check\n", names[state.mode]);
    return 0;
}

static int run(const char *mode)
{
    if (exists("/c7check/saved")) {
        printf("[FAIL] Finish T7 first\n");
        return -1;
    }
    if (!strcmp(mode, "restore") || !strcmp(mode, "verify")) {
        CHECK(load_state() == 0);
        if (!strcmp(mode, "verify")) return verify();
        CHECK(cleanup() == 0);
        printf("[PASS] restore complete\n");
        return 0;
    }
    for (unsigned i = READ; i <= THROUGH; i++) {
        if (strcmp(mode, names[i])) continue;
        if (exists(RECORD)) {
            CHECK(load_state() == 0);
            if (state.mode == i && i <= LOOKUP && state.phase == READY)
                return compare_reads();
            printf("[BUSY] Pending %s. Verify or restore first.\n", names[state.mode]);
            return -1;
        }
        CHECK(begin(i) == 0);
        if (i <= LOOKUP) return prepare_sample();
        if (i == WRITE) return compare_writes();
        return power_test();
    }
    printf("exec test_cache read|meta|write|wb|wt|verify|restore\n");
    return -1;
}

int main(int argc, char **argv)
{
    hz = sys_get_timebase();
    if (argc == 2 && !strcmp(argv[1], "reader")) {
        long *result = sys_shmpageget(SHM_KEY);
        if (!result) return 1;
        long ticks = read_sample();
        __atomic_store_n(result, ticks, __ATOMIC_RELEASE);
        sys_shmpagedt(result);
        return ticks < 0;
    }
    return run(argc == 2 ? argv[1] : "") != 0;
}
