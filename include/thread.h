#ifndef URBAN_TRAFFIC_THREAD_H
#define URBAN_TRAFFIC_THREAD_H

#include <stddef.h>

typedef struct Thread Thread;
typedef struct Mutex Mutex;
typedef struct CondVar CondVar;

typedef void *(*ThreadRoutine)(void *);

Thread *thread_new(void);
void thread_destroy(Thread *thread);
void thread_start(Thread *thread, ThreadRoutine start_routine, void *args);
void thread_join(Thread *thread, void **retval);

Mutex *mutex_new(void);
void mutex_destroy(Mutex *mutex);
void mutex_lock(Mutex *mutex);
void mutex_unlock(Mutex *mutex);

CondVar *condvar_new(void);
void condvar_destroy(CondVar *cond);
void condvar_wait(CondVar *cond, Mutex *mutex);
void condvar_signal(CondVar *cond);
void condvar_broadcast(CondVar *cond);

/* protótipos existentes  */

#define URBAN_CONCAT_(a, b) a##b
#define URBAN_CONCAT(a, b) URBAN_CONCAT_(a, b)

/*
 * LOCK (mutex) { ... }
 * Trava o mutex, executa o bloco uma única vez e destrava.
 */
#define LOCK(mutex) URBAN_LOCK_IMPL(mutex, __LINE__)

#define URBAN_LOCK_IMPL(mutex, id)                                             \
  for (Mutex * URBAN_CONCAT(urban_lock_m_,                                     \
                            id) = (mutex),                                     \
                            *URBAN_CONCAT(urban_lock_f_, id) =                 \
                                (mutex_lock(URBAN_CONCAT(urban_lock_m_, id)),  \
                                 URBAN_CONCAT(urban_lock_m_, id));             \
       URBAN_CONCAT(urban_lock_f_, id);                                        \
       mutex_unlock(URBAN_CONCAT(urban_lock_m_, id)),                          \
                            URBAN_CONCAT(urban_lock_f_, id) = NULL)

#endif //URBAN_TRAFFIC_THREAD_H
