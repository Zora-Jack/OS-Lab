#ifndef RX_DIAG_INTERNAL_H
#define RX_DIAG_INTERNAL_H

#ifdef RX_DIAG
#include <os/list.h>
#include <rxdiag.h>
#define RX_SUMMARY (-1)

/* Accessed under the same kernel lock as the raw receive wait list. */
struct rx_diag_stats {
    unsigned blocks, wakes, resumes, packets, returns;
    unsigned interrupts, no_waiter, overruns, last_cause;
    unsigned injections, kicks;
    bool drain;
};
extern struct rx_diag_stats rx_diag;
long rx_bam(int command);
void rx_record(char event, int pid);
void rx_report(bool raw, const list_head *waiters, unsigned filtered, int view);
int rx_waiter_pid(const list_head *waiters);
#endif

#endif
