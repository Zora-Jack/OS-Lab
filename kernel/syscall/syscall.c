#include <sys/syscall.h>

long (*syscall[NUM_SYSCALLS])();

void handle_syscall(regs_context_t *regs, uint64_t interrupt, uint64_t cause)
{
    /* TODO: [p2-task3] handle syscall exception */
    if (current_running->kill_pending==1){
        do_exit();
    }
    
    uint64_t syscall_no = regs->regs[17];
    regs->sepc+=4;

    if (syscall_no >= NUM_SYSCALLS) {
        regs->regs[10] = -1;
    }
    else if (syscall[syscall_no] == 0) {
        regs->regs[10] = -1;
    }
    else {
        long result = syscall[syscall_no](
            regs->regs[10],
            regs->regs[11],
            regs->regs[12],
            regs->regs[13],
            regs->regs[14]
        );

        regs->regs[10] = result;
    }

    /**
     * HINT: call syscall function like syscall[fn](arg0, arg1, arg2),
     * and pay attention to the return value and sepc
     */
}
