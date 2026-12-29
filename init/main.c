/* * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * *  * * * * * * * * * * *
 *            Copyright (C) 2018 Institute of Computing Technology, CAS
 *               Author : Han Shukai (email : hanshukai@ict.ac.cn)
 * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * *  * * * * * * * * * * *
 *         The kernel's entry, where most of the initialization work is done.
 * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * *  * * * * * * * * * * *
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy of this
 * software and associated documentation files (the "Software"), to deal in the Software
 * without restriction, including without limitation the rights to use, copy, modify,
 * merge, publish, distribute, sublicense, and/or sell copies of the Software, and to permit
 * persons to whom the Software is furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 *
 * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * *  * * * * * * * * * * */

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
#include <os/smp.h>
#include <os/ioremap.h>
#include <os/net.h>
#include <os/fs.h>
#include <e1000.h>
#include <sys/syscall.h>
#include <screen.h>
#include <printk.h>
#include <assert.h>
#include <type.h>
#include <csr.h>
#include <plic.h>

extern void ret_from_exception();

// Task info array
task_info_t tasks[TASK_MAXNUM];
unsigned int tasknum;
uint32_t app_base_sector;
static unsigned int vm_ready_flag;//0:主核等待1:从核使用高地址2:主核撤离恒等映射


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

static void init_idle_pcb(unsigned long hartid){
    assert(hartid  < NR_CPUS);

    pcb_t *idle = &idle_pcb[hartid];

    ptr_t stack_top = INIT_KERNEL_STACK+hartid*PAGE_SIZE;
    memset(idle,0,sizeof(*idle));

    idle->pid = 0;
    idle->status=PCB_ALIVE;
    idle->main_thread.status=TASK_RUNNING;
    idle->main_thread.kernel_sp=stack_top;
    idle->main_thread.process=idle;
    idle->affinity_mask=1U<<hartid;
    idle->main_thread.running_cpu=(int)hartid;
    idle->pgdir=pa2kva(PGDIR_PA);

    list_init(&idle->threads);
    list_init(&idle->main_thread.process_node);
    list_add_tail(&idle->main_thread.process_node,&idle->threads);
    list_init(&idle->main_thread.sched_node);
    list_init(&idle->waitpid_queue);

    current_thread=&idle->main_thread;
}

/************************************************************/

static void init_pcb(void)
{
    /* TODO: [p2-task1] load needed tasks and init their corresponding PCB */
    char *argv[]={"shell",NULL};
    init_barriers();
    init_conditions();
    init_semaphores();
    init_mbox();
    do_exec("shell",1,argv);

}



static void init_syscall(void)
{
    // TODO: [p2-task3] initialize system call table.
    for (int i=0;i<NUM_SYSCALLS;i++){
        syscall[i] = 0;
    }
    syscall[SYSCALL_YIELD] = (long(*)())do_scheduler;
    syscall[SYSCALL_SLEEP] = (long(*)())do_sleep;
    syscall[SYSCALL_SCREEN_WRITE] = (long(*)())screen_write;
    syscall[SYSCALL_CURSOR] = (long(*)())screen_move_cursor;
    syscall[SYSCALL_REFLUSH] = (long(*)())screen_reflush;
    syscall[SYSCALL_GET_TIMEBASE] = (long(*)())get_time_base;
    syscall[SYSCALL_GET_TICK] = (long(*)())get_ticks;
    syscall[SYSCALL_LOCK_INIT] = (long(*)())do_mutex_lock_init;
    syscall[SYSCALL_LOCK_ACQ] = (long(*)())do_mutex_lock_acquire;
    syscall[SYSCALL_LOCK_RELEASE] = (long(*)())do_mutex_lock_release;
    syscall[SYSCALL_SET_SCHE_WORKLOAD] = (long(*)())do_set_sche_workload;
    syscall[SYSCALL_READCH] = (long(*)())bios_getchar;
    syscall[SYSCALL_PS] = (long(*)())do_process_show;
    syscall[SYSCALL_EXEC] = (long(*)())do_exec;
    syscall[SYSCALL_EXIT] = (long(*)())do_exit;
    syscall[SYSCALL_KILL] = (long(*)())do_kill;
    syscall[SYSCALL_WAITPID] = (long(*)())do_waitpid;
    syscall[SYSCALL_GETPID] = (long(*)())do_getpid;
    syscall[SYSCALL_CLEAR] = (long(*)())screen_clear;
    syscall[SYSCALL_BARR_INIT] = (long(*)())do_barrier_init;
    syscall[SYSCALL_BARR_WAIT] = (long(*)())do_barrier_wait;
    syscall[SYSCALL_BARR_DESTROY] = (long(*)())do_barrier_destroy;

    syscall[SYSCALL_COND_INIT] = (long(*)())do_condition_init;
    syscall[SYSCALL_COND_WAIT] = (long(*)())do_condition_wait;
    syscall[SYSCALL_COND_SIGNAL] = (long(*)())do_condition_signal;
    syscall[SYSCALL_COND_BROADCAST] = (long(*)())do_condition_broadcast;
    syscall[SYSCALL_COND_DESTROY] = (long(*)())do_condition_destroy;

    syscall[SYSCALL_SEMA_INIT] = (long(*)())do_semaphore_init;
    syscall[SYSCALL_SEMA_UP] = (long(*)())do_semaphore_up;
    syscall[SYSCALL_SEMA_DOWN] = (long(*)())do_semaphore_down;
    syscall[SYSCALL_SEMA_DESTROY] = (long(*)())do_semaphore_destroy;

    syscall[SYSCALL_MBOX_OPEN] = (long(*)())do_mbox_open;
    syscall[SYSCALL_MBOX_CLOSE] = (long(*)())do_mbox_close;
    syscall[SYSCALL_MBOX_SEND] = (long(*)())do_mbox_send;
    syscall[SYSCALL_MBOX_RECV] = (long(*)())do_mbox_recv;

    syscall[SYSCALL_EXEC_AFFINITY] = (long(*)())do_exec_affinity;
    syscall[SYSCALL_SET_AFFINITY] = (long(*)())do_set_affinity;
    syscall[SYSCALL_THREAD_CREATE] = (long(*)())do_thread_create;
    syscall[SYSCALL_THREAD_JOIN] = (long(*)())do_thread_join;
    syscall[SYSCALL_THREAD_EXIT] = (long(*)())do_thread_exit;
    syscall[SYSCALL_SHM_GET] = (long(*)())shm_page_get;
    syscall[SYSCALL_SHM_DT] = (long(*)())shm_page_dt;
    syscall[SYSCALL_NET_SEND] = (long(*)())do_net_send;
    syscall[SYSCALL_NET_RECV] = (long(*)())do_net_recv;
    syscall[SYSCALL_NET_BAM] = (long(*)())do_net_bam;

    /* Project 6: File System */
    syscall[SYSCALL_FS_MKFS]   = (long(*)())do_mkfs;
    syscall[SYSCALL_FS_STATFS] = (long(*)())do_statfs;
    syscall[SYSCALL_FS_CD]     = (long(*)())do_cd;
    syscall[SYSCALL_FS_MKDIR]  = (long(*)())do_mkdir;
    syscall[SYSCALL_FS_RMDIR]  = (long(*)())do_rmdir;
    syscall[SYSCALL_FS_LS]     = (long(*)())do_ls;
    syscall[SYSCALL_FS_TOUCH]  = (long(*)())do_touch;
    syscall[SYSCALL_FS_CAT]    = (long(*)())do_cat;
    syscall[SYSCALL_FS_OPEN]   = (long(*)())do_fopen;
    syscall[SYSCALL_FS_READ]   = (long(*)())do_fread;
    syscall[SYSCALL_FS_WRITE]  = (long(*)())do_fwrite;
    syscall[SYSCALL_FS_CLOSE]  = (long(*)())do_fclose;
    syscall[SYSCALL_FS_LN]     = (long(*)())do_ln;
    syscall[SYSCALL_FS_RM]     = (long(*)())do_rm;
    syscall[SYSCALL_VM_APPLY]  = (long(*)())do_vm_apply;
    syscall[SYSCALL_FS_LSEEK]  = (long(*)())do_lseek;
}
/************************************************************/

int main(const task_info_t *boot_tasks,unsigned long boot_tasknum,
    unsigned long boot_app_base,unsigned long hartid)
{
    if (hartid!=0){
        asm volatile("fence" ::: "memory");
    }
    init_idle_pcb(hartid);

    
    if (hartid==0){
        smp_init();
        // Init jump table provided by kernel and bios(ΦωΦ)
        init_jmptab();

        // Init task infomation (〃'▽'〃)
        init_task_info(boot_tasks,boot_tasknum,boot_app_base);

        init_swap();

        // Init Process Control Blocks |•'-'•) ✧
        //init_pcb();
        //printk("> [INIT] PCB initialization succeeded.\n");

        // Read CPU frequency (｡•ᴗ-)_
        time_base = bios_read_fdt(TIMEBASE);

        uintptr_t eth_pa = bios_read_fdt(ETHERNET_ADDR);
        uintptr_t plic_pa = bios_read_fdt(PLIC_ADDR);
        uint32_t nr_irqs = (uint32_t)bios_read_fdt(NR_IRQS);
        uintptr_t plic_addr = plic_pa ? (uintptr_t)ioremap(plic_pa, 0x4000 * NORMAL_PAGE_SIZE) : 0;
        e1000 = eth_pa ? ioremap(eth_pa, 8 * NORMAL_PAGE_SIZE) : NULL;
        printk("> [INIT] E1000 PA %lx, PLIC VA %lx, IRQs %u.\n", eth_pa, plic_addr, nr_irqs);

        // Init lock mechanism o(´^｀)o
        init_locks();
        printk("> [INIT] Lock mechanism initialization succeeded.\n");

        // Init interrupt (^_^)
        init_exception();
        printk("> [INIT] Interrupt processing initialization succeeded.\n");

        plic_init(plic_addr,nr_irqs);
        if (e1000){
            uint32_t ret = e1000_read_reg(e1000,E1000_ICR);
            if (ret==0xffffffffu){
                e1000=NULL;
            }
            else{
                e1000_init();
            }
        }
        

        // Init system call table (0_0)
        init_syscall();
        printk("> [INIT] System call initialized successfully.\n");

        // Init screen (QAQ)
        init_screen();
        printk("> [INIT] SCREEN initialization succeeded.\n");

        printk("[SMP] hart %lu initialization finished.\r\n",hartid);
        wakeup_other_hart();
    }
    else{
        setup_exception();
    }


    if (hartid==0){
        while (__atomic_load_n(&vm_ready_flag,__ATOMIC_ACQUIRE)!=1){

        }
        PTE *root = (PTE*)pa2kva(PGDIR_PA);
        root[1]=0;

        if (init_fs() < 0){
            printk("[INIT] Filesystem initialization failed.\n");
        }

        init_pcb();
        __atomic_store_n(&vm_ready_flag,2,__ATOMIC_RELEASE);
    }
    else{
        __atomic_store_n(&vm_ready_flag,1,__ATOMIC_RELEASE);

        while(__atomic_load_n(&vm_ready_flag,__ATOMIC_ACQUIRE)!=2){

        }
    }
    local_flush_tlb_all();
    /*
     * Just start kernel with VM and print this string
     * in the first part of task 1 of project 4.
     * NOTE: if you use SMP, then every CPU core should call
     *  `kernel_brake()` to stop executing!
     */
    printk("> [INIT] CPU #%u has entered kernel with VM!\n",
        (unsigned int)get_current_cpu_id());
    // TODO: [p4-task1 cont.] remove the brake and continue to start user processes.
    
    // TODO: [p2-task4] Setup timer interrupt and enable all interrupt globally
    // NOTE: The function of sstatus.sie is different from sie's
    disable_interrupt();
    lock_kernel();
    bios_set_timer(get_ticks() + TIMER_INTERVAL);
    unlock_kernel();
    
    reg_t sie_mask = SIE_STIE;
    if (hartid==0){
        sie_mask |= SIE_SEIE;
    }

    asm volatile(
        "csrw sie,%0"
        :
        :"r"((reg_t)sie_mask)
        :"memory"
    );
    enable_interrupt();

    // Task loading and context setup belong in init_pcb().

    // Infinite while loop, where CPU stays in a low-power state (QAQQQQQQQQQQQ)
    while (1)
    {
        // If you do non-preemptive scheduling, it's used to surrender control
        //do_scheduler();

        // If you do preemptive scheduling, they're used to enable CSR_SIE and wfi
        //enable_preempt();
        asm volatile("wfi");
        /* Run disk I/O outside timer interrupt handling, serialized with FS calls. */
        if (hartid == 0) {
            disable_interrupt();
            lock_kernel();
            if (fs_writeback_due() && fs_cache_flush_all() < 0) {
                printk("[FS] Periodic writeback failed, will retry\n");
            }
            unlock_kernel();
            enable_interrupt();
        }
    }

    return 0;
}
