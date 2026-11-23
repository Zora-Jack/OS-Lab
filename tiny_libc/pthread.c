#include <pthread.h>
#include <stddef.h>

static void thread_start(void (*fn)(void *), void *arg)
{
    fn(arg);
    sys_thread_exit();
}

void pthread_create(pthread_t *thread,
                   void (*start_routine)(void*),
                   void *arg)
{
    if (thread == NULL) {
        return;
    }
    *thread = sys_thread_create(start_routine, thread_start, arg);
}

int pthread_join(pthread_t thread)
{
    return sys_thread_join(thread);
}
