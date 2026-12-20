#ifndef URBAN_TRAFFIC_THREAD_H
#define URBAN_TRAFFIC_THREAD_H

#include <stddef.h>

typedef struct Thread Thread;
typedef struct Mutex Mutex;
typedef struct CondVar CondVar;

typedef void *(*ThreadRoutine)(void *);

Thread *thread_create(void);
void thread_destroy(Thread *thread);
void thread_start(Thread *thread, ThreadRoutine start_routine, void *args);
void thread_join(Thread *thread, void **retval);

Mutex *mutex_create(void);
void mutex_destroy(Mutex *mutex);
void mutex_lock(Mutex *mutex);
void mutex_unlock(Mutex *mutex);

CondVar *condvar_create(void);
void condvar_destroy(CondVar *cond);
void condvar_wait(CondVar *cond, Mutex *mutex);
void condvar_signal(CondVar *cond);
void condvar_broadcast(CondVar *cond);

/*
 * LOCK (mutex) { ... }
 * Trava o mutex, executa o bloco uma única vez e destrava.
 */
#define LOCK(mutex) LOCK_IMPL_(mutex, __LINE__)

/* protótipos */

#define CONCAT_IMPL_(a, b) a##b
#define CONCAT_(a, b) CONCAT_IMPL_(a, b)

#define MUTEX_VAR_(id) CONCAT_(lock_mutex__, id)
#define FLAG_VAR_(id)  CONCAT_(lock_flag__, id)

#define LOCK_IMPL_(mutex, id)                                                  \
  for (Mutex *MUTEX_VAR_(id)  = (mutex),                                       \
                *FLAG_VAR_(id) = (mutex_lock(MUTEX_VAR_(id)), MUTEX_VAR_(id)); \
        FLAG_VAR_(id); mutex_unlock(MUTEX_VAR_(id)), FLAG_VAR_(id) = NULL)

#endif // URBAN_TRAFFIC_THREAD_H
