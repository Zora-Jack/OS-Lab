#include <common.h>
#include <asm.h>
#include <asm/unistd.h>
#include <os/loader.h>
#include <os/irq.h>
#include <os/sched.h>
#include <os/lock.h>
#include <os/kernel.h>
#include <os/task.h>
#include <os/string.h>
#include <os/mm.h>
#include <os/time.h>
#include <sys/syscall.h>
#include <screen.h>
#include <printk.h>
#include <assert.h>
#include <type.h>
#include <csr.h>

extern void ret_from_exception();

// Task info array
task_info_t tasks[TASK_MAXNUM];
unsigned int tasknum;
uint32_t app_base_sector;


static void init_jmptab(void)
{
    volatile long (*(*jmptab))() = (volatile long (*(*))())KERNEL_JMPTAB_BASE;

    jmptab[CONSOLE_PUTSTR]  = (long (*)())port_write;
    jmptab[CONSOLE_PUTCHAR] = (long (*)())port_write_ch;
    jmptab[CONSOLE_GETCHAR] = (long (*)())port_read_ch;
    jmptab[SD_READ]         = (long (*)())sd_read;
    jmptab[SD_WRITE]        = (long (*)())sd_write;
    jmptab[QEMU_LOGGING]    = (long (*)())qemu_logging;
    jmptab[SET_TIMER]       = (long (*)())set_timer;
    jmptab[READ_FDT]        = (long (*)())read_fdt;
    jmptab[MOVE_CURSOR]     = (long (*)())screen_move_cursor;
    jmptab[PRINT]           = (long (*)())printk;
    jmptab[YIELD]           = (long (*)())do_scheduler;
    jmptab[MUTEX_INIT]      = (long (*)())do_mutex_lock_init;
    jmptab[MUTEX_ACQ]       = (long (*)())do_mutex_lock_acquire;
    jmptab[MUTEX_RELEASE]   = (long (*)())do_mutex_lock_release;

    // TODO: [p2-task1] (S-core) initialize system call table.
    jmptab[WRITE]           = (long (*)())screen_write;
    jmptab[REFLUSH]         = (long (*)())screen_reflush;

}

static int init_task_info(const task_info_t *boot_tasks,
                          unsigned long boot_tasknum,
                          unsigned long boot_app_base)
{
    const uintptr_t buffer_start = 0x50400000;
    const uintptr_t buffer_end = buffer_start + 3 * SECTOR_SIZE;
    uintptr_t table_addr = (uintptr_t)boot_tasks;

    // 必须先检查数量，之后才能计算复制长度
    if (boot_tasknum > TASK_MAXNUM) {
        bios_putstr("Invalid task count.\n\r");
        return 0;
    }

    // 有效表地址应落在暂存区的第一个扇区内
    if (table_addr < buffer_start ||
        table_addr >= buffer_start + SECTOR_SIZE) {
        bios_putstr("Invalid App Info address.\n\r");
        return 0;
    }

    uint32_t info_size =
        (uint32_t)boot_tasknum * sizeof(task_info_t);

    // 地址范围检查通过后，再做减法检查容量
    if (info_size > buffer_end - table_addr) {
        bios_putstr("App Info is too large.\n\r");
        return 0;
    }

    // head.S 已完成 BSS 清零，现在可以写入 tasks[]
    // 使用字节复制，不要求 boot_tasks 自然对齐
    memcpy((uint8_t *)tasks,
           (const uint8_t *)boot_tasks,
           info_size);

    tasknum = (unsigned int)boot_tasknum;
    app_base_sector = (uint32_t)boot_app_base;

    return 1;
}

/************************************************************/
static void init_pcb_stack(
    ptr_t kernel_stack, ptr_t user_stack, ptr_t entry_point,
    pcb_t *pcb)
{
     /* TODO: [p2-task3] initialization of registers on kernel stack
      * HINT: sp, ra, sepc, sstatus
      * NOTE: To run the task in user mode, you should set corresponding bits
      *     of sstatus(SPP, SPIE, etc.).
      */
    regs_context_t *pt_regs =
        (regs_context_t *)(kernel_stack - sizeof(regs_context_t));
    
    memset(pt_regs,0,sizeof(*pt_regs));
    pt_regs->regs[2]=user_stack;
    pt_regs->sepc=entry_point;
    pt_regs->sstatus=SR_SPIE;



    /* TODO: [p2-task1] set sp to simulate just returning from switch_to
     * NOTE: you should prepare a stack, and push some values to
     * simulate a callee-saved context.
     */
    switchto_context_t *pt_switchto =
        (switchto_context_t *)((ptr_t)pt_regs - sizeof(switchto_context_t));
    memset(pt_switchto,0,sizeof(*pt_switchto));
    pt_switchto -> regs[0] = (reg_t)ret_from_exception;
    pt_switchto->regs[1] = (ptr_t)pt_switchto;
    pcb->kernel_sp = (ptr_t)pt_switchto;
    pcb->user_sp = user_stack;

}

static void init_pcb(void)
{
    /* TODO: [p2-task1] load needed tasks and init their corresponding PCB */
    pid0_pcb.pid = 0;
    pid0_pcb.kernel_sp = INIT_KERNEL_STACK;
    pid0_pcb.user_sp = INIT_USER_STACK;
    pid0_pcb.status=TASK_RUNNING;
    for (int i=0;i<tasknum;i++){
        /*
        if(strcmp(tasks[i].name,"fly")!=0&&
           strcmp(tasks[i].name,"lock1")!=0&&
           strcmp(tasks[i].name,"lock2")!=0&&
           strcmp(tasks[i].name,"print1")!=0&&
           strcmp(tasks[i].name,"print2")!=0&&
           strcmp(tasks[i].name,"sleep")!=0&&
           strcmp(tasks[i].name,"timer")!=0){
            continue;
        }
       */
        if(strcmp(tasks[i].name,"fly1")!=0&&
           strcmp(tasks[i].name,"fly2")!=0&&
           strcmp(tasks[i].name,"fly3")!=0&&
           strcmp(tasks[i].name,"fly4")!=0&&
           strcmp(tasks[i].name,"fly5")!=0){
            continue;
        }
        ptr_t entry_point=load_task_img(tasks[i].name);
        if (entry_point == 0) {
            bios_putstr("Failed to load application.\n\r");
            continue;
        }
        pcb[i].pid = i+1;
        ptr_t kernel_sp = allocKernelPage(1)+PAGE_SIZE;
        ptr_t user_sp = allocUserPage(1)+PAGE_SIZE;
        pcb[i].status = TASK_READY;
        pcb[i].cursor_x = 0;
        pcb[i].cursor_y = 0;
        pcb[i].wakeup_time = 0;
        pcb[i].workload = -1;
        pcb[i].round_steps = 0;
        pcb[i].total_ticks = 0;
        pcb[i].period_ticks = 0;
        pcb[i].step_cost = 0;
        pcb[i].vruntime = 0;
        pcb[i].sched_weight = 16;
        list_add_tail(&pcb[i].list, &ready_queue);
        init_pcb_stack(kernel_sp,user_sp,entry_point,&pcb[i]);
    }
    

    /* TODO: [p2-task1] remember to initialize 'current_running' */
    current_running = &pid0_pcb;

}



static void init_syscall(void)
{
    // TODO: [p2-task3] initialize system call table.
    for (int i=0;i<NUM_SYSCALLS;i++){
        syscall[i] = 0;
    }
    syscall[SYSCALL_YIELD] = (long(*)())do_scheduler;
    syscall[SYSCALL_SLEEP] = (long(*)())do_sleep;
    syscall[SYSCALL_WRITE] = (long(*)())screen_write;
    syscall[SYSCALL_CURSOR] = (long(*)())screen_move_cursor;
    syscall[SYSCALL_REFLUSH] = (long(*)())screen_reflush;
    syscall[SYSCALL_GET_TIMEBASE] = (long(*)())get_time_base;
    syscall[SYSCALL_GET_TICK] = (long(*)())get_ticks;
    syscall[SYSCALL_LOCK_INIT] = (long(*)())do_mutex_lock_init;
    syscall[SYSCALL_LOCK_ACQ] = (long(*)())do_mutex_lock_acquire;
    syscall[SYSCALL_LOCK_RELEASE] = (long(*)())do_mutex_lock_release;
    syscall[SYSCALL_SET_SCHE_WORKLOAD] = (long(*)())do_set_sche_workload;
}
/************************************************************/

int main(const task_info_t *boot_tasks,unsigned long boot_tasknum,unsigned long boot_app_base)
{
    // Init jump table provided by kernel and bios(ΦωΦ)
    init_jmptab();

    // Init task information (〃'▽'〃)
    init_task_info(boot_tasks,boot_tasknum,boot_app_base);

    // Init Process Control Blocks |•'-'•) ✧
    init_pcb();
    printk("> [INIT] PCB initialization succeeded.\n");

    // Read CPU frequency (｡•ᴗ-)_
    time_base = bios_read_fdt(TIMEBASE);

    // Init lock mechanism o(´^｀)o
    init_locks();
    printk("> [INIT] Lock mechanism initialization succeeded.\n");

    // Init interrupt (^_^)
    init_exception();
    printk("> [INIT] Interrupt processing initialization succeeded.\n");

    // Init system call table (0_0)
    init_syscall();
    printk("> [INIT] System call initialized successfully.\n");

    // Init screen (QAQ)
    init_screen();
    printk("> [INIT] SCREEN initialization succeeded.\n");

    // TODO: [p2-task4] Setup timer interrupt and enable all interrupt globally
    // NOTE: The function of sstatus.sie is different from sie's
    bios_set_timer(get_ticks() + TIMER_INTERVAL);


    // Task loading and context setup belong in init_pcb().

    // Infinite while loop, where CPU stays in a low-power state (QAQQQQQQQQQQQ)
    while (1)
    {
        // If you do non-preemptive scheduling, it's used to surrender control
        //do_scheduler();

        // If you do preemptive scheduling, they're used to enable CSR_SIE and wfi
        enable_preempt();
        asm volatile("wfi");
    }

    return 0;
}
