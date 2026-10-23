#include <os/lock.h>
#include <os/sched.h>
#include <os/list.h>
#include <atomic.h>

mutex_lock_t mlocks[LOCK_NUM];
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
