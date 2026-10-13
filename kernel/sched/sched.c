#include <os/list.h>
#include <os/lock.h>
#include <os/sched.h>
#include <os/time.h>
#include <os/mm.h>
#include <screen.h>
#include <printk.h>
#include <assert.h>
#define VRUNTIME_SCALE (1ULL << 20)

pcb_t pcb[NUM_MAX_TASK];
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
static uint64_t min_vruntime = 0;
static void account_running(pcb_t *task,uint64_t now){
    if (task==&pid0_pcb){
        return;
    }
    uint64_t elapsed = now-task->period_ticks;
    uint32_t weight= task->sched_weight;
    if (weight==0){
        weight=16;
    }
    task->total_ticks+=elapsed;
    task->vruntime+=elapsed*VRUNTIME_SCALE/weight;
    task->period_ticks=now;
}

static pcb_t *pick_next(void)
{
    list_node_t *node;
    uint64_t base = 0;

    /* 找到就绪进程中最小的有效每步开销。 */
    for (node = ready_queue.next;
         node != &ready_queue;
         node = node->next) {
        pcb_t *task = pcb_from_node(node);

        if (task->step_cost != 0 &&
            (base == 0 || task->step_cost < base)) {
            base = task->step_cost;
        }
    }

    /* 最小开销对应约 16 的权重，保留一定比例精度。 */
    uint64_t unit = base / 16;
    if (unit == 0) {
        unit = 1;
    }

    pcb_t *next = NULL;

    for (node = ready_queue.next;
         node != &ready_queue;
         node = node->next) {
        pcb_t *task = pcb_from_node(node);
        uint64_t weight = 16;

        /* 尚未获得有效测量的进程使用默认权重。 */
        if (task->step_cost != 0) {
            weight = task->step_cost / unit;

            if (weight < 1) {
                weight = 1;
            }
            if (weight > 256) {
                weight = 256;
            }
        }

        task->sched_weight = (uint32_t)weight;

        if (next == NULL || task->vruntime < next->vruntime) {
            next = task;
        }
    }

    if (next != NULL &&
        next->vruntime > min_vruntime) {
        min_vruntime = next->vruntime;
    }
    return next;
}

void do_scheduler(void)
{
    // TODO: [p2-task3] Check sleep queue to wake up PCBs
    pcb_t *prev=current_running;
    pcb_t *next;
    uint64_t now=get_ticks();
    account_running(prev,now);
    check_sleeping();

    /************************************************************/
    /* Do not touch this comment. Reserved for future projects. */
    /************************************************************/

    // TODO: [p2-task1] Modify the current_running pointer.
    
    if(prev!=&pid0_pcb && prev->status==TASK_RUNNING){
        //加入队列
        prev->status=TASK_READY;
        list_add_tail(&prev->list, &ready_queue);
    }
    //选择后续进程，如果不是空队列就要退出
    if (list_empty(&ready_queue)){
        next=&pid0_pcb;
    }
    else{
        next = pick_next(); 
        list_del(&next->list);
    }
    next->status=TASK_RUNNING;
    next->period_ticks=get_ticks();
    
    // TODO: [p2-task1] switch_to current_running
    if (prev!=next){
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
    if (pcb->vruntime < min_vruntime) {
        pcb->vruntime = min_vruntime;
    }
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
    uint64_t now = get_ticks();
    account_running(task,now);
    if (task->workload<0){
        task->round_steps = workload;
        task->total_ticks = 0;
    }
    else if (task->workload == 1 && workload > 1 ){
        uint64_t cost = task->total_ticks / (uint64_t)task->round_steps;
        if (cost == 0) {
            cost = 1;
        }
        /* 首次直接采用样本，之后按旧值 3/4、新值 1/4 平滑。 */
        if (task->step_cost == 0) {
            task->step_cost = cost;
        } else {
            task->step_cost = (3 * task->step_cost + cost) / 4;
        }
        task->round_steps = workload;
        task->total_ticks = 0;
    }
    else if(workload>=task->workload){
        task->round_steps = workload;
        task->total_ticks = 0;
    }
    task->workload=workload;
    return 0;
}
