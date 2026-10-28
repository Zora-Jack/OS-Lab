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
//schedule spin lock
static spin_lock_t sched_lock={.status=UNLOCKED};
void lock_sched(void){
    spin_lock_acquire(&sched_lock);
}
void unlock_sched(void){
    spin_lock_release(&sched_lock);
}
void block_locked(list_node_t *pcb_node, list_head *queue);
static void exit_locked(void);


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
/* Creation path only: requires sched_lock and kernel_lock at runtime.
 * Boot creation runs before secondary harts are released. Reclamation is
 * deferred until a subsequent exec; the scheduler never frees pages.
 */
static void reap_exited_processes_locked(void){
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
        /* A task must have left its CPU before its stack can be freed.
         * sched_lock stays held through switch_to, so another core cannot
         * observe running_cpu == -1 until context saving has completed.
         */
        if(current_running==target || target->running_cpu != -1){
            continue;
        }

        freeKernelPage(target->kernel_stack_base);
        freeUserPage(target->user_stack_base);

        memset(target,0,sizeof(pcb_t));
        target->status=TASK_EXITED;
        list_init(&target->list);
        list_init(&target->wait_list);
    }
}

static void init_pcb_stack_locked(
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
    pt_switchto->regs[0] = (reg_t)first_run_entry;
    pt_switchto->regs[1] = (ptr_t)pt_switchto;
    pcb->kernel_sp = (ptr_t)pt_switchto;
    pcb->user_sp = user_stack;

}

static pid_t init_pcb_locked(char *name, int argc, char *argv[],uint32_t mask)
{
    size_t arg_bytes[EXEC_MAX_ARGC];
    if(!check_exec_args(name,argc,argv,arg_bytes)){
        return 0;
    }
    reap_exited_processes_locked();

    int slot=-1;
    pcb_t *new_pcb;
    for (int i=0;i<tasknum;i++){
        //寻找同名的程序
        if(strcmp(tasks[i].name,name)!=0){
            continue;
        }

        //寻找空闲的pcb槽位
        for (int j=0;j<NUM_MAX_TASK;j++){
            if (pcb[j].pid==0){
                slot=j;
                break;
            }
        }

        if (slot==-1){
            bios_putstr("Failed to create process.\n\r");
            return 0;
        }
        //加载程序
        ptr_t entry_point=load_task_img(tasks[i].name);
        if (entry_point == 0) {
            bios_putstr("Failed to load application.\n\r");
            return 0;
        }
        pcb[slot].pid=process_id++;

        new_pcb=&pcb[slot];
        new_pcb->affinity_mask=mask;
        new_pcb->running_cpu=-1;
        new_pcb->kernel_stack_base = allocKernelPage(1);
        new_pcb->user_stack_base = allocUserPage(1);
        ptr_t kernel_stack_top = new_pcb->kernel_stack_base + PAGE_SIZE;
        ptr_t user_sp = new_pcb->user_stack_base + PAGE_SIZE;
        user_sp -= (argc+1)*sizeof(char*);
        char **argv_base = (char **)user_sp;
        argv_base[argc]=NULL;
        for (int i=0;i<argc;i++){
            size_t bytes = arg_bytes[i]+1;
            user_sp -= bytes;
            memcpy((uint8_t *)user_sp,(const uint8_t*)argv[i],bytes);
            argv_base[i] = (char *)user_sp;
        }
        user_sp = ROUNDDOWN(user_sp,16);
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
        init_pcb_stack_locked(kernel_stack_top,user_sp,entry_point,new_pcb,argc,argv_base);
        new_pcb->status = TASK_READY;
        list_add_tail(&new_pcb->list, &ready_queue);
        return new_pcb->pid;
    }
    if(slot==-1){
        return 0;
    }
    return 0;

}
static pid_t init_pcb(char *name, int argc, char *argv[],uint32_t mask)
{
    lock_sched();
    pid_t res = init_pcb_locked(name,argc,argv,mask);
    unlock_sched();
    return res;
}

static void terminate_process_locked(pcb_t *target){
    if (target->status == TASK_READY ||
        target->status == TASK_BLOCKED){
            list_del(&target->list);
    }
    
    target->status=TASK_EXITED;
    
    release_process_locks_locked(target->pid);

    while (!list_empty(&target->wait_list))
    {
        unblock_locked(target->wait_list.next);
    }
}
static void terminate_process(pcb_t *target){
    lock_sched();
    terminate_process_locked(target);
    unlock_sched();
}
static pcb_t *pick_next_for_cpu_locked(unsigned long cpu_id){
    list_node_t *node;

    for (node=ready_queue.next;node!=&ready_queue;node=node->next){
        pcb_t *task=pcb_from_node(node);
        if (task->affinity_mask & (1U<<cpu_id)){
            return task;
        }
    }
    return NULL;
}
static pcb_t *pick_next_for_cpu(unsigned long cpu_id){
    lock_sched();
    pcb_t *res = pick_next_for_cpu_locked(cpu_id);
    unlock_sched();
    return res;
}
/* Caller holds sched_lock; the resumed caller releases it.
 * First-run tasks release it in first_run_entry instead. */
static void scheduler_locked(void)
{
    /* Reclaim exited tasks in the creation path, not while scheduling. */
    
    // 原加权调度的运行时间记账。
    // uint64_t now=get_ticks();
    // account_running(prev,now);
    check_sleeping_locked();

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
    next=pick_next_for_cpu_locked(cpu_id);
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
        switch_to(prev,next);
    }
    
}
void do_scheduler(void){
    lock_sched();
    scheduler_locked();
    unlock_sched();
}

void do_sleep(uint32_t sleep_time)
{
    // TODO: [p2-task3] sleep(seconds)
    // NOTE: you can assume: 1 second = 1 `timebase` ticks
    // 1. block the current_running
    // 2. set the wake up time for the blocked task
    // 3. reschedule because the current_running is blocked.
    lock_sched();
    current_running->wakeup_time=get_timer()+sleep_time;
    block_locked(&current_running->list,&sleep_queue);
    unlock_sched();
}

void do_block(list_node_t *pcb_node, list_head *queue)
{
    lock_sched();
    block_locked(pcb_node,queue);
    unlock_sched();
}
/* Caller holds sched_lock; returns with it held after resumption. */
void block_locked(list_node_t *pcb_node, list_head *queue){
    // TODO: [p2-task2] block the pcb task into the block queue
    list_add_tail(pcb_node,queue);
    pcb_t * pcb=pcb_from_node(pcb_node);
    pcb->status=TASK_BLOCKED;
    scheduler_locked();
}

void unblock_locked(list_node_t *pcb_node)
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

void do_unblock(list_node_t *pcb_node){
    lock_sched();
    unblock_locked(pcb_node);
    unlock_sched();
}

/* Caller holds sched_lock; returns with it held. */
int wake_one_locked(list_head *queue)
{
    if (list_empty(queue))
        return 0;

    unblock_locked(queue->next);
    return 1;
}

/* Caller holds sched_lock; returns with it held. */
void wake_all_locked(list_head *queue)
{
    while (!list_empty(queue)) {
        unblock_locked(queue->next);
    }
}

/* Caller must not hold sched_lock. Returns 1 if a task was woken. */
int wake_one(list_head *queue)
{
    lock_sched();
    int woke = wake_one_locked(queue);
    unlock_sched();
    return woke;
}

/* Caller must not hold sched_lock. */
void wake_all(list_head *queue)
{
    lock_sched();
    wake_all_locked(queue);
    unlock_sched();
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

void do_process_show(void)
{
    struct process_snapshot {
        pid_t pid;
        task_status_t status;
        uint32_t affinity_mask;
        int running_cpu;
    } snapshot[NUM_MAX_TASK];
    int count = 0;

    lock_sched();
    for (int i = 0; i < NUM_MAX_TASK; i++) {
        if (pcb[i].pid <= 0 || pcb[i].status == TASK_EXITED)
            continue;

        snapshot[count].pid = pcb[i].pid;
        snapshot[count].status = pcb[i].status;
        snapshot[count].affinity_mask = pcb[i].affinity_mask;
        snapshot[count].running_cpu = pcb[i].running_cpu;
        count++;
    }
    unlock_sched();

    /* Print only copied fields, without holding sched_lock across screen I/O. */
    printk("[Process Table]:\n");
    for (int i = 0; i < count; i++) {
        const char *status;
        switch (snapshot[i].status) {
        case TASK_RUNNING:
            status = "RUNNING";
            break;
        case TASK_READY:
            status = "READY";
            break;
        case TASK_BLOCKED:
            status = "BLOCKED";
            break;
        default:
            status = "UNKNOWN";
            break;
        }

        if (snapshot[i].status == TASK_RUNNING) {
            printk("[%d] PID : %2d  STATUS : %7s mask: 0x%x Running on core %d\n",
                   i, snapshot[i].pid, status,
                   snapshot[i].affinity_mask, snapshot[i].running_cpu);
        } else {
            printk("[%d] PID : %2d  STATUS : %7s mask: 0x%x\n",
                   i, snapshot[i].pid, status, snapshot[i].affinity_mask);
        }
    }
}

/* Local interrupts must remain disabled so current_running stays current. */
int current_task_kill_pending(void)
{
    lock_sched();
    int pending = current_running->kill_pending;
    unlock_sched();
    return pending;
}

int kill_locked(pid_t pid){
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
        exit_locked();
    }
    else if (target->status==TASK_RUNNING){
        target->kill_pending=1;
        return 1;
    }
    else {
        terminate_process_locked(target);
        return 1;
    }
    return 1;

}
int do_kill(pid_t pid){
    lock_sched();
    int res = kill_locked(pid);
    unlock_sched();
    return res;
}

int waitpid_locked(pid_t pid){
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
    block_locked(&current_running->list,&target->wait_list);
    return pid;
}
int do_waitpid(pid_t pid){
    lock_sched();
    int res = waitpid_locked(pid);
    unlock_sched();
    return res;
}

pid_t exec_locked(char *name, int argc, char *argv[]){
    uint32_t mask;
    //继承父进程的mask
    if (is_idle_task(current_running)){
        mask=CPU_MASK_ALL;
    }
    else{
        mask=current_running->affinity_mask;
    }
    return init_pcb_locked(name,argc,argv,mask);
}

pid_t do_exec(char *name,int argc,char *argv[]){
    lock_sched();
    pid_t res = exec_locked(name,argc,argv);
    unlock_sched();
    return res;
}
pid_t exec_affinity_locked(char *name,int argc,char *argv[],uint32_t mask){
    if (mask==0||(mask & ~CPU_MASK_ALL)!=0){
        return 0;
    }
    return init_pcb_locked(name,argc,argv,mask);
}
pid_t do_exec_affinity(char *name,int argc,char *argv[],uint32_t mask){
    lock_sched();
    pid_t res =exec_affinity_locked(name,argc,argv,mask);
    unlock_sched();
    return res;
}




int set_affinity_locked(pid_t pid,uint32_t mask){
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
            scheduler_locked();
        }
    }
    return 1;
}
int do_set_affinity(pid_t pid,uint32_t mask){
    lock_sched();
    int res = set_affinity_locked(pid,mask);
    unlock_sched();
    return res;
}


void exit_locked(void){
    terminate_process_locked(current_running);
    scheduler_locked();
    assert(0);
}
void do_exit(void){
    lock_sched();
    exit_locked();
    unlock_sched();
}
pid_t do_getpid(){
    return current_running->pid;
}