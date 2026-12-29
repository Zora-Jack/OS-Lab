#include <os/net.h>
#include <common.h>
#include <asm.h>
#include <asm/unistd.h>
#include <os/loader.h>
#include <os/fs.h>
#include <os/irq.h>
#include <os/sched.h>
#include <os/lock.h>
#include <os/kernel.h>
#include <os/task.h>
#include <os/string.h>
#include <os/mm.h>
#include <os/time.h>
#include <os/smp.h>
#include <sys/syscall.h>
#include <screen.h>
#include <printk.h>
#include <assert.h>
#include <type.h>
#include <csr.h>

// 原工作量加权调度算法，暂时停用，保留供参考。
// #define VRUNTIME_SCALE (1ULL << 20)
#define EXEC_MAX_ARGC       16
#define MAX_EXTRA_THREADS   16
#define EXEC_ARG_AREA_SIZE  1024

pcb_t pcb[MAX_PROCESSES];
tcb_t thread_pool[MAX_EXTRA_THREADS];
pcb_t idle_pcb[NR_CPUS];
const ptr_t pid0_stack = INIT_KERNEL_STACK + PAGE_SIZE;
pcb_t pid0_pcb = {
    .pid = 0,
    .main_thread = {pid0_stack,pid0_stack}
};

LIST_HEAD(ready_queue);
LIST_HEAD(sleep_queue);

/* global process id */
pid_t process_id = 1;
pid_t next_tid   = 1;
// static uint64_t min_vruntime = 0;

static int is_idle_task(const pcb_t *task){
    for (int i=0;i<NR_CPUS;i++){
        if (task==&idle_pcb[i]){
            return 1;
        }
    }
    return 0;
}
// 原工作量加权调度算法，暂时停用，保留供参考。
// static void account_running(pcb_t *task,uint64_t now){
//     if (task==&pid0_pcb){
//         return;
//     }
//     uint64_t elapsed = now-task->period_ticks;
//     uint32_t weight= task->sched_weight;
//     if (weight==0){
//         weight=16;
//     }
//     task->total_ticks+=elapsed;
//     task->vruntime+=elapsed*VRUNTIME_SCALE/weight;
//     task->period_ticks=now;
// }
//
// static pcb_t *pick_next(void)
// {
//     list_node_t *node;
//     uint64_t base = 0;
//
//     /* 找到就绪进程中最小的有效每步开销。 */
//     for (node = ready_queue.next;
//          node != &ready_queue;
//          node = node->next) {
//         pcb_t *task = pcb_from_node(node);
//
//         if (task->step_cost != 0 &&
//             (base == 0 || task->step_cost < base)) {
//             base = task->step_cost;
//         }
//     }
//
//     /* 最小开销对应约 16 的权重，保留一定比例精度。 */
//     uint64_t unit = base / 16;
//     if (unit == 0) {
//         unit = 1;
//     }
//
//     pcb_t *next = NULL;
//
//     for (node = ready_queue.next;
//          node != &ready_queue;
//          node = node->next) {
//         pcb_t *task = pcb_from_node(node);
//         uint64_t weight = 16;
//
//         /* 尚未获得有效测量的进程使用默认权重。 */
//         if (task->step_cost != 0) {
//             weight = task->step_cost / unit;
//
//             if (weight < 1) {
//                 weight = 1;
//             }
//             if (weight > 256) {
//                 weight = 256;
//             }
//         }
//
//         task->sched_weight = (uint32_t)weight;
//
//         if (next == NULL || task->vruntime < next->vruntime) {
//             next = task;
//         }
//     }
//
//     if (next != NULL &&
//         next->vruntime > min_vruntime) {
//         min_vruntime = next->vruntime;
//     }
//     return next;
// }

static int check_exec_args(const char *name,int argc,char *argv[],size_t arg_bytes[EXEC_MAX_ARGC]){
    //名字不存在
    if (name==NULL){
        return 0;
    }    
    //变量数量越界或不存在传入变量
    if (argc<1 || argc > EXEC_MAX_ARGC ||argv==NULL){
        return 0;
    }
    
    size_t used = (argc+1)*sizeof(char*)+15;
    
    
    for (int i=0;i<argc;i++){
        size_t len=0;
        if (argv[i] == NULL) {
            return 0;
        }
        while(argv[i][len]!='\0'){
            len++;
        }
        used+=len+1;
        arg_bytes[i]=len; 
    }       
    //传入变量大小超过推荐内存大小
    if (used>EXEC_ARG_AREA_SIZE){
        return 0;
    }
    return 1;
}
static tcb_t *thread_from_process_node(list_node_t *node)
{
    return (tcb_t *)((char *)node - __builtin_offsetof(tcb_t, process_node));
}

// Switching away already flushes that hart's TLB. Only siblings still running
// in this address space can retain the old translation.
unsigned long other_cpus_in_process(pcb_t *process)
{
    unsigned long mask = 0;
    for (list_node_t *node = process->threads.next; node != &process->threads;
         node = node->next) {
        tcb_t *thread = thread_from_process_node(node);
        if (thread != current_thread && thread->running_cpu >= 0) {
            mask |= 1UL << thread->running_cpu;
        }
    }
    return mask;
}

static void release_tcb_slot(tcb_t *thread){
    list_del(&thread->process_node);
    memset(thread,0,sizeof(*thread));
}

static void reap_exited_processes(void){
    for (int i=0;i<MAX_PROCESSES;i++){
        pcb_t *target = &pcb[i];
        //空闲槽位不回收
        if (target->pid==0){
            continue;
        }
        //未退出的不回收
        if (target->status!=PCB_EXIT){
            continue;
        }
        if (current_thread->process == target || other_cpus_in_process(target)) {
            continue;
        }

        // The page-table teardown frees every remaining user stack exactly once.
        list_node_t *node = target->threads.next;
        while (node != &target->threads) {
            tcb_t *thread = thread_from_process_node(node);
            node = node->next;
            if (thread != &target->main_thread) {
                freeKernelPage(thread->kernel_stack_base);
                release_tcb_slot(thread);
            }
        }
        free_user_pgdir(target->pgdir);
        freeKernelPage(target->main_thread.kernel_stack_base);

        memset(target,0,sizeof(pcb_t));
        target->status=PCB_EXIT;
        list_init(&target->main_thread.sched_node);
        list_init(&target->waitpid_queue);
    }
}
static void init_thread_stack(
    ptr_t kernel_stack, ptr_t user_stack, ptr_t entry_point,
    tcb_t *thread,reg_t arg0,reg_t arg1)
{
    regs_context_t *pt_regs =
        (regs_context_t *)(kernel_stack - sizeof(regs_context_t));
    
    memset(pt_regs,0,sizeof(*pt_regs));
    pt_regs->regs[2]=user_stack;
    pt_regs->regs[10]=arg0;//a0
    pt_regs->regs[11]=arg1;//a1
    pt_regs->sepc=entry_point;
    pt_regs->sstatus=SR_SPIE;

    switchto_context_t *pt_switchto =
        (switchto_context_t *)((ptr_t)pt_regs - sizeof(switchto_context_t));
    memset(pt_switchto,0,sizeof(*pt_switchto));
    pt_switchto->regs[0] = (reg_t)ret_from_exception;
    pt_switchto->regs[1] = (ptr_t)pt_switchto;
    thread->kernel_sp = (ptr_t)pt_switchto;
    thread->user_sp = user_stack;
    thread->cursor_x = 0;
    thread->cursor_y = 0;

}

static pid_t init_pcb(char *name, int argc, char *argv[], uint32_t mask)
{
    /* 先检查参数和程序名，避免为无效请求分配页。 */
    size_t arg_bytes[EXEC_MAX_ARGC];
    if (!check_exec_args(name, argc, argv, arg_bytes)) {
        return 0;
    }
    reap_exited_processes();

    unsigned int task_id = 0;
    while (task_id < tasknum && strcmp(tasks[task_id].name, name) != 0) {
        ++task_id;
    }
    if (task_id == tasknum) {
        return 0;
    }

    /* 先确认有空槽，等初始现场准备好后再分配 PID。 */
    pcb_t *new_pcb = NULL;
    for (int slot = 0; slot < MAX_PROCESSES; ++slot) {
        if (pcb[slot].pid == 0) {
            new_pcb = &pcb[slot];
            break;
        }
    }
    if (new_pcb == NULL) {
        bios_putstr("Failed to create process.\n\r");
        return 0;
    }

    /* 程序页和用户栈都归进程页表管理，先建立地址空间。 */
    uintptr_t pgdir = allocKernelPage(1);
    if (pgdir == 0) {
        return 0;
    }
    share_pgtable(pgdir, pa2kva(PGDIR_PA));
    ptr_t entry_point = load_task_img(tasks[task_id].name, pgdir);
    if (entry_point == 0) {
        bios_putstr("Failed to load application.\n\r");
        goto release_pgdir;
    }

    ptr_t kernel_stack_base = allocKernelPage(1);
    if (kernel_stack_base == 0) {
        goto release_pgdir;
    }
    uintptr_t stack_va = USER_STACK_ADDR - PAGE_SIZE;
    uintptr_t stack_kva = alloc_page_helper(stack_va, pgdir);
    if (stack_kva == 0) {
        freeKernelPage(kernel_stack_base);
        goto release_pgdir;
    }

    /* 同一页内用 KVA 写参数，用用户 VA 填写 argv 和初始 sp。 */
    size_t off = PAGE_SIZE - (argc + 1) * sizeof(char *);
    char **argv_kva = (char **)(stack_kva + off);
    uintptr_t argv_va = stack_va + off;
    argv_kva[argc] = NULL;
    for (int i = 0; i < argc; ++i) {
        size_t bytes = arg_bytes[i] + 1;
        off -= bytes;
        memcpy((void *)(stack_kva + off), argv[i], bytes);
        argv_kva[i] = (char *)(stack_va + off);
    }
    ptr_t user_sp = ROUNDDOWN(stack_va + off, 16);

    /* 所有分配均已成功，现在把资源和初始运行状态交给 PCB。 */
    new_pcb->pgdir = pgdir;
    new_pcb->main_thread.kernel_stack_base = kernel_stack_base;
    new_pcb->main_thread.user_stack_va = stack_va;
    new_pcb->affinity_mask = mask;
    new_pcb->main_thread.running_cpu = -1;
    new_pcb->main_thread.wakeup_time = 0;
    new_pcb->workload = -1;
    new_pcb->round_steps = 0;
    new_pcb->total_ticks = 0;
    new_pcb->period_ticks = 0;
    new_pcb->step_cost = 0;
    new_pcb->vruntime = 0;
    new_pcb->sched_weight = 16;
    new_pcb->kill_pending = 0;
    new_pcb->cwd_ino = current_thread->process->cwd_ino;
    list_init(&new_pcb->waitpid_queue);
    init_thread_stack(kernel_stack_base + PAGE_SIZE, user_sp, entry_point,
                   &new_pcb->main_thread, (reg_t)argc, (reg_t)argv_va);

    /* 最后入队，让调度器只能看到已经准备好的进程。 */
    new_pcb->pid = process_id++;
    new_pcb->main_thread.process = new_pcb;
    new_pcb->main_thread.tid = 0;

    list_init(&new_pcb->threads);
    list_init(&new_pcb->main_thread.process_node);
    list_add_tail(&new_pcb->main_thread.process_node,&new_pcb->threads);

    list_init(&new_pcb->main_thread.sched_node);
    new_pcb->status = PCB_ALIVE;
    new_pcb->main_thread.status = TASK_READY;
    list_add_tail(&new_pcb->main_thread.sched_node, &ready_queue);
    return new_pcb->pid;

release_pgdir:
    free_user_pgdir(pgdir);
    return 0;
}

bool process_uses_directory(uint32_t ino)
{
    for (int i = 0; i < MAX_PROCESSES; ++i) {
        if (pcb[i].pid > 0 && pcb[i].status == PCB_ALIVE && pcb[i].cwd_ino == ino) {
            return true;
        }
    }
    return false;
}

static void terminate_process(pcb_t *target)
{
    target->kill_pending = 1;
    for (list_node_t *node = target->threads.next; node != &target->threads;
         node = node->next) {
        tcb_t *thread = thread_from_process_node(node);
        if (thread->status == TASK_READY || thread->status == TASK_BLOCKED) {
            list_del(&thread->sched_node);
        }
        // A remote running thread stops at its own trap or syscall boundary.
        if (thread->running_cpu < 0 || thread == current_thread) {
            thread->status = TASK_EXITED;
        }
    }

    if (other_cpus_in_process(target)) {
        return;
    }
    // The last running thread switches away under the kernel lock before
    // another hart can resume a waiter or reap its stack and page table.
    target->status = PCB_EXIT;
    release_process_locks(target->pid);
    fs_close_all_for_process(target->pid);
    while (!list_empty(&target->waitpid_queue)) {
        do_unblock(target->waitpid_queue.next);
    }
}

static tcb_t *pick_next_for_cpu(unsigned long cpu_id){
    list_node_t *node;

    for (node=ready_queue.next;node!=&ready_queue;node=node->next){
        tcb_t *thread = tcb_from_node(node);
        pcb_t *task = thread->process;
        if (task->affinity_mask & (1U<<cpu_id)){
            return thread;
        }
    }
    return NULL;
}
void do_scheduler(void)
{
    // TODO: [p2-task3] Check sleep queue to wake up PCBs
    reap_exited_processes();
    
    // 原加权调度的运行时间记账。
    // uint64_t now=get_ticks();
    // account_running(prev,now);
    check_sleeping();

    /************************************************************/
    /************************************************************/

    // TODO: [p2-task1] Modify the current_running pointer.
    unsigned long cpu_id=get_current_cpu_id();
    assert(cpu_id < NR_CPUS);
    tcb_t *prev=current_thread;
    tcb_t *next;


    if(!is_idle_task(prev->process) && prev->status==TASK_RUNNING){
        //加入队列
        prev->status=TASK_READY;
        list_add_tail(&prev->sched_node, &ready_queue);
    }
    prev->running_cpu=-1;
    /* Give hart 0's idle loop a turn when writeback is due, even under load. */
    next = (cpu_id == 0 && fs_writeback_due()) ? NULL : pick_next_for_cpu(cpu_id);
    //next=pick_next();

    if (next==NULL){
        next=&idle_pcb[cpu_id].main_thread;
    }
    else{
        list_del(&next->sched_node);
    }
    next->status = TASK_RUNNING;
    next->running_cpu = (int)cpu_id;
    // next->period_ticks=get_ticks();
    
    // TODO: [p2-task1] switch_to current_running
    if (prev!=next){
        uintptr_t root_pa = kva2pa(next->process->pgdir);
        unsigned long root_ppn = root_pa >> NORMAL_PAGE_SHIFT;
        set_satp(SATP_MODE_SV39,0,root_ppn);
        local_flush_tlb_all();
        switch_to(prev,next);
    }
    
}

void do_sleep(uint32_t sleep_time)
{
    // TODO: [p2-task3] sleep(seconds)
    // NOTE: you can assume: 1 second = 1 `timebase` ticks
    // 1. block the current_running
    // 2. set the wake up time for the blocked task
    // 3. reschedule because the current_running is blocked.
    current_thread->wakeup_time=get_timer()+sleep_time;
    do_block(&current_thread->sched_node,&sleep_queue);
}

void do_block(list_node_t *node, list_head *queue)
{
    // TODO: [p2-task2] block the pcb task into the block queue
    tcb_t *thread = tcb_from_node(node);
    list_add_tail(node,queue);
    thread->status=TASK_BLOCKED;
    do_scheduler();
}

void do_unblock(list_node_t *node)
{
    // TODO: [p2-task2] unblock the `pcb` from the block queue
    tcb_t *thread = tcb_from_node(node);
    // 原加权调度的唤醒补偿，轮转调度不使用。
    // if (pcb->vruntime < min_vruntime) {
    //     pcb->vruntime = min_vruntime;
    // }
    thread->status=TASK_READY;
    list_del(node);
    list_add_tail(node,&ready_queue);
}

long do_set_sche_workload(int workload)
{
     if (workload <= 0) {
        return -1;
    }
    pcb_t *task = current_thread->process;
    // 保留 workload 接口和参数检查；轮转调度不使用以下旧统计。
    // uint64_t now = get_ticks();
    // account_running(task,now);
    // if (task->workload<0){
    //     task->round_steps = workload;
    //     task->total_ticks = 0;
    // }
    // else if (task->workload == 1 && workload > 1 ){
    //     uint64_t cost = task->total_ticks / (uint64_t)task->round_steps;
    //     if (cost == 0) {
    //         cost = 1;
    //     }
    //     /* 首次直接采用样本，之后按旧值 3/4、新值 1/4 平滑。 */
    //     if (task->step_cost == 0) {
    //         task->step_cost = cost;
    //     } else {
    //         task->step_cost = (3 * task->step_cost + cost) / 4;
    //     }
    //     task->round_steps = workload;
    //     task->total_ticks = 0;
    // }
    // else if(workload>=task->workload){
    //     task->round_steps = workload;
    //     task->total_ticks = 0;
    // }
    task->workload=workload;
    return 0;
}

void do_process_show(void){
#ifdef TXQE_TEST
    net_show_stats();
#endif
    printk("PID   STATUS   MASK   CPU\n");
    for (int i=0;i<MAX_PROCESSES;i++){
        
        if (pcb[i].pid <= 0 || pcb[i].status == PCB_EXIT) {
            continue;
        }
        if (pcb[i].main_thread.status == TASK_RUNNING) {
            printk("%d   %d   0x%x   %d\n",
            pcb[i].pid,
            pcb[i].main_thread.status,
            pcb[i].affinity_mask,
            pcb[i].main_thread.running_cpu);
        } else {
            printk("%d   %d   0x%x   -\n",
            pcb[i].pid,
            pcb[i].main_thread.status,
            pcb[i].affinity_mask);
        }
    }
}

int do_kill(pid_t pid){
    if (pid<=0){
        return 0;
    }
    pcb_t *target=NULL;
    for (int i=0;i<MAX_PROCESSES;i++){
        if (pcb[i].pid==pid && pcb[i].status!=PCB_EXIT){
            target = &pcb[i];
            break;
        }
    }
    if (target==NULL){
        return 0;
    }
    if (target == current_thread->process) {
        do_exit();
    }
    terminate_process(target);
    return 1;
}
int do_waitpid(pid_t pid){
    if (pid<=0 || pid==current_thread->process->pid){
        return 0;
    }
    pcb_t *target=NULL;
    for (int i=0;i<MAX_PROCESSES;i++){
        if (pcb[i].pid==pid && pcb[i].status!=PCB_EXIT){
            target = &pcb[i];
            break;
        }
    }
    if (target==NULL){
        return 0;
    }
    do_block(&current_thread->sched_node,&target->waitpid_queue);

    return pid;
}
pid_t do_exec(char *name, int argc, char *argv[]){
    uint32_t mask;
    //继承父进程的mask
    if (is_idle_task(current_thread->process)){
        mask=CPU_MASK_ALL;
    }
    else{
        mask=current_thread->process->affinity_mask;
    }
    return init_pcb(name,argc,argv,mask);
}
pid_t do_exec_affinity(char *name,int argc,char *argv[],uint32_t mask){
    if (mask==0||(mask & ~CPU_MASK_ALL)!=0){
        return 0;
    }
    return init_pcb(name,argc,argv,mask);
}

int do_set_affinity(pid_t pid,uint32_t mask){
    if (pid<=0 || mask == 0 ||
    (mask & ~CPU_MASK_ALL) != 0){
        return 0;
    }
    pcb_t *target=NULL;
    for (int i=0;i<MAX_PROCESSES;i++){
        if (pcb[i].pid==pid && pcb[i].status!=PCB_EXIT){
            target = &pcb[i];
            break;
        }
    }
    if (target==NULL){
        return 0;
    }
    target->affinity_mask=mask;
    if (target==current_thread->process){
        unsigned long cpu_id=get_current_cpu_id();
        if ((mask &(1U<<cpu_id))==0){
            do_scheduler();
        }
    }
    return 1;
}
void do_exit(void){
    terminate_process(current_thread->process);
    do_scheduler();
    assert(0);
}
pid_t do_getpid(){
    return current_thread->process->pid;
}

tcb_t *alloc_extra_tcb(pcb_t *process){
    for (int i=0;i<MAX_EXTRA_THREADS;i++){
        tcb_t *thread = &thread_pool[i];

        if (thread->process!=NULL){
            continue;
        }

        thread->process=process;
        thread->tid = next_tid++;
        thread->status = TASK_NEW;
        thread->running_cpu = -1;
        list_init(&thread->sched_node);
        list_init(&thread->join_queue);
        list_init(&thread->process_node);
        list_add_tail(&thread->process_node,&process->threads);
        return thread;
    }
    return NULL;

}

tcb_t *prepare_extra_thread(pcb_t *process){
    tcb_t *thread = alloc_extra_tcb(process);
    if (thread==NULL){
        return NULL;
    }
    uintptr_t slot = (uintptr_t)(thread-thread_pool);
    uintptr_t user_stack_va = USER_STACK_ADDR - (slot+2)*PAGE_SIZE;

    ptr_t kernel_stack_base = allocKernelPage(1);
    if (kernel_stack_base==0){
        release_tcb_slot(thread);
        return NULL;
    }
    if (alloc_new_user_page(user_stack_va,process->pgdir)==0){
        freeKernelPage(kernel_stack_base);
        release_tcb_slot(thread);
        return NULL;
    }

    thread->kernel_stack_base=kernel_stack_base;
    thread->user_stack_va = user_stack_va;
    return thread;
}

void do_thread_exit(void)
{
    if (current_thread == &current_thread->process->main_thread) {
        do_exit();
    }
    current_thread->status = TASK_EXITED;
    if (!list_empty(&current_thread->join_queue)) {
        do_unblock(current_thread->join_queue.next);
    }
    do_scheduler();
    assert(0);
}

int do_thread_join(pid_t tid)
{
    pcb_t *process = current_thread->process;
    if (tid <= 0 || tid == current_thread->tid) {
        return -1;
    }

    for (list_node_t *node = process->threads.next; node != &process->threads;
         node = node->next) {
        tcb_t *target = thread_from_process_node(node);
        if (target->tid != tid) {
            continue;
        }
        if (target->join_claimed) {
            return -1;
        }
        target->join_claimed = true;
        if (target->status != TASK_EXITED) {
            do_block(&current_thread->sched_node, &target->join_queue);
        }
        // The kernel lock is handed over after the exiting thread switches stacks.
        assert(target->status == TASK_EXITED && target->running_cpu == -1);
        free_thread_stack_page(target->user_stack_va, process->pgdir,
                               other_cpus_in_process(process));
        freeKernelPage(target->kernel_stack_base);
        release_tcb_slot(target);
        return 0;
    }
    return -1;
}

long do_thread_create(uintptr_t fn, uintptr_t entry, uintptr_t arg)
{
    if (fn == 0 || entry == 0) {
        return -1;
    }

    tcb_t *thread = prepare_extra_thread(current_thread->process);
    if (thread == NULL) {
        return -1;
    }
    init_thread_stack(thread->kernel_stack_base+PAGE_SIZE,thread->user_stack_va+PAGE_SIZE,entry,thread,(reg_t)fn,(reg_t)arg);
    thread->status=TASK_READY;
    list_add_tail(&thread->sched_node,&ready_queue);
    return thread->tid;
}
