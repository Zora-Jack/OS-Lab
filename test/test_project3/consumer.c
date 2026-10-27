#include <stdio.h>
#include <unistd.h>
#include <stdlib.h>
#include <time.h>
#include <assert.h>

int main(int argc, char *argv[])
{
#ifndef S_CORE
    if (argc < 5)
    {
        printf("Error: argc = %d\n", argc);
    }
    assert(argc >= 5);

    int print_location = atoi(argv[1]);
    int handle_cond = atoi(argv[2]);
    int handle_lock = atoi(argv[3]);
    int * num_staff = (int *)(atoi(argv[4])); 

    // Set random seed
    /*
    srand(clock());

    int consumption = 1;
    int sum_consumption = 0;

    while (1)
    {
        sys_mutex_acquire(handle_lock);

        while (*(num_staff) == 0)
        {
            sys_condition_wait(handle_cond, handle_lock);
        }

        *(num_staff) -= consumption;
        sum_consumption += consumption;

        int next;
        while((next = rand() % 3) == 0);
        sys_move_cursor(0, print_location);
        printf("> [TASK] Total consumed %d products. (Sleep %d seconds)", sum_consumption, next);

        sys_mutex_release(handle_lock);
        sys_sleep(next);
    }*/
    uint64_t timebase = sys_get_timebase();
    uint64_t begin = sys_get_tick();
    uint64_t window_count = 0;
    uint64_t total_count = 0;

    /* Independent ten-second windows, shared by board and QEMU tests. */
    uint64_t sample_begin = begin;
    uint64_t sample_count = 0;
    uint64_t sample_id = 0;
    uint64_t average_rate = 0;

    assert(timebase != 0);

    while (1)
    {
        sys_mutex_acquire(handle_lock);

        while (*num_staff == 0)
        {
            sys_condition_wait(handle_cond, handle_lock);
        }

        (*num_staff) -= 1;

        sys_mutex_release(handle_lock);

        window_count++;
        total_count++;
        sample_count++;

        uint64_t now = sys_get_tick();
        uint64_t elapsed = now - begin;

        if (elapsed >= timebase)
        {
            uint64_t rate = window_count * timebase / elapsed;

            uint64_t sample_ticks = now - sample_begin;
            if (sample_ticks >= 10 * timebase)
            {
                average_rate = sample_count * timebase / sample_ticks;
                sample_id++;
                /* Fixed-width fields and matching IDs let the log reader reject
                 * partially redrawn terminal rows. Keep this row below 80 cols. */
                sys_move_cursor(0, print_location + 1);
                printf("PERF %06lu %012lu %012lu %010lu %06lu",
                       (unsigned long)sample_id,
                       (unsigned long)sample_count,
                       (unsigned long)sample_ticks,
                       (unsigned long)timebase,
                       (unsigned long)sample_id);
                sample_begin = now;
                sample_count = 0;
            }

            sys_move_cursor(0, print_location);
            printf("rate=%lu avg10s=%lu items/s total=%lu          ",
                (unsigned long)rate,
                (unsigned long)average_rate,
                (unsigned long)total_count);

            window_count = 0;
            begin = now;
        }
    }
#endif

    return 0;
}