#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

/* Run on two harts with no other user of the global 32-slot fd table. */
#define CHECK(expr) do {                                                    \
    if (!(expr)) {                                                         \
        printf("[FAIL] test_unlink line %d: %s\n", __LINE__, #expr);       \
        return __LINE__;                                                   \
    }                                                                      \
} while (0)

#define DIR "p6_unlink"
#define NAME DIR "/file"
#define LINK DIR "/link"
#define PRIVATE DIR "/private"
#define KEEP DIR "/keep"
#define SHM_KEY 0x50364644
#define FAR_OFFSET (128 * 1024 * 1024)

static int thread_result;

static void thread_write(void *arg)
{
    int fd = *(int *)arg;
    thread_result = sys_write(fd, "old", 3);
}

static int test_open_unlink(void)
{
    CHECK(sys_touch(NAME) == 0);
    int a = sys_open(NAME, O_RDWR);
    CHECK(a >= 0);
    pthread_t tid;
    pthread_create(&tid, thread_write, &a);
    CHECK(tid > 0 && pthread_join(tid) == 0 && thread_result == 3);

    CHECK(sys_ln(NAME, LINK) == 0);
    CHECK(sys_rm(NAME) == 0);
    int b = sys_open(LINK, O_RDONLY);
    CHECK(b >= 0);
    CHECK(sys_rm(LINK) == 0);
    CHECK(sys_open(LINK, O_RDONLY) < 0);
    char buf[4] = {0};
    CHECK(sys_read(a, buf, 3) == 3 && !strcmp(buf, "old"));

    /* Reusing the pathname must not redirect either original descriptor. */
    CHECK(sys_touch(NAME) == 0);
    int fresh = sys_open(NAME, O_RDWR);
    CHECK(fresh >= 0 && sys_write(fresh, "new", 3) == 3);
    CHECK(sys_lseek(a, 0, SEEK_SET) == 0 && sys_write(a, "OLD", 3) == 3);
    CHECK(sys_lseek(a, FAR_OFFSET, SEEK_SET) == FAR_OFFSET);
    CHECK(sys_write(a, "end", 3) == 3);
    sys_close(a);
    CHECK(sys_read(b, buf, 3) == 3 && !strcmp(buf, "OLD"));
    CHECK(sys_lseek(b, -3, SEEK_END) == FAR_OFFSET);
    CHECK(sys_read(b, buf, 3) == 3 && !strcmp(buf, "end"));
    sys_close(b);
    CHECK(sys_read(fresh, buf, 3) == 3 && !strcmp(buf, "new"));
    CHECK(sys_lseek(fresh, 0, SEEK_END) == 3);
    sys_close(fresh);
    CHECK(sys_rm(NAME) == 0);
    return 0;
}

typedef struct {
    int parent_fd;
    int result;
} shared_t;

static int child_work(int foreign_fd)
{
    char c;
    CHECK(sys_read(foreign_fd, &c, 1) < 0);
    CHECK(sys_write(foreign_fd, "!", 1) < 0);
    CHECK(sys_lseek(foreign_fd, 0, SEEK_SET) < 0);
    sys_close(foreign_fd); /* Parent checks that its fd still works after waitpid. */

    /* Leave three kinds of file open: shared, private and still linked. */
    int fd = sys_open(NAME, O_RDWR);
    CHECK(fd >= 0 && sys_rm(NAME) == 0);
    CHECK(sys_lseek(fd, 1, SEEK_SET) == 1 && sys_write(fd, "C", 1) == 1);
    CHECK(sys_touch(PRIVATE) == 0);
    int other = sys_open(PRIVATE, O_RDWR);
    CHECK(sys_open(PRIVATE, O_RDONLY) >= 0);
    CHECK(other >= 0 && sys_rm(PRIVATE) == 0);
    CHECK(sys_write(other, "data", 4) == 4);
    CHECK(sys_open(KEEP, O_RDONLY) >= 0);
    return 0;
}

static int run_child(shared_t *shared, char *mode, int cpu_mask)
{
    CHECK(sys_touch(NAME) == 0);
    int fd = sys_open(NAME, O_RDWR);
    CHECK(fd >= 0 && sys_write(fd, "P", 1) == 1);
    __atomic_store_n(&shared->result, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&shared->parent_fd, fd, __ATOMIC_RELEASE);
    char *args[] = {"test_unlink", mode};
    pid_t child = sys_exec_affinity(args[0], 2, args, cpu_mask);
    CHECK(child > 0);

    if (!strcmp(mode, "kill")) {
        long until = sys_get_tick() + 5 * sys_get_timebase();
        while (!__atomic_load_n(&shared->result, __ATOMIC_ACQUIRE) &&
               sys_get_tick() < until) {
            sys_yield();
        }
        CHECK(sys_kill(child) == 1);
    }
    /* waitpid also returns immediately if the child has already exited. */
    sys_waitpid(child);
    CHECK(__atomic_load_n(&shared->result, __ATOMIC_ACQUIRE) == 1);
    CHECK(sys_open(NAME, O_RDONLY) < 0);
    char buf[3] = {0};
    CHECK(sys_read(fd, buf, 2) == 2 && !strcmp(buf, "PC"));
    sys_close(fd);
    return 0;
}

int main(int argc, char **argv)
{
    shared_t *shared = sys_shmpageget(SHM_KEY);
    CHECK(shared);
    if (argc == 2) {
        int rc = child_work(__atomic_load_n(&shared->parent_fd, __ATOMIC_ACQUIRE));
        __atomic_store_n(&shared->result, rc ? -rc : 1, __ATOMIC_RELEASE);
        if (!rc && !strcmp(argv[1], "kill")) {
            for (;;) { /* wait for kill, including via the remote timer interrupt */ }
        }
        if (!strcmp(argv[1], "exit")) {
            sys_exit();
        }
        return rc;
    }

    CHECK(sys_set_affinity(sys_getpid(), 1) == 1);
#ifdef HAVE_SYS_STATFS_USAGE
    uint32_t initial_blocks, initial_inodes;
    CHECK(sys_statfs_usage(&initial_blocks, &initial_inodes) == 0);
#else
    CHECK(sys_statfs() == 0);
#endif
    CHECK(sys_mkdir(DIR) == 0);
    CHECK(test_open_unlink() == 0);
    printf("[PASS] threads, hard links, unlink, name reuse and sparse writes\n");
    CHECK(sys_touch(KEEP) == 0);
    int keep = sys_open(KEEP, O_WRONLY);
    CHECK(keep >= 0 && sys_write(keep, "K", 1) == 1);
    sys_close(keep);
    CHECK(run_child(shared, "exit", 2) == 0);
    CHECK(run_child(shared, "kill", 1) == 0);
    CHECK(run_child(shared, "kill", 2) == 0);
    printf("[PASS] fd isolation, exit, local and remote kill\n");
    for (int i = 0; i < 33; ++i) {
        CHECK(run_child(shared, "return", 2) == 0);
    }
    sys_shmpagedt(shared);

    /* Check the entire table, including a leak of even one descriptor. */
    int slots[32];
    for (int i = 0; i < 32; ++i) {
        slots[i] = sys_open(KEEP, O_RDONLY);
        CHECK(slots[i] >= 0);
    }
    char c;
    CHECK(sys_read(slots[0], &c, 1) == 1 && c == 'K');
    for (int i = 0; i < 32; ++i) {
        sys_close(slots[i]);
    }
    CHECK(sys_rm(KEEP) == 0 && sys_rmdir(DIR) == 0);
#ifdef HAVE_SYS_STATFS_USAGE
    uint32_t blocks, inodes;
    CHECK(sys_statfs_usage(&blocks, &inodes) == 0);
    CHECK(blocks == initial_blocks && inodes == initial_inodes);
#else
    CHECK(sys_statfs() == 0);
#endif
    printf("[PASS] 33 returns, all 32 fd slots reusable\n");
    printf("ALL UNLINK TESTS PASSED\n");
    return 0;
}
