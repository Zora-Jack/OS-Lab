#include <os/lock.h>
#include <os/sched.h>
#include <os/list.h>
#include <atomic.h>
#include <os/string.h>

/* Runtime do_* entry points acquire sched_lock with local interrupts disabled.
 * All *_locked helpers require it and return with it held after resumption.
 * block_locked transfers the lock across a context switch. The outer entry
 * point releases it; first-run tasks use first_run_entry.
 * init_* below are boot-only, before other harts can access these objects.
 * Raw spin_lock_* primitives must never acquire sched_lock themselves.
 */
mutex_lock_t mlocks[LOCK_NUM];
barrier_t barriers[BARRIER_NUM];
condition_t conditions[CONDITION_NUM];
semaphore_t semaphores[SEMAPHORE_NUM];
mailbox_t mailboxs[MBOX_NUM];
static int mutex_count;
typedef enum {
    SEMA_OK=0,
    SEMA_INVALID=-1,
    SEMA_DESTROYED=-2,
}sema_result_t;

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

static int mutex_lock_init_locked(int key)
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

int do_mutex_lock_init(int key)
{
    lock_sched();
    int result = mutex_lock_init_locked(key);
    unlock_sched();
    return result;
}
static void acquire_mutex_locked(mutex_lock_t *mutex){
    while (!spin_lock_try_acquire(&mutex->lock)){
        block_locked(&current_running->list,&mutex->block_queue);
        
    }
    mutex->owner_pid= current_running->pid;
}

static void mutex_lock_acquire_locked(int mlock_idx)
{
    /* TODO: [p2-task2] acquire mutex lock */
    if (mlock_idx < 0 || mlock_idx >= mutex_count) {
        return;
    }
    mutex_lock_t *mutex = &mlocks[mlock_idx];
    acquire_mutex_locked(mutex);
}

void do_mutex_lock_acquire(int mlock_idx)
{
    lock_sched();
    mutex_lock_acquire_locked(mlock_idx);
    unlock_sched();
}

static void release_mutex_locked(mutex_lock_t *mutex){
    mutex->owner_pid=0;
    spin_lock_release(&mutex->lock);

    if (!list_empty(&mutex->block_queue)){
        unblock_locked(mutex->block_queue.next);
    }
}


static void mutex_lock_release_locked(int mlock_idx)
{
    /* TODO: [p2-task2] release mutex lock */
    if (mlock_idx < 0 || mlock_idx >= mutex_count) {
        return;
    }
    mutex_lock_t *mutex=&mlocks[mlock_idx];
    if (mutex->owner_pid!=current_running->pid){
        return;
    }

    release_mutex_locked(mutex);
}

void do_mutex_lock_release(int mlock_idx)
{
    lock_sched();
    mutex_lock_release_locked(mlock_idx);
    unlock_sched();
}
void release_process_locks_locked(pid_t pid){
    if (pid<=0){
        return;
    }
    for(int i=0;i<mutex_count;i++){
        if (mlocks[i].owner_pid==pid){
            release_mutex_locked(&mlocks[i]);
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
static int barrier_init_locked(int key, int goal)
{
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

int do_barrier_init(int key, int goal)
{
    lock_sched();
    int result = barrier_init_locked(key, goal);
    unlock_sched();
    return result;
}

static void barrier_wait_locked(int bar_idx)
{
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
        wake_all_locked(&barrier->block_queue);
    }
    else{
        block_locked(&current_running->list, &barrier->block_queue);
    }
}

void do_barrier_wait(int bar_idx)
{
    lock_sched();
    barrier_wait_locked(bar_idx);
    unlock_sched();
}
static void barrier_destroy_locked(int bar_idx)
{
    if (bar_idx < 0 || bar_idx >= BARRIER_NUM) {
        return;
    }

    barrier_t *barrier = &barriers[bar_idx];
    if (!barrier->used) {
        return;
    }
    wake_all_locked(&barrier->block_queue);
    barrier->arrive=0;
    barrier->goal=0;
    barrier->generations=0;
    barrier->key=0;
    barrier->used=0;
}

void do_barrier_destroy(int bar_idx)
{
    lock_sched();
    barrier_destroy_locked(bar_idx);
    unlock_sched();
}

void init_conditions(void){
    for (int i=0;i<CONDITION_NUM;i++){
        list_init(&conditions[i].block_queue);
        conditions[i].key=0;
        conditions[i].used=0;
    }
}
static int condition_init_locked(int key)
{
    int free_slot=-1;
    for (int i=0;i<CONDITION_NUM;i++){
        if (!conditions[i].used) {
            if (free_slot == -1) {
                free_slot = i;
            }
            continue;
        }
        if (conditions[i].key==key){
            return i;
        }
    }

    if (free_slot == -1) {
        return -1;
    }

    conditions[free_slot].used=1;
    conditions[free_slot].key=key;
    list_init(&conditions[free_slot].block_queue);
    return free_slot;
}

int do_condition_init(int key)
{
    lock_sched();
    int result = condition_init_locked(key);
    unlock_sched();
    return result;
}
static void wait_condition_locked(condition_t *cond,mutex_lock_t *mutex){
    release_mutex_locked(mutex);
     block_locked(&current_running->list,&cond->block_queue);
    acquire_mutex_locked(mutex);
}
static void condition_wait_locked(int cond_idx, int mutex_idx)
{
    if (cond_idx <0 || cond_idx>=CONDITION_NUM){
        return;
    }
    condition_t *cond=&conditions[cond_idx];
    if (!cond->used){
        return;
    }
    if (mutex_idx <0 || mutex_idx>=mutex_count){
        return;
    }
    mutex_lock_t *lock = &mlocks[mutex_idx];
    if (lock->owner_pid!=current_running->pid){
        return;
    }
    wait_condition_locked(cond,lock);
    
}

void do_condition_wait(int cond_idx, int mutex_idx)
{
    lock_sched();
    condition_wait_locked(cond_idx, mutex_idx);
    unlock_sched();
}
static void condition_signal_locked(int cond_idx)
{
    if (cond_idx <0 || cond_idx>=CONDITION_NUM){
        return;
    }
    condition_t *cond=&conditions[cond_idx];

    if(!cond->used){
        return;
    }
    wake_one_locked(&cond->block_queue);
}

void do_condition_signal(int cond_idx)
{
    lock_sched();
    condition_signal_locked(cond_idx);
    unlock_sched();
}
static void broadcast_condition_locked(condition_t *cond){
    wake_all_locked(&cond->block_queue);
}
static void condition_broadcast_locked(int cond_idx)
{
    if (cond_idx <0 || cond_idx>=CONDITION_NUM){
        return;
    }
    condition_t *cond=&conditions[cond_idx];

    if(!cond->used){
        return;
    }
    broadcast_condition_locked(cond);
}

void do_condition_broadcast(int cond_idx)
{
    lock_sched();
    condition_broadcast_locked(cond_idx);
    unlock_sched();
}
static void condition_destroy_locked(int cond_idx)
{
    if (cond_idx <0 || cond_idx>=CONDITION_NUM){
        return;
    }
    condition_t *cond=&conditions[cond_idx];

    if(!cond->used){
        return;
    }
    wake_all_locked(&cond->block_queue);
    cond->key=0;
    cond->used=0;
}

void do_condition_destroy(int cond_idx)
{
    lock_sched();
    condition_destroy_locked(cond_idx);
    unlock_sched();
}

void init_semaphores(void){
    for (int i=0;i<SEMAPHORE_NUM;i++){
        list_init(&semaphores[i].block_queue);
        semaphores[i].key=0;
        semaphores[i].used=0;
        semaphores[i].generation=0;
    }
}
static int semaphore_init_locked(int key, int init)
{
    if (init <0){
        return -1;
    }
    int free_slot=-1;
    for (int i=0;i<SEMAPHORE_NUM;i++){
        if (!semaphores[i].used) {
            if (free_slot == -1) {
                free_slot = i;
            }
            continue;
        }
        if (semaphores[i].key==key){
            return i;
        }
    }

    if (free_slot == -1) {
        return -1;
    }
    semaphores[free_slot].value=init;
    semaphores[free_slot].used=1;
    semaphores[free_slot].key=key;
    semaphores[free_slot].generation+=1;
    list_init(&semaphores[free_slot].block_queue);
    return free_slot;
}

int do_semaphore_init(int key, int init)
{
    lock_sched();
    int result = semaphore_init_locked(key, init);
    unlock_sched();
    return result;
}
static void semaphore_up_locked(int sema_idx)
{
    if (sema_idx <0 || sema_idx>=SEMAPHORE_NUM){
        return;
    }
    semaphore_t *sema=&semaphores[sema_idx];
    if (!sema->used) {
        return;
    }
    if (sema->value==INT32_MAX){
        return;
    }
    sema->value++;
    wake_one_locked(&sema->block_queue);
}

void do_semaphore_up(int sema_idx)
{
    lock_sched();
    semaphore_up_locked(sema_idx);
    unlock_sched();
}
static int semaphore_down_locked(int sema_idx)
{
    if (sema_idx <0 || sema_idx>=SEMAPHORE_NUM){
        return SEMA_INVALID;
    }
    semaphore_t *sema=&semaphores[sema_idx];
    if (!sema->used) {
        return SEMA_INVALID;
    }
    uint64_t gen = sema->generation;
    for(;;){
        if (!sema->used || sema->generation!=gen){
            return SEMA_DESTROYED;
        }

        if (sema->value>0){
            sema->value--;
            return SEMA_OK;
        }
        block_locked(&current_running->list,&sema->block_queue);
    }

}

int do_semaphore_down(int sema_idx)
{
    lock_sched();
    int result = semaphore_down_locked(sema_idx);
    unlock_sched();
    return result;
}
static void semaphore_destroy_locked(int sema_idx)
{
    if (sema_idx <0 || sema_idx>=SEMAPHORE_NUM){
        return;
    }
    semaphore_t *sema=&semaphores[sema_idx];
    if (!sema->used){
        return;
    }
    sema->used=0;
    wake_all_locked(&sema->block_queue);
    sema->key=0;
    sema->value=0;
    
}

void do_semaphore_destroy(int sema_idx)
{
    lock_sched();
    semaphore_destroy_locked(sema_idx);
    unlock_sched();
}


void init_mbox(void){
    for (int i=0;i<MBOX_NUM;i++){
        mailbox_t *mbox=&mailboxs[i];
        spin_lock_init(&mbox->mutex.lock);
        list_init(&mbox->mutex.block_queue);
        mbox->mutex.owner_pid=0;
        mbox->mutex.key=0;
        list_init(&mbox->can_read.block_queue);
        mbox->can_read.key=0;
        mbox->can_read.used=1;
        list_init(&mbox->can_write.block_queue);
        mbox->can_write.key=0;
        mbox->can_write.used=1;

        mbox->name[0]='\0';
        mbox->data_size=0;
        mbox->used=0;
        mbox->generation=0;
        mbox->read_pos=0;
        mbox->write_pos=0;
        mbox->ref_count=0;
    }
}
static int mbox_open_locked(char *name)
{
    if(name==NULL){
        return -1;
    }
    int name_len=0;
    while (name_len<MAX_NAME_LEN && name[name_len]!='\0'){
        name_len++;
    }
    if (name_len==0 || name_len==MAX_NAME_LEN){
        return -1;
    }

    int free_slot=-1;
    for (int i=0;i<MBOX_NUM;i++){
        if (!mailboxs[i].used) {
            if (free_slot == -1) {
                free_slot = i;
            }
            continue;
        }
        if (strcmp(mailboxs[i].name,name)==0){
            if (mailboxs[i].ref_count==INT32_MAX){
                return -1;
            }
            mailboxs[i].ref_count++;
            return i;
        }
    }

    if (free_slot == -1) {
        return -1;
    }
    mailbox_t *mbox=&mailboxs[free_slot];

    strcpy(mbox->name,name);
    mbox->ref_count=1;
    mbox->read_pos=0;
    mbox->write_pos=0;
    mbox->data_size=0;
    mbox->generation++;
    mbox->used=1;
    return free_slot;
}

int do_mbox_open(char *name)
{
    lock_sched();
    int result = mbox_open_locked(name);
    unlock_sched();
    return result;
}
static void mbox_close_locked(int mbox_idx)
{
    if (mbox_idx<0 || mbox_idx>=MBOX_NUM){
        return;
    }
    mailbox_t *mbox=&mailboxs[mbox_idx];
    if (!mbox->used){
        return;
    }
    uint64_t gen=mbox->generation;
    acquire_mutex_locked(&mbox->mutex);
    if (!mbox->used || mbox->generation!=gen){
        release_mutex_locked(&mbox->mutex);
        return;
    }
    mbox->ref_count--;
    if(mbox->ref_count==0){
        mbox->used=0;
        mbox->data_size=0;
        mbox->name[0]='\0';
        mbox->read_pos=0;
        mbox->write_pos=0;
        broadcast_condition_locked(&mbox->can_read);
        broadcast_condition_locked(&mbox->can_write);
    }
    release_mutex_locked(&mbox->mutex);
}

void do_mbox_close(int mbox_idx)
{
    lock_sched();
    mbox_close_locked(mbox_idx);
    unlock_sched();
}
static int mbox_send_locked(int mbox_idx, void * msg, int msg_length)
{
    if (mbox_idx<0 || mbox_idx>=MBOX_NUM){
        return -1;
    }
    mailbox_t *mbox=&mailboxs[mbox_idx];
    if (!mbox->used){
        return -1;
    }
    if (msg_length < 0 || msg_length > MAX_MBOX_LENGTH) {
        return -1;
    }
    if (msg_length == 0) {
        return 0;
    }
    if (msg == NULL) {
        return -1;
    }

    
    uint64_t gen=mbox->generation;
    acquire_mutex_locked(&mbox->mutex);
    int blocked_count=0;
    for (;;){
        if (!mbox->used || mbox->generation!=gen){
            release_mutex_locked(&mbox->mutex);
            return -1;
        }
        
        if (MAX_MBOX_LENGTH-mbox->data_size>=msg_length){
            break;
        }
        blocked_count++;
        wait_condition_locked(&mbox->can_write,&mbox->mutex);
    }

    const char *src=(const char*)msg;
    for (int i=0;i<msg_length;i++){
        mbox->buff[mbox->write_pos]=src[i];
        mbox->write_pos=(mbox->write_pos+1)%MAX_MBOX_LENGTH;
    }
    mbox->data_size+=msg_length;

    broadcast_condition_locked(&mbox->can_read);
    release_mutex_locked(&mbox->mutex);
    return blocked_count;
    
}

int do_mbox_send(int mbox_idx, void * msg, int msg_length)
{
    lock_sched();
    int result = mbox_send_locked(mbox_idx, msg, msg_length);
    unlock_sched();
    return result;
}
static int mbox_recv_locked(int mbox_idx, void * msg, int msg_length)
{
    if (mbox_idx<0 || mbox_idx>=MBOX_NUM){
        return -1;
    }
    mailbox_t *mbox=&mailboxs[mbox_idx];
    if (!mbox->used){
        return -1;
    }
    if (msg_length < 0 || msg_length > MAX_MBOX_LENGTH) {
        return -1;
    }
    if (msg_length == 0) {
        return 0;
    }
    if (msg == NULL) {
        return -1;
    }


    uint64_t gen=mbox->generation;
    acquire_mutex_locked(&mbox->mutex);
    int blocked_count=0;
    for (;;){
        if (!mbox->used || mbox->generation!=gen){
            release_mutex_locked(&mbox->mutex);
            return -1;
        }
        
        if (mbox->data_size>=msg_length){
            break;
        }
        blocked_count++;
        wait_condition_locked(&mbox->can_read,&mbox->mutex);
    }

    char *dst = (char *)msg;
    for (int i=0;i<msg_length;i++){
        dst[i]=mbox->buff[mbox->read_pos];
        mbox->read_pos=(mbox->read_pos+1)%MAX_MBOX_LENGTH;
    }
    mbox->data_size-=msg_length;

    broadcast_condition_locked(&mbox->can_write);
    release_mutex_locked(&mbox->mutex);
    return blocked_count;
}

int do_mbox_recv(int mbox_idx, void * msg, int msg_length)
{
    lock_sched();
    int result = mbox_recv_locked(mbox_idx, msg, msg_length);
    unlock_sched();
    return result;
}
