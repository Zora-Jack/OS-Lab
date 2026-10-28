#include <sys/syscall.h>
#include <os/smp.h>
#include <asm/unistd.h>
#include <os/lock_mode.h>

long (*syscall[NUM_SYSCALLS])();

/* These calls must return without scheduling or exiting while holding the
 * kernel lock. Scheduling and synchronization calls manage sched_lock.
 * Review this classification whenever a new syscall is registered.
 */
static int syscall_needs_kernel_lock(uint64_t nr)
{
    switch (nr) {
    case SYSCALL_EXEC:
    case SYSCALL_EXEC_AFFINITY:
    case SYSCALL_READCH:
        return 1;
    case SYSCALL_WRITE:
    case SYSCALL_CURSOR:
    case SYSCALL_REFLUSH:
    case SYSCALL_CLEAR:
    case SYSCALL_PS:
        return !SCREEN_LOCK_SPLIT;
    default:
        return 0;
    }
}

void handle_syscall(regs_context_t *regs, uint64_t interrupt, uint64_t cause)
{
    if (current_task_kill_pending()) {
        do_exit();
    }

    uint64_t syscall_no = regs->regs[17];
    regs->sepc += 4;
    if (syscall_no >= NUM_SYSCALLS || syscall[syscall_no] == 0) {
        regs->regs[10] = -1;
        return;
    }

    int needs_kernel_lock = syscall_needs_kernel_lock(syscall_no);
    if (needs_kernel_lock) {
        lock_kernel();
    }

    long result = syscall[syscall_no](
        regs->regs[10], regs->regs[11], regs->regs[12],
        regs->regs[13], regs->regs[14]
    );

    if (needs_kernel_lock) {
        unlock_kernel();
    }

    /* A non-returning exit must never carry kernel_lock into switch_to. */
    if (current_task_kill_pending()) {
        do_exit();
    }
    regs->regs[10] = result;
}
