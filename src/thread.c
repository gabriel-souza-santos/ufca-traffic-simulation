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
#else
#include <pthread.h>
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
#if URBAN_THREAD_BACKEND == URBAN_THREAD_BACKEND_C11
    thrd_t handle;
#else
    pthread_t handle;
#endif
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
#if URBAN_THREAD_BACKEND == URBAN_THREAD_BACKEND_C11
static int thread_trampoline(void *arg) {
    Thread *thread = arg;
    thread->result = thread->routine(thread->args);
    return 0;
}
#else
static void *thread_trampoline(void *arg) {
    Thread *thread = arg;
    thread->result = thread->routine(thread->args);
    return NULL;
}
#endif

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

#if URBAN_THREAD_BACKEND == URBAN_THREAD_BACKEND_C11
    if (thrd_create(&thread->handle, thread_trampoline, thread) != thrd_success) {
        fatal("thrd_create failed");
    }
#else
    if (pthread_create(&thread->handle, NULL, thread_trampoline, thread) != 0) {
        fatal("pthread_create failed");
    }
#endif
    thread->started = true;
}

void thread_join(Thread *thread, void **retval) {
    if (thread == NULL) {
        fatal("thread_join: null thread was passed");
    }

    if (thread->started && !thread->joined) {
#if URBAN_THREAD_BACKEND == URBAN_THREAD_BACKEND_C11
        if (thrd_join(thread->handle, NULL) != thrd_success) {
            fatal("thrd_join failed");
        }
#else
        if (pthread_join(thread->handle, NULL) != 0) {
        fatal("pthread_join failed");
        }
#endif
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
#if URBAN_THREAD_BACKEND == URBAN_THREAD_BACKEND_C11
    mtx_t handle;
#else
    pthread_mutex_t handle;
#endif
};

Mutex *mutex_create(void) {
    Mutex *mutex = xcalloc(sizeof(Mutex));
#if URBAN_THREAD_BACKEND == URBAN_THREAD_BACKEND_C11
    if (mtx_init(&mutex->handle, mtx_plain) != thrd_success) {
        free(mutex);
        fatal("mtx_init failed");
    }
#else
    if (pthread_mutex_init(&mutex->handle, NULL) != 0) {
        free(mutex);
        fatal("pthread_mutex_init failed");
    }
#endif
    return mutex;
}

void mutex_destroy(Mutex *mutex) {
    if (mutex == NULL) {
        return;
    }
#if URBAN_THREAD_BACKEND == URBAN_THREAD_BACKEND_C11
    mtx_destroy(&mutex->handle);
#else
    pthread_mutex_destroy(&mutex->handle);
#endif
    free(mutex);
}

void mutex_lock(Mutex *mutex) {
    if (mutex == NULL) {
        fatal("mutex_lock: null mutex");
    }
#if URBAN_THREAD_BACKEND == URBAN_THREAD_BACKEND_C11
    if (mtx_lock(&mutex->handle) != thrd_success) {
        fatal("mtx_lock failed");
    }
#else
    if (pthread_mutex_lock(&mutex->handle) != 0) {
        fatal("pthread_mutex_lock failed");
    }
#endif
}

void mutex_unlock(Mutex *mutex) {
    if (mutex == NULL) {
        fatal("mutex_unlock: null mutex");
    }
#if URBAN_THREAD_BACKEND == URBAN_THREAD_BACKEND_C11
    if (mtx_unlock(&mutex->handle) != thrd_success) {
        fatal("mtx_unlock failed");
    }
#else
    if (pthread_mutex_unlock(&mutex->handle) != 0) {
        fatal("pthread_mutex_unlock failed");
    }
#endif
}

/* ========================================================================
 * Variável de condição
 * ====================================================================== */

struct CondVar {
#if URBAN_THREAD_BACKEND == URBAN_THREAD_BACKEND_C11
    cnd_t handle;
#else
    pthread_cond_t handle;
#endif
};

CondVar *condvar_create(void) {
    CondVar *cond = xcalloc(sizeof(CondVar));
#if URBAN_THREAD_BACKEND == URBAN_THREAD_BACKEND_C11
    if (cnd_init(&cond->handle) != thrd_success) {
        free(cond);
        fatal("cnd_init failed");
    }
#else
    if (pthread_cond_init(&cond->handle, NULL) != 0) {
        free(cond);
        fatal("pthread_cond_init failed");
    }
#endif
    return cond;
}

void condvar_destroy(CondVar *cond) {
    if (cond == NULL) {
        return;
    }
#if URBAN_THREAD_BACKEND == URBAN_THREAD_BACKEND_C11
    cnd_destroy(&cond->handle);
#else
    pthread_cond_destroy(&cond->handle);
#endif
    free(cond);
}

/* O mutex deve estar travado pela thread chamadora. Pode haver spurious
 * wakeups: sempre chame dentro de um `while (!condicao)`. */
void condvar_wait(CondVar *cond, Mutex *mutex) {
    if (cond == NULL || mutex == NULL) {
        fatal("condvar_wait: null argument");
    }
#if URBAN_THREAD_BACKEND == URBAN_THREAD_BACKEND_C11
    if (cnd_wait(&cond->handle, &mutex->handle) != thrd_success) {
        fatal("cnd_wait failed");
    }
#else
    if (pthread_cond_wait(&cond->handle, &mutex->handle) != 0) {
        fatal("pthread_cond_wait failed");
    }
#endif
}

void condvar_signal(CondVar *cond) {
    if (cond == NULL) {
        fatal("condvar_signal: null condvar");
    }
#if URBAN_THREAD_BACKEND == URBAN_THREAD_BACKEND_C11
    if (cnd_signal(&cond->handle) != thrd_success) {
        fatal("cnd_signal failed");
    }
#else
    if (pthread_cond_signal(&cond->handle) != 0) {
        fatal("pthread_cond_signal failed");
    }
#endif
}

void condvar_broadcast(CondVar *cond) {
    if (cond == NULL) {
        fatal("condvar_broadcast: null condvar");
    }
#if URBAN_THREAD_BACKEND == URBAN_THREAD_BACKEND_C11
    if (cnd_broadcast(&cond->handle) != thrd_success) {
        fatal("cnd_broadcast failed");
    }
#else
    if (pthread_cond_broadcast(&cond->handle) != 0) {
        fatal("pthread_cond_broadcast failed");
    }
#endif
}
