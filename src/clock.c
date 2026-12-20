/**
 * @file clock.c
 *
 * @author Gabriel Souza
 * @date 2026-06-25
 */

#include <stddef.h>
#include <time.h>

#include "thread.h"
#include "clock.h"
#include "debug.h"
#include "analyzer.h"
#include "signals.h"

/**
 * @internal
 * @brief Estrutura interna do relógio global e os seus mecanismos de sincronização.
 *
 * Implementa uma barreira de duas fases entre a thread do relógio e as
 * threads trabalhadoras: cada thread sinaliza conclusão do tick atual via
 * @c cond_clock (o último a terminar acorda o relógio); o relógio, ao
 * avançar o tick, libera todos os trabalhadores de uma só vez via
 * @c cond_workers (broadcast).
 */
struct Clock {
    size_t current_tick;        /**< Tick atual da simulação. Escrito apenas por clock_update, sob mutex. */
    size_t total_ticks;         /**< Quantidade total de ticks da simulação. */
    size_t completed_count;     /**< Quantidade de trabalhadores que já sinalizaram conclusão do tick atual. */
    size_t total_workers;       /**< Quantidade total de trabalhadores. */
    Mutex *mutex;               /**< Protege current_tick e completed_count. */
    CondVar *cond_clock;        /**< Sinalizada pelo último trabalhadores a concluir o tick; acorda a thread do relógio. */
    CondVar *cond_workers;      /**< Broadcast pela thread do relógio ao avançar o tick; acorda todos os trabalhadores. */
    Thread *thread;             /**< Thread do relógio. */
};


/**
 * @internal
 * @brief Implementação da criação do relógio.
 *
 * Aloca a estrutura e inicializa mutex e variáveis de condição via
 * @c pthread_*_init, encerrando o programa (via @c TRY) em caso de
 * falha de alocação ou inicialização.
 */
Clock *clock_create(const size_t total_workers, const size_t total_ticks) {
    if (total_workers == 0) {
        LOG("Error: parameter 'total_workers' cannot be zero.");
        return NULL;
    }

    if (total_ticks == 0) {
        LOG("Error: parameter 'total_ticks' cannot be zero.");
        return NULL;
    }

    Clock *clock = malloc(sizeof(Clock));

    if (!clock) {
        LOG("Error: failed to allocate memory for 'clock'.");
        return NULL;
    }

    clock->mutex = mutex_create();
    if (!clock->mutex) {
        LOG("Error: failed to create mutex for 'clock'.");
        free(clock);
        return NULL;
    }

    clock->cond_clock = condvar_create();
    if (!clock->cond_clock) {
        LOG("Error: failed to create condvar for 'clock'.");
        mutex_destroy(clock->mutex);
        free(clock);
        return NULL;
    }

    clock->cond_workers = condvar_create();
    if (!clock->cond_workers) {
        LOG("Error: failed to create condvar for 'clock'.");
        condvar_destroy(clock->cond_clock);
        mutex_destroy(clock->mutex);
        free(clock);
        return NULL;
    }

    clock->thread = thread_create();
    if (!clock->thread) {
        LOG("Error: failed to create thread for 'clock'.");
        condvar_destroy(clock->cond_workers);
        condvar_destroy(clock->cond_clock);
        mutex_destroy(clock->mutex);
        free(clock);
        return NULL;
    }

    clock->total_ticks = total_ticks;
    clock->total_workers = total_workers;
    clock->current_tick = 0;
    clock->completed_count = 0;

    return clock;
}


/**
 * @internal
 * @brief Implementação da destruição do relógio.
 *
 * Destrói mutex e variáveis de condição via TRY (que aborta em caso de
 * erro) antes de liberar a memória da estrutura.
 */
void clock_destroy(Clock *clock) {
    if (!clock) {
        LOG("Error: parameter 'clock' is NULL.");
        return;
    }

    thread_destroy(clock->thread);
    mutex_destroy(clock->mutex);
    condvar_destroy(clock->cond_clock);
    condvar_destroy(clock->cond_workers);
    free(clock);
}


/**
 * @internal
 * @brief Implementação da leitura do tick atual.
 *
 * Leitura direta, o valor do tick é constante durante o ciclo.
 * O seu valor só é incrementado após todos as threads trabalhadoras
 * terem terminado o seu processamento.
 */
size_t clock_get_tick(Clock *clock) {
    if (!clock) {
        LOG("Error: parameter 'clock' is NULL.");
        return 0;
    }

    return clock->current_tick;
}


size_t clock_get_total_ticks(Clock *clock) {
    if (!clock) {
        LOG("Error: parameter 'clock' is NULL.");
        return 0;
    }

    return clock->total_ticks;
}


/**
 * @internal
 * @brief Implementação do laço principal da thread do relógio.
 *
 * A cada iteração, bloqueia em @c cond_clock enquanto
 * @c completed_count for menor que @c total_workers — isto é, espera que todos
 * os trabalhadores sinalizem conclusão do tick atual. Ao acordar, zera
 * @c completed_count, incrementa o tick atual e libera todos os trabalhadores de
 * uma vez com @c pthread_cond_broadcast em @c cond_workers.
 *
 * @note O uso de @c while (em vez de @c if) ao redor de @c pthread_cond_wait
 * protege contra despertar repentino (spurious wakeup) de uma thread.
 */
void *clock_routine(void *args) {
    if (!args) {
        LOG("Error: parameter 'args' is NULL.");
        return NULL;
    }

    const ClockDeps *deps = (ClockDeps *)args;

    if (!deps->analyzer) {
        LOG("Error: thread argument 'analyzer' is NULL.");
        return NULL;
    }

    if (!deps->clock) {
        LOG("Error: thread argument 'clock' is NULL.");
        return NULL;
    }

    if (!deps->signals) {
        LOG("Error: thread argument 'signals' is NULL.");
        return NULL;
    }

    Clock *clock = deps->clock;
    Analyzer *analyzer = deps->analyzer;
    Signals *signals = deps->signals;

    for (size_t t = 0; t < clock->total_ticks; t++) {
        LOCK (clock->mutex) {
            while (clock->completed_count < clock->total_workers) {
                condvar_wait(clock->cond_clock, clock->mutex);
            }

            analyzer_swap_buffers(analyzer);
            signals_swap_buffers(signals);
            clock->completed_count = 0;
            clock->current_tick++;

            condvar_broadcast(clock->cond_workers);
        }

        struct timespec sleep_time = {
            .tv_sec = 0,
            .tv_nsec = 750000000L, // (0.75 s)
        };
        nanosleep(&sleep_time, NULL);
    }

    return NULL;
}


void clock_start(Clock *clock, ClockDeps *deps) {
    if (!clock) {
        LOG("Error: parameter 'clock' is NULL.");
        return;
    }

    if (!deps) {
        LOG("Error: parameter 'deps' is NULL.");
        return;
    }

    thread_start(clock->thread, &clock_routine, deps);
}


void clock_join(Clock *clock) {
    if (!clock) {
        LOG("Error: parameter 'clock' is NULL.");
        return;
    }

    thread_join(clock->thread, NULL);
}


/**
 * @internal
 * @brief Implementação da sinalização de conclusão de tick por uma thread trabalhadora.
 *
 * Incrementa @c completed_count sob lock; se o valor atingir a quantidade de
 * trabalhadores, sinaliza @c cond_clock para acordar a thread do relógio. Em seguida,
 * bloqueia em @c cond_workers enquanto o tick atual permanecer igual ao último
 * tick informado pela thread, sem busy-waiting, até o relógio avançar.
 */
void clock_signal(Clock *clock, const size_t tick) {
    if (!clock) {
        LOG("Error: parameter 'clock' is NULL.");
        return;
    }

    LOCK (clock->mutex) {
        clock->completed_count++;

        LOG_IF(clock->completed_count > clock->total_workers,
            "Warning: 'clock->completed_count' have been corrupted\n."
            "Max: %zu,\ncompleted_count: %zu.",
            clock->total_workers, clock->completed_count);


        if (clock->completed_count == clock->total_workers) {
            condvar_signal(clock->cond_clock);
        }

        while (clock->current_tick == tick) {
            condvar_wait(clock->cond_workers, clock->mutex);
        }
    }
}
