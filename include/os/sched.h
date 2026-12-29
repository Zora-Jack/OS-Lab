/* * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * *  * * * * * * * * * * *
 *            Copyright (C) 2018 Institute of Computing Technology, CAS
 *               Author : Han Shukai (email : hanshukai@ict.ac.cn)
 * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * *  * * * * * * * * * * *
 *        Process scheduling related content, such as: scheduler, process blocking,
 *                 process wakeup, process creation, process kill, etc.
 * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * *  * * * * * * * * * * *
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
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

#ifndef INCLUDE_SCHEDULER_H_
#define INCLUDE_SCHEDULER_H_

#include <type.h>
#include <os/list.h>
#include <os/smp.h>

#define MAX_PROCESSES 16
#define CPU_MASK_ALL ((1U << NR_CPUS) -1U)

/* used to save register infomation */
typedef struct regs_context
{
    /* Saved main processor registers.*/
    reg_t regs[32];

    /* Saved special registers. */
    reg_t sstatus;
    reg_t sepc;
    reg_t sbadaddr;
    reg_t scause;
} regs_context_t;

/* used to save register infomation in switch_to */
typedef struct switchto_context
{
    /* Callee saved registers.*/
    reg_t regs[14];
} switchto_context_t;

typedef enum {
    TASK_BLOCKED,
    TASK_RUNNING,
    TASK_READY,
    TASK_EXITED,
    TASK_NEW
} task_status_t;

typedef enum {
    PCB_ALIVE,
    PCB_EXIT
} pcb_state_t;

typedef struct pcb pcb_t;

/*Thread control block*/
typedef struct tcb
{
    reg_t kernel_sp;
    reg_t user_sp;

    ptr_t kernel_stack_base;
    uintptr_t user_stack_va;

    pcb_t *process;
    pid_t tid;
    /* BLOCK | READY | RUNNING */
    task_status_t status;
    int running_cpu;
    list_node_t sched_node;
    list_node_t process_node;
    list_head join_queue;
    bool join_claimed;
    uint64_t wakeup_time;

    /* cursor position */
    int cursor_x;
    int cursor_y;
}tcb_t;

_Static_assert(__builtin_offsetof(tcb_t,kernel_sp)==0,"kernel_sp must be at offset 0");
_Static_assert(__builtin_offsetof(tcb_t,user_sp)==8,"user_sp must be at offset 8");


/* Process Control Block */
typedef struct pcb
{
    /* register context */
    // NOTE: this order must be preserved, which is defined in regs.h!!
    tcb_t main_thread;
    list_head threads;


    /* previous, next pointer */
    list_head waitpid_queue;

    /* process id */
    pid_t pid;

    /*ALIVE | EXIT*/
    pcb_state_t status;

    /* time(seconds) to wake up sleeping PCB */
    //uint64_t wakeup_time;

    int workload;
    int round_steps;
    uint64_t total_ticks;
    uint64_t period_ticks;
    uint64_t step_cost;
    uint64_t vruntime;
    uint32_t sched_weight;
    int kill_pending;
    uint32_t cwd_ino; /* Shared by the threads of this process. */

    uint32_t affinity_mask;


    uintptr_t pgdir;


} pcb_t;
_Static_assert(__builtin_offsetof(pcb_t, main_thread) == 0,
               "main_thread must be at offset 0 during scheduler migration");

/* ready queue to run */
extern list_head ready_queue;

/* sleep queue to be blocked in */
extern list_head sleep_queue;

/* current running task PCB */
register tcb_t * current_thread asm("tp");
extern pid_t process_id;

extern pcb_t idle_pcb[NR_CPUS];
extern const ptr_t pid0_stack;
extern void ret_from_exception(void);

extern void switch_to(tcb_t *prev, tcb_t *next);
unsigned long other_cpus_in_process(pcb_t *process);
bool process_uses_directory(uint32_t ino);
void do_scheduler(void);
void do_sleep(uint32_t);

void do_block(list_node_t *, list_head *queue);
void do_unblock(list_node_t *);
static inline tcb_t *tcb_from_node(list_node_t *node){
    return (tcb_t *)((char *)node - __builtin_offsetof(tcb_t, sched_node));
}

long do_set_sche_workload(int workload);

/************************************************************/
/* TODO [P3-TASK1] exec exit kill waitpid ps*/
#ifdef S_CORE
extern pid_t do_exec(int id, int argc, uint64_t arg0, uint64_t arg1, uint64_t arg2);
#else
extern pid_t do_exec(char *name, int argc, char *argv[]);
#endif
extern void do_exit(void);
extern int do_kill(pid_t pid);
extern int do_waitpid(pid_t pid);
extern void do_process_show();
extern pid_t do_getpid();
extern pid_t do_exec_affinity(char *name,int argc,char *argv[],uint32_t mask);
extern int do_set_affinity(pid_t pid,uint32_t mask);
/************************************************************/

long do_thread_create(uintptr_t fn, uintptr_t entry, uintptr_t arg);
void do_thread_exit(void);
int do_thread_join(pid_t tid);

#endif
