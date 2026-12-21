#include "thread.h"

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>

/* ========================================================================
 * Seleção do backend (em tempo de compilação)
 *
 * O usuário pode forçar o backend com -D:
 *   -DURBAN_THREAD_USE_C11        -> usa <threads.h>  (C11 Threads)
 *   -DURBAN_THREAD_USE_PTHREADS   -> usa <pthread.h>  (POSIX Threads)
 *
 * Sem nenhuma macro, a detecção é automática: C11 Threads se o compilador
 * e a libc oferecerem <threads.h>; senão, PThreads.
 * ====================================================================== */

#define URBAN_THREAD_BACKEND_C11 1
#define URBAN_THREAD_BACKEND_PTHREADS 2

#ifndef __has_include
#define __has_include(x) 0
#endif

#if defined(URBAN_THREAD_USE_C11) && defined(URBAN_THREAD_USE_PTHREADS)
#error                                                                         \
    "Define only one of URBAN_THREAD_USE_C11 and URBAN_THREAD_USE_PTHREADS."
#elif defined(URBAN_THREAD_USE_C11)
#if defined(__STDC_NO_THREADS__)
#error                                                                         \
    "URBAN_THREAD_USE_C11 was requested, but this implementation does not provide <threads.h>."
#endif
#define URBAN_THREAD_BACKEND URBAN_THREAD_BACKEND_C11
#elif defined(URBAN_THREAD_USE_PTHREADS)
#define URBAN_THREAD_BACKEND URBAN_THREAD_BACKEND_PTHREADS
#elif defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L &&              \
    !defined(__STDC_NO_THREADS__) && __has_include(<threads.h>)
#define URBAN_THREAD_BACKEND URBAN_THREAD_BACKEND_C11
#elif __has_include(<pthread.h>) || defined(__unix__) || defined(__APPLE__)
#define URBAN_THREAD_BACKEND URBAN_THREAD_BACKEND_PTHREADS
#else
#error                                                                         \
    "No thread backend available (neither C11 <threads.h> nor <pthread.h>)."
#endif

#if URBAN_THREAD_BACKEND == URBAN_THREAD_BACKEND_C11
#include <threads.h>

#define THREAD_T thrd_t
#define MUTEX_T  mtx_t
#define COND_T   cnd_t

#define THREAD_SUCCESS thrd_success

#define THREAD_ROUTINE_RETURN int

#define THREAD_CREATE(thread, func, arg) thrd_create(thread, func, arg)
#define THREAD_JOIN(thread) thrd_join(thread, NULL)

#define MUTEX_INIT(mutex) mtx_init(mutex, mtx_plain)
#define MUTEX_DESTROY(mutex) mtx_destroy(mutex)

#define MUTEX_LOCK(mutex) mtx_lock(mutex)
#define MUTEX_UNLOCK(mutex) mtx_unlock(mutex)

#define COND_INIT(cond) cnd_init(cond)
#define COND_DESTROY(cond) cnd_destroy(cond)

#define COND_WAIT(cond, mutex) cnd_wait(cond, mutex)
#define COND_SIGNAL(cond) cnd_signal(cond)
#define COND_BROADCAST(cond) cnd_broadcast(cond)

#else /* URBAN_THREAD_BACKEND_PTHREADS */
#include <pthread.h>

#define THREAD_T pthread_t
#define MUTEX_T  pthread_mutex_t
#define COND_T   pthread_cond_t

#define THREAD_SUCCESS 0

#define THREAD_ROUTINE_RETURN void*

#define THREAD_CREATE(thread, func, arg) pthread_create(thread, NULL, func, arg)
#define THREAD_JOIN(thread) pthread_join(thread, NULL)

#define MUTEX_INIT(mutex) pthread_mutex_init(mutex, NULL)
#define MUTEX_DESTROY(mutex) pthread_mutex_destroy(mutex)

#define MUTEX_LOCK(mutex) pthread_mutex_lock(mutex)
#define MUTEX_UNLOCK(mutex) pthread_mutex_unlock(mutex)

#define COND_INIT(cond) pthread_cond_init(cond, NULL)
#define COND_DESTROY(cond) pthread_cond_destroy(cond)

#define COND_WAIT(cond, mutex) pthread_cond_wait(cond, mutex)
#define COND_SIGNAL(cond) pthread_cond_signal(cond)
#define COND_BROADCAST(cond) pthread_cond_broadcast(cond)
#endif

/* ========================================================================
 * Utilitários internos
 * ====================================================================== */

/* A API do header não tem códigos de erro, então falhas são fatais. */
static void fatal(const char *msg) {
    fprintf(stderr, "urban_traffic/thread: %s\n", msg);
    abort();
}

static void *xcalloc(size_t size) {
    void *p = calloc(1, size);
    if (p == NULL) {
        fatal("out of memory");
    }
    return p;
}

/* ========================================================================
 * Thread
 * ====================================================================== */

struct Thread {
    THREAD_T handle;
    ThreadRoutine routine;
    void *args;
    void *result; /* valor retornado pela rotina do usuário */
    bool started;
    bool joined;
};

/*
 * C11 espera `int (*)(void *)`, PThreads espera `void *(*)(void *)`, e a
 * nossa API usa `void *(*)(void *)`. O trampolim adapta e guarda o retorno
 * na própria struct, para que thread_join o devolva nos dois backends.
 */
static THREAD_ROUTINE_RETURN thread_trampoline(void *arg) {
    Thread *thread = arg;
    thread->result = thread->routine(thread->args);
    return 0;
}


Thread *thread_create(void) { return xcalloc(sizeof(Thread)); }

void thread_destroy(Thread *thread) {
    if (thread == NULL) {
        return;
    }
    /* Liberar uma thread ainda em execução seria use-after-free; espera ela. */
    if (thread->started && !thread->joined) {
        thread_join(thread, NULL);
    }
    free(thread);
}

void thread_start(Thread *thread, ThreadRoutine start_routine, void *args) {
    if (thread == NULL || start_routine == NULL) {
        fatal("thread_start: null argument");
    }
    if (thread->started) {
        fatal("thread_start: thread was already started");
    }

    thread->routine = start_routine;
    thread->args = args;
    thread->result = NULL;

    if (THREAD_CREATE(&thread->handle, thread_trampoline, thread) != THREAD_SUCCESS) {
        fatal("Failed to start thread");
    }

    thread->started = true;
}

void thread_join(Thread *thread, void **retval) {
    if (thread == NULL) {
        fatal("thread_join: null thread was passed");
    }

    if (thread->started && !thread->joined) {
        if (THREAD_JOIN(thread->handle) != THREAD_SUCCESS) {
            fatal("Failed to join thread");
        }
        thread->joined = true;
    }

    /* Se nunca foi iniciada, result é NULL (calloc). */
    if (retval != NULL) {
        *retval = thread->result;
    }
}

/* ========================================================================
 * Mutex
 * ====================================================================== */

struct Mutex {
    MUTEX_T handle;
};

Mutex *mutex_create(void) {
    Mutex *mutex = xcalloc(sizeof(Mutex));

    if (MUTEX_INIT(&mutex->handle) != THREAD_SUCCESS) {
        free(mutex);
        fatal("Failed to initialize mutex");
    }
    return mutex;
}

void mutex_destroy(Mutex *mutex) {
    if (mutex == NULL) {
        return;
    }

    MUTEX_DESTROY(&mutex->handle);
    free(mutex);
}

void mutex_lock(Mutex *mutex) {
    if (mutex == NULL) {
        fatal("mutex_lock: null mutex");
    }

    if (MUTEX_LOCK(&mutex->handle) != THREAD_SUCCESS) {
        fatal("Failed to lock mutex");
    }
}

void mutex_unlock(Mutex *mutex) {
    if (mutex == NULL) {
        fatal("mutex_unlock: null mutex");
    }

    if (MUTEX_UNLOCK(&mutex->handle) != THREAD_SUCCESS) {
        fatal("Failed to unlock mutex");
    }
}

/* ========================================================================
 * Variável de condição
 * ====================================================================== */

struct CondVar {
    COND_T handle;
};

CondVar *condvar_create(void) {
    CondVar *cond = xcalloc(sizeof(CondVar));

    if (COND_INIT(&cond->handle) != THREAD_SUCCESS) {
        free(cond);
        fatal("Failed to initialize cond");
    }
    return cond;
}

void condvar_destroy(CondVar *cond) {
    if (cond == NULL) {
        return;
    }

    COND_DESTROY(&cond->handle);
    free(cond);
}

/* O mutex deve estar travado pela thread chamadora. Pode haver spurious
 * wakeups: sempre chame dentro de um `while (!condicao)`. */
void condvar_wait(CondVar *cond, Mutex *mutex) {
    if (cond == NULL || mutex == NULL) {
        fatal("condvar_wait: null argument");
    }

    if (COND_WAIT(&cond->handle, &mutex->handle) != THREAD_SUCCESS) {
        fatal("Failed to wait on cond");
    }
}

void condvar_signal(CondVar *cond) {
    if (cond == NULL) {
        fatal("condvar_signal: null condvar");
    }

    if (COND_SIGNAL(&cond->handle) != THREAD_SUCCESS) {
        fatal("Failed to signal on cond");
    }
}

void condvar_broadcast(CondVar *cond) {
    if (cond == NULL) {
        fatal("condvar_broadcast: null condvar");
    }

    if (COND_BROADCAST(&cond->handle) != THREAD_SUCCESS) {
        fatal("Failed to broadcast on cond");
    }
}
