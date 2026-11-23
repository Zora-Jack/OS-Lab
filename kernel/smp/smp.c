#include <atomic.h>
#include <os/sched.h>
#include <os/smp.h>
#include <os/lock.h>
#include <os/kernel.h>

static spin_lock_t kernel_lock;
void smp_init()
{
    /* TODO: P3-TASK3 multicore*/
    spin_lock_init(&kernel_lock);
}

void wakeup_other_hart()
{
    /* TODO: P3-TASK3 multicore*/
    unsigned long hart_mask = 1UL<<1;
    /*
     * 先完成此前的内存访问，再通过固件发送启动通知。
     * memory 防止编译器把内存操作跨过这个位置重排。
     */
    asm volatile("fence" ::: "memory");
    send_ipi(&hart_mask);
}

// Requests are issued under the kernel lock. A remote hart services them at
// trap entry (including timer interrupts), even while spinning for that lock.
static unsigned int tlb_flush_pending[NR_CPUS];

void flush_remote_tlbs(unsigned long cpu_mask)
{
    for (unsigned int cpu = 0; cpu < NR_CPUS; ++cpu) {
        if (cpu_mask & (1UL << cpu)) {
            __atomic_store_n(&tlb_flush_pending[cpu], 1, __ATOMIC_RELEASE);
            while (__atomic_load_n(&tlb_flush_pending[cpu], __ATOMIC_ACQUIRE)) {
                asm volatile("nop");
            }
        }
    }
}

void lock_kernel()
{
    /* TODO: P3-TASK3 multicore*/
    unsigned int cpu = get_current_cpu_id();
    do {
        if (__atomic_load_n(&tlb_flush_pending[cpu], __ATOMIC_ACQUIRE)) {
            local_flush_tlb_all();
            __atomic_store_n(&tlb_flush_pending[cpu], 0, __ATOMIC_RELEASE);
        }
    } while (!spin_lock_try_acquire(&kernel_lock));
}

void unlock_kernel()
{
    /* TODO: P3-TASK3 multicore*/
    spin_lock_release(&kernel_lock);
}
