#include <os/lock.h>
#include <os/sched.h>
#include <os/list.h>
#include <atomic.h>

mutex_lock_t mlocks[LOCK_NUM];
barrier_t barriers[BARRIER_NUM];
static int mutex_count;

void init_locks(void)
{
    /* TODO: [p2-task2] initialize mlocks */
    mutex_count = 0;
    for (int i=0;i<LOCK_NUM;i++){
        spin_lock_init(&mlocks[i].lock);
        list_init(&mlocks[i].block_queue);
        mlocks[i].key=0;
        mlocks[i].owner_pid=0;
    }
}

void spin_lock_init(spin_lock_t *lock)
{
    /* TODO: [p2-task2] initialize spin lock */
    lock->status=UNLOCKED;
}

int spin_lock_try_acquire(spin_lock_t *lock)
{
    /* TODO: [p2-task2] try to acquire spin lock */
    return atomic_swap(LOCKED,(ptr_t)&lock->status) == UNLOCKED;
}

void spin_lock_acquire(spin_lock_t *lock)
{
    /* TODO: [p2-task2] acquire spin lock */
    while (!spin_lock_try_acquire(lock)){
        ;
    }
}

void spin_lock_release(spin_lock_t *lock)
{
    /* TODO: [p2-task2] release spin lock */
    atomic_swap(UNLOCKED,(ptr_t)&lock->status);
}

int do_mutex_lock_init(int key)
{
    /* TODO: [p2-task2] initialize mutex lock */
    for (int i=0;i<mutex_count;i++){
        if(mlocks[i].key==key){
            return i;
        }
    }
    if (mutex_count==LOCK_NUM){
        return -1;
    }

    
    mlocks[mutex_count].key=key;

    return mutex_count++;
}

void do_mutex_lock_acquire(int mlock_idx)
{
    /* TODO: [p2-task2] acquire mutex lock */
    mutex_lock_t *mutex = &mlocks[mlock_idx];
    while (!spin_lock_try_acquire(&mutex->lock)){
        do_block(&current_running->list,&mutex->block_queue);
        
    }
    mutex->owner_pid= current_running->pid;
}

static void release_mutex(mutex_lock_t *mutex){
    mutex->owner_pid=0;
    spin_lock_release(&mutex->lock);

    if (!list_empty(&mutex->block_queue)){
        do_unblock(mutex->block_queue.next);
    }
}
void do_mutex_lock_release(int mlock_idx)
{
    /* TODO: [p2-task2] release mutex lock */
    mutex_lock_t *mutex=&mlocks[mlock_idx];
    if (mutex->owner_pid!=current_running->pid){
        return;
    }

    release_mutex(mutex);
}
void release_process_locks(pid_t pid){
    if (pid<=0){
        return;
    }
    for(int i=0;i<mutex_count;i++){
        if (mlocks[i].owner_pid==pid){
            release_mutex(&mlocks[i]);
        }
    }
}

void init_barriers(void){
    for (int i=0;i<BARRIER_NUM;i++){
        list_init(&barriers[i].block_queue);
        barriers[i].key=0;
        barriers[i].used=0;
    }
}
int do_barrier_init(int key, int goal){
    if (goal<=0){
        return -1;
    }
    int free_slot=-1;
    for (int i=0;i<BARRIER_NUM;i++){
        if (!barriers[i].used) {
            if (free_slot == -1) {
                free_slot = i;
            }
            continue;
        }
        if (barriers[i].key==key){
            if (barriers[i].goal!=goal){
                return -1;
            }
            return i;
        }
    }

    if (free_slot == -1) {
        return -1;
    }

    barriers[free_slot].used=1;
    barriers[free_slot].key=key;
    barriers[free_slot].goal=goal;
    barriers[free_slot].arrive = 0;
    barriers[free_slot].generations = 0;
    list_init(&barriers[free_slot].block_queue);
    return free_slot;
}

void do_barrier_wait(int bar_idx){
    if (bar_idx < 0 || bar_idx >= BARRIER_NUM) {
        return;
    }

    barrier_t *barrier = &barriers[bar_idx];
    if (!barrier->used) {
        return;
    }
    barrier->arrive+=1;
    if (barrier->arrive==barrier->goal){
        barrier->arrive=0;
        barrier->generations+=1;
        while (!list_empty(&barrier->block_queue)){
            do_unblock(barrier->block_queue.next);
        }
    }
    else{
        do_block(&current_running->list, &barrier->block_queue);
    }
}
void do_barrier_destroy(int bar_idx){
    if (bar_idx < 0 || bar_idx >= BARRIER_NUM) {
        return;
    }

    barrier_t *barrier = &barriers[bar_idx];
    if (!barrier->used) {
        return;
    }
    while (!list_empty(&barrier->block_queue)){
            do_unblock(barrier->block_queue.next);
    }
    barrier->arrive=0;
    barrier->goal=0;
    barrier->generations=0;
    barrier->key=0;
    barrier->used=0;
}