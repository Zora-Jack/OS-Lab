#include <stdio.h>
#include <unistd.h>
#include <stdlib.h>
#include <time.h>
#include <assert.h>

/* Temporary board diagnostics; set to 0 before throughput measurements. */
#define PERF_DIAG 1

int main(int argc, char *argv[])
{
#ifndef S_CORE
    if (argc < 5)
    {
        printf("Error: argc = %d\n", argc);
    }
    assert(argc >= 5);

    //int print_location = atoi(argv[1]);
    int handle_cond = atoi(argv[2]);
    int handle_lock = atoi(argv[3]);
    int * num_staff = (int *)(atoi(argv[4])); 


#if PERF_DIAG
    uint64_t diag_produced = 0;
    sys_move_cursor(0, 14);
    printf("[P] entered lock=%d cond=%d addr=%lx",
           handle_lock, handle_cond, (unsigned long)num_staff);
#endif

    while (1)
    {
        sys_mutex_acquire(handle_lock);

        (*num_staff) += 1;

        sys_mutex_release(handle_lock);

        sys_condition_broadcast(handle_cond);
#if PERF_DIAG
        diag_produced++;
        if (diag_produced == 1 || diag_produced == 1024 || diag_produced == 65536)
        {
            sys_move_cursor(0, 15);
            printf("[P] produced=%lu          ", (unsigned long)diag_produced);
        }
#endif
    }
    // Set random seed
    /*srand(clock());

    int i;
    int production = 1;
    int sum_production = 0;

    for (i = 0; i < 10; i++)
    {
        sys_mutex_acquire(handle_lock);

        (*num_staff) += production;
        sum_production += production;

        sys_mutex_release(handle_lock);

        sys_move_cursor(0, print_location);
        int next;
        while((next = rand() % 5) == 0);
        printf("> [TASK] Total produced %d products. (next in %d seconds)", sum_production, next);

        // condition_signal(&condition);
        sys_condition_broadcast(handle_cond);

        sys_sleep(next);
    } */ 
#endif
    
    return 0;
}