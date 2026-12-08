#ifdef RX_DIAG
#include "rx_diag.h"
#include <os/sched.h>
#include <os/time.h>
#include <e1000.h>
#include <plic.h>
#include <printk.h>
#include <screen.h>

/* No console I/O on the IRQ/block path. A mark is a passive shell snapshot.
 * I, W and D mark interventions BEFORE they take effect. */
#define HISTORY 8
struct rx_event {
    struct rx_ring_snapshot ring;
    unsigned ms, cpu, dmt, wakes, resumes, packets, cause;
    bool bam;
    int pid;
    char event;
};

struct history {
    struct rx_event rows[HISTORY];
    unsigned next, count;
};

struct rx_diag_stats rx_diag;
static struct history marks, events;

/* Only change broadcast acceptance. Never reset the ring or acknowledge
 * interrupts here. Read back the posted write before reporting success. */
long rx_bam(int command)
{
    uint32_t old = e1000_read_reg(e1000, E1000_RCTL);
    uint32_t want = old;
    if (command == RX_BAM_ON)
        want |= E1000_RCTL_BAM;
    else if (command == RX_BAM_OFF)
        want &= ~E1000_RCTL_BAM;

    uint32_t actual = old;
    if (want != old) {
        e1000_write_reg(e1000, E1000_RCTL, want);
        actual = e1000_read_reg(e1000, E1000_RCTL);
    }
    printk("[RX] BAM=%s RCTL=0x%x -> 0x%x%s\n",
           (actual & E1000_RCTL_BAM) ? "ON" : "OFF", old, actual,
           actual == want ? "" : " READBACK MISMATCH");
    return actual == want ? 0 : -1;
}

int rx_waiter_pid(const list_head *waiters)
{
    return list_empty(waiters) ? 0 : tcb_from_node(waiters->next)->process->pid;
}

void rx_record(char event, int pid)
{
    struct history *h = event == 'S' ? &marks : &events;
    /* Repeated interrupts with no waiter must not evict the last actual
     * wakeup sequence. Count all of them, keep the last sample of the run. */
    unsigned prev = (h->next + HISTORY - 1) % HISTORY;
    bool merge = event == 'Q' && !pid && h->count &&
                 h->rows[prev].event == 'Q' && !h->rows[prev].pid;
    struct rx_event *row = &h->rows[merge ? prev : h->next];
    row->event = event;
    row->pid = pid;
    row->ms = get_ticks() * 1000 / time_base;
    row->cpu = get_current_cpu_id();
    row->dmt = rx_diag.interrupts;
    row->wakes = rx_diag.wakes;
    row->resumes = rx_diag.resumes;
    row->packets = rx_diag.packets;
    row->cause = rx_diag.last_cause;
    if (event == 'S')
        row->bam = !!(e1000_read_reg(e1000, E1000_RCTL) & E1000_RCTL_BAM);
    e1000_rx_snapshot(&row->ring);
    if (merge)
        return;
    h->next = (h->next + 1) % HISTORY;
    if (h->count < HISTORY)
        ++h->count;
}

/* Refresh a fixed panel below recv2. Scrolling the shell once per trace
 * line otherwise spends seconds repainting serial output under the lock. */
static void show_history(const struct history *h)
{
    screen_move_cursor(0, 5);
    printk("%s   ms    E cpu pid RDH RDT ready/all DMT wake  run   pkt lastICR  %s\n",
           h == &marks ? "SNAP" : "EVNT", h == &marks ? "BAM" : "   ");
    for (unsigned i = 0; i < HISTORY; ++i) {
        if (i >= h->count) {
            printk("%72s\n", "");
            continue;
        }
        const struct rx_event *r = &h->rows[(h->next + HISTORY - h->count + i) % HISTORY];
        printk("%10u  %c  %u %4d %3u %3u    %2u/%2u %4u %4u %4u %5u %08x  %s\n",
               r->ms, r->event, r->cpu, r->pid, r->ring.head, r->ring.tail,
               r->ring.ready, r->ring.total, r->dmt, r->wakes, r->resumes,
               r->packets, r->cause, h == &marks ? (r->bam ? "ON " : "OFF") : "   ");
    }
}

void rx_report(bool raw, const list_head *waiters, unsigned filtered, int view)
{
    if (!e1000)
        return;

    int pid = rx_waiter_pid(waiters);
    struct rx_ring_snapshot r;
    struct plic_rx_snapshot p;
    if (view == RX_SNAPSHOT) {
        rx_record('S', pid);
        r = marks.rows[(marks.next + HISTORY - 1) % HISTORY].ring;
    } else {
        e1000_rx_snapshot(&r);
    }
    unsigned ims = e1000_read_reg(e1000, E1000_IMS);
    unsigned ctl = e1000_read_reg(e1000, E1000_RCTL);
    plic_rx_snapshot(&p);

    int x = current_thread->cursor_x, y = current_thread->cursor_y;
    if (view != RX_SUMMARY)
        show_history(view == RX_LOG ? &events : &marks);
    printk("[RX] %s RDH=%u RDT=%u ready=%u all=%u waitPID=%d IMS=0x%x RCTL=0x%x     \n",
           !raw ? "PORT" : rx_diag.drain ? "DRAIN" : "HALF",
           r.head, r.tail, r.ready, r.total, pid, ims, ctl);
    printk("[RX] block=%u DMT=%u emptyIRQ=%u wake=%u run=%u pkt=%u ret=%u    \n",
           rx_diag.blocks, rx_diag.interrupts, rx_diag.no_waiter,
           rx_diag.wakes, rx_diag.resumes, rx_diag.packets, rx_diag.returns);
    printk("[RX] recycled=%u bad=%u dhcp=%u lastICR=%08x RXO=%u ICS=%u kick=%u   \n",
           r.recycled, r.invalid, filtered, rx_diag.last_cause,
           rx_diag.overruns, rx_diag.injections, rx_diag.kicks);
    printk("[PLIC] id=%u en=%u pend=%u prio=%u thr=%u claim=%u done=%u zero=%u other=%u  \n",
           p.id, p.enabled, p.pending, p.priority, p.threshold,
           p.claims, p.completes, p.zero, p.other);
    if (view != RX_SUMMARY) {
        const char *hint = "No raw waiter";
        if (!raw)
            hint = "Port mode";
        else if (pid) {
            if (!(ims & E1000_IMS_RXDMT0))
                hint = "RXDMT0 masked";
            else if (r.ready >= RXDESCS / 2)
                hint = "Ready but waiting - check again after traffic stops";
            else
                hint = "Below half ring - waiting for RXDMT0";
        }
        printk("[RX] BAM=%s %56s", (ctl & E1000_RCTL_BAM) ? "ON " : "OFF", hint);
        screen_move_cursor(x, y);
    }
}
#endif
