#include <os/irq.h>
#include <os/time.h>
#include <os/sched.h>
#include <os/string.h>
#include <os/kernel.h>
#include <os/mm.h>
#include <os/net.h>
#include <csr.h>
#include <printk.h>
#include <assert.h>
#include <screen.h>
#include <plic.h>

handler_t irq_table[IRQC_COUNT];
handler_t exc_table[EXCC_COUNT];

void interrupt_helper(regs_context_t *regs, uint64_t stval, uint64_t scause)
{
    // TODO: [p2-task3] & [p2-task4] interrupt handler.
    // call corresponding handler by the value of `scause`
    int is_interrupt = scause >> 63;
    uint64_t cause = scause &~(1ULL<<63);
    if (is_interrupt){
        if (cause>=IRQC_COUNT){
            handle_other(regs,stval,scause);
        }
        else{
            irq_table[cause](regs,stval,scause);
        }
    }
    else{
        if (cause>=EXCC_COUNT){
            handle_other(regs,stval,scause);
        }
        else{
            exc_table[cause](regs,stval,scause);
        }

    }
    
}

void handle_irq_timer(regs_context_t *regs, uint64_t stval, uint64_t scause)
{
    // TODO: [p2-task4] clock interrupt handler.
    // Note: use bios_set_timer to reset the timer and remember to reschedule
    uint64_t next_tick=get_ticks()+TIMER_INTERVAL;
    bios_set_timer(next_tick);
    if (current_thread->process->kill_pending==1){
        do_exit();
    }
    else{
        do_scheduler();
    }
    
}

static void handle_page_fault(regs_context_t *regs, uint64_t stval,
                              uint64_t scause)
{
    if (regs->sstatus & SR_SPP){
        handle_other(regs,stval,scause);
        return;
    }
    if (current_thread->process->kill_pending) {
        do_exit();
    }
    uintptr_t page_va = ROUNDDOWN(stval,PAGE_SIZE);
    if (alloc_page_on_fault(page_va,current_thread->process->pgdir)==0){
        handle_other(regs,stval,scause);
        return;
    }

    local_flush_tlb_page(page_va);
}

void handle_irq_ext(regs_context_t *regs, uint64_t stval, uint64_t scause)
{
    // TODO: [p5-task4] external interrupt handler.
    // Note: plic_claim and plic_complete will be helpful ...
    int hwirq = plic_claim();
    if (hwirq==0){
        return;
    }
    if (hwirq==PLIC_E1000_QEMU_IRQ || hwirq==PLIC_E1000_PYNQ_IRQ){
        net_handle_irq();
    }
    plic_complete(hwirq);
}

void init_exception()
{
    /* TODO: [p2-task3] initialize exc_table */
    /* NOTE: handle_syscall, handle_other, etc.*/
    for (int i=0;i<EXCC_COUNT;i++){
        exc_table[i]=handle_other;
    }
    exc_table[EXCC_SYSCALL]=handle_syscall;
    exc_table[EXCC_LOAD_PAGE_FAULT]=handle_page_fault;
    exc_table[EXCC_STORE_PAGE_FAULT]=handle_page_fault;

    /* TODO: [p2-task4] initialize irq_table */
    /* NOTE: handle_int, handle_other, etc.*/
    for (int i=0;i<IRQC_COUNT;i++){
        irq_table[i]=handle_other;
    }
    irq_table[IRQC_S_TIMER]=handle_irq_timer;
    irq_table[IRQC_S_EXT]  =handle_irq_ext;

    /* TODO: [p2-task3] set up the entrypoint of exceptions */
    setup_exception();
}

void handle_other(regs_context_t *regs, uint64_t stval, uint64_t scause)
{
    char* reg_name[] = {
        "zero "," ra  "," sp  "," gp  "," tp  ",
        " t0  "," t1  "," t2  ","s0/fp"," s1  ",
        " a0  "," a1  "," a2  "," a3  "," a4  ",
        " a5  "," a6  "," a7  "," s2  "," s3  ",
        " s4  "," s5  "," s6  "," s7  "," s8  ",
        " s9  "," s10 "," s11 "," t3  "," t4  ",
        " t5  "," t6  "
    };
    for (int i = 0; i < 32; i += 3) {
        for (int j = 0; j < 3 && i + j < 32; ++j) {
            printk("%s : %016lx ",reg_name[i+j], regs->regs[i+j]);
        }
        printk("\n\r");
    }
    printk("sstatus: 0x%lx sbadaddr: 0x%lx scause: %lu\n\r",
           regs->sstatus, regs->sbadaddr, regs->scause);
    printk("sepc: 0x%lx\n\r", regs->sepc);
    printk("tval: 0x%lx cause: 0x%lx\n", stval, scause);
    assert(0);
}
