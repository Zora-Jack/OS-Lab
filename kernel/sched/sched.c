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
#include <sys/syscall.h>
#include <screen.h>
#include <printk.h>
#include <assert.h>
#include <type.h>
#include <csr.h>

// 原工作量加权调度算法，暂时停用，保留供参考。
// #define VRUNTIME_SCALE (1ULL << 20)
#define EXEC_MAX_ARGC       16
#define EXEC_ARG_AREA_SIZE  1024

pcb_t pcb[NUM_MAX_TASK];
pcb_t idle_pcb[NR_CPUS];
const ptr_t pid0_stack = INIT_KERNEL_STACK + PAGE_SIZE;
pcb_t pid0_pcb = {
    .pid = 0,
    .kernel_sp = (ptr_t)pid0_stack,
    .user_sp = (ptr_t)pid0_stack
};

LIST_HEAD(ready_queue);
LIST_HEAD(sleep_queue);

/* global process id */
pid_t process_id = 1;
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
static void reap_exited_processes(void){
    for (int i=0;i<NUM_MAX_TASK;i++){
        pcb_t *target = &pcb[i];
        //空闲槽位不回收
        if (target->pid==0){
            continue;
        }
        //未退出的不回收
        if (target->status!=TASK_EXITED){
            continue;
        }
        if(current_running==target){
            continue;
        }

        free_user_pgdir(target->pgdir);
        freeKernelPage(target->kernel_stack_base);

        memset(target,0,sizeof(pcb_t));
        target->status=TASK_EXITED;
        list_init(&target->list);
        list_init(&target->wait_list);
    }
}
static void init_pcb_stack(
    ptr_t kernel_stack, ptr_t user_stack, ptr_t entry_point,
    pcb_t *pcb,int argc, char **argv_base)
{
    regs_context_t *pt_regs =
        (regs_context_t *)(kernel_stack - sizeof(regs_context_t));
    
    memset(pt_regs,0,sizeof(*pt_regs));
    pt_regs->regs[2]=user_stack;
    pt_regs->regs[10]=argc;
    pt_regs->regs[11]=(reg_t)argv_base;
    pt_regs->sepc=entry_point;
    pt_regs->sstatus=SR_SPIE;

    switchto_context_t *pt_switchto =
        (switchto_context_t *)((ptr_t)pt_regs - sizeof(switchto_context_t));
    memset(pt_switchto,0,sizeof(*pt_switchto));
    pt_switchto->regs[0] = (reg_t)ret_from_exception;
    pt_switchto->regs[1] = (ptr_t)pt_switchto;
    pcb->kernel_sp = (ptr_t)pt_switchto;
    pcb->user_sp = user_stack;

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
    for (int slot = 0; slot < NUM_MAX_TASK; ++slot) {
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
    new_pcb->kernel_stack_base = kernel_stack_base;
    new_pcb->user_stack_base = stack_kva;
    new_pcb->affinity_mask = mask;
    new_pcb->running_cpu = -1;
    new_pcb->cursor_x = 0;
    new_pcb->cursor_y = 0;
    new_pcb->wakeup_time = 0;
    new_pcb->workload = -1;
    new_pcb->round_steps = 0;
    new_pcb->total_ticks = 0;
    new_pcb->period_ticks = 0;
    new_pcb->step_cost = 0;
    new_pcb->vruntime = 0;
    new_pcb->sched_weight = 16;
    new_pcb->kill_pending = 0;
    list_init(&new_pcb->wait_list);
    init_pcb_stack(kernel_stack_base + PAGE_SIZE, user_sp, entry_point,
                   new_pcb, argc, (char **)argv_va);

    /* 最后入队，让调度器只能看到已经准备好的进程。 */
    new_pcb->pid = process_id++;
    new_pcb->status = TASK_READY;
    list_add_tail(&new_pcb->list, &ready_queue);
    return new_pcb->pid;

release_pgdir:
    free_user_pgdir(pgdir);
    return 0;
}

static void terminate_process(pcb_t *target){
    if (target->status == TASK_READY ||
        target->status == TASK_BLOCKED){
            list_del(&target->list);
    }
    
    target->status=TASK_EXITED;
    
    release_process_locks(target->pid);

    while (!list_empty(&target->wait_list))
    {
        do_unblock(target->wait_list.next);
    }
    
    
}
static pcb_t *pick_next_for_cpu(unsigned long cpu_id){
    list_node_t *node;

    for (node=ready_queue.next;node!=&ready_queue;node=node->next){
        pcb_t *task=pcb_from_node(node);
        if (task->affinity_mask & (1U<<cpu_id)){
            return task;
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
    /* Do not touch this comment. Reserved for future projects. */
    /************************************************************/

    // TODO: [p2-task1] Modify the current_running pointer.
    unsigned long cpu_id=get_current_cpu_id();
    assert(cpu_id < NR_CPUS);
    pcb_t *prev=current_running;
    pcb_t *next;


    if(!is_idle_task(prev) && prev->status==TASK_RUNNING){
        //加入队列
        prev->status=TASK_READY;
        list_add_tail(&prev->list, &ready_queue);
    }
    prev->running_cpu=-1;
    next=pick_next_for_cpu(cpu_id);
    //next=pick_next();

    if (next==NULL){
        next=&idle_pcb[cpu_id];
    }
    else{
        list_del(&next->list);
    }
    next->status = TASK_RUNNING;
    next->running_cpu = (int)cpu_id;
    // next->period_ticks=get_ticks();
    
    // TODO: [p2-task1] switch_to current_running
    if (prev!=next){
        uintptr_t root_pa = kva2pa(next->pgdir);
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
    current_running->wakeup_time=get_timer()+sleep_time;
    do_block(&current_running->list,&sleep_queue);
}

void do_block(list_node_t *pcb_node, list_head *queue)
{
    // TODO: [p2-task2] block the pcb task into the block queue
    list_add_tail(pcb_node,queue);
    pcb_t * pcb=pcb_from_node(pcb_node);
    pcb->status=TASK_BLOCKED;
    do_scheduler();
}

void do_unblock(list_node_t *pcb_node)
{
    // TODO: [p2-task2] unblock the `pcb` from the block queue
    pcb_t * pcb=pcb_from_node(pcb_node);
    // 原加权调度的唤醒补偿，轮转调度不使用。
    // if (pcb->vruntime < min_vruntime) {
    //     pcb->vruntime = min_vruntime;
    // }
    pcb->status=TASK_READY;
    list_del(pcb_node);
    list_add_tail(pcb_node,&ready_queue);
}

long do_set_sche_workload(int workload)
{
     if (workload <= 0) {
        return -1;
    }
    pcb_t *task = current_running;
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
    printk("PID   STATUS   MASK   CPU\n");
    for (int i=0;i<NUM_MAX_TASK;i++){
        
        if (pcb[i].pid <= 0 || pcb[i].status == TASK_EXITED) {
            continue;
        }
        if (pcb[i].status == TASK_RUNNING) {
            printk("%d   %d   0x%x   %d\n",
            pcb[i].pid,
            pcb[i].status,
            pcb[i].affinity_mask,
            pcb[i].running_cpu);
        } else {
            printk("%d   %d   0x%x   -\n",
            pcb[i].pid,
            pcb[i].status,
            pcb[i].affinity_mask);
        }
    }
}

int do_kill(pid_t pid){
    if (pid<=0){
        return 0;
    }
    pcb_t *target=NULL;
    for (int i=0;i<NUM_MAX_TASK;i++){
        if (pcb[i].pid==pid && pcb[i].status!=TASK_EXITED){
            target = &pcb[i];
            break;
        }
    }
    if (target==NULL){
        return 0;
    }
    int kill_self = (target==current_running);
    if (kill_self){
        do_exit();
    }
    else if (target->status==TASK_RUNNING){
        target->kill_pending=1;
        return 1;
    }
    else {
        terminate_process(target);
        return 1;
    }
    return 1;

}
int do_waitpid(pid_t pid){
    if (pid<=0 || pid==current_running->pid){
        return 0;
    }
    pcb_t *target=NULL;
    for (int i=0;i<NUM_MAX_TASK;i++){
        if (pcb[i].pid==pid && pcb[i].status!=TASK_EXITED){
            target = &pcb[i];
            break;
        }
    }
    if (target==NULL){
        return 0;
    }
    do_block(&current_running->list,&target->wait_list);

    return pid;
}
pid_t do_exec(char *name, int argc, char *argv[]){
    uint32_t mask;
    //继承父进程的mask
    if (is_idle_task(current_running)){
        mask=CPU_MASK_ALL;
    }
    else{
        mask=current_running->affinity_mask;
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
    for (int i=0;i<NUM_MAX_TASK;i++){
        if (pcb[i].pid==pid && pcb[i].status!=TASK_EXITED){
            target = &pcb[i];
            break;
        }
    }
    if (target==NULL){
        return 0;
    }
    target->affinity_mask=mask;
    if (target==current_running){
        unsigned long cpu_id=get_current_cpu_id();
        if ((mask &(1U<<cpu_id))==0){
            do_scheduler();
        }
    }
    return 1;
}
void do_exit(void){
    terminate_process(current_running);
    do_scheduler();
    assert(0);
}
pid_t do_getpid(){
    return current_running->pid;
}