#include <os/list.h>
#include <os/lock.h>
#include <os/sched.h>
#include <os/time.h>
#include <os/mm.h>
#include <screen.h>
#include <printk.h>
#include <assert.h>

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

/* 从 PCB 的链表节点获取所属 PCB。 */
static inline pcb_t *pcb_from_node(list_node_t *node)
{
    return (pcb_t *)((char *)node - __builtin_offsetof(pcb_t, list));
}

void do_scheduler(void)
{
    // TODO: [p2-task3] Check sleep queue to wake up PCBs

    /************************************************************/
    /* Do not touch this comment. Reserved for future projects. */
    /************************************************************/

    // TODO: [p2-task1] Modify the current_running pointer.
    pcb_t *prev=current_running;
    pcb_t *next;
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
        list_node_t *node = ready_queue.next;
        next = pcb_from_node(node);
        list_del(node);
    }
    next->status=TASK_RUNNING;
    
    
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
    pcb->status=TASK_READY;
    list_del(pcb_node);
    list_add_tail(pcb_node,&ready_queue);
}
