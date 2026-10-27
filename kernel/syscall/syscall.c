#include <sys/syscall.h>
#include <os/smp.h>
#include <asm/unistd.h>
#include <os/lock_mode.h>

long (*syscall[NUM_SYSCALLS])();

static int is_screen_syscall(uint64_t syscall_no)
{
    return SCREEN_LOCK_SPLIT && (syscall_no == SYSCALL_WRITE
        || syscall_no == SYSCALL_CURSOR
        || syscall_no == SYSCALL_REFLUSH
        || syscall_no == SYSCALL_CLEAR);
}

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
        int screen_call=is_screen_syscall(syscall_no);

        if (screen_call){
            unlock_kernel();
        }
        long result = syscall[syscall_no](
            regs->regs[10],
            regs->regs[11],
            regs->regs[12],
            regs->regs[13],
            regs->regs[14]
        );

        if (screen_call){
            lock_kernel();
            if (current_running->kill_pending){
                do_exit();
            }
        }
        regs->regs[10] = result;
    }

    /**
     * HINT: call syscall function like syscall[fn](arg0, arg1, arg2),
     * and pay attention to the return value and sepc
     */
}
