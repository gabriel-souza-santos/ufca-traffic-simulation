/**
 * @file analyzer.c
 * @brief Implementação do analisador de requisições de movimento dos veículos.
 *
 * Este módulo centraliza a validação de todas as tentativas de movimento
 * dos veículos em cada tick da simulação, operando como árbitro entre as
 * threads dos veículos e o estado do mapa.

 * @date 2026-07-04
 */

#include <stdlib.h>
#include <string.h>

#include "thread.h"
#include "analyzer.h"
#include "clock.h"
#include "debug.h"
#include "map.h"
#include "fleet.h"


/**
 * @internal
 * @brief Estado interno do analisador e mecanismos de concorrência.
 *
 * Utiliza a técnica de Double Buffering para as requisições:
 * - O buffer 'active_request' recebe os pedidos do tick atual.
 * - O buffer inativo guarda a história do tick anterior para leitura sem lock (ex: renderizador).
 *
 * A concorrência é tratada de forma granular: cada veículo possui seu próprio
 * slot de mutex e variável de condição (`slot_mutex`, `slot_cond`). Isso evita
 * disputa de acesso (lock contention) quando dezenas de veículos tentam submeter
 * suas requisições simultaneamente.
 */
struct Analyzer {
    MovementRequest requests[2][VEHICLE_COUNT];

    Mutex *slot_mutex[VEHICLE_COUNT];
    CondVar *slot_cond[VEHICLE_COUNT];

    Mutex *analyzer_mutex;
    CondVar *analyzer_cond;
    Thread *thread;

    size_t pending_count;
    int active_request;
};

Analyzer *analyzer_create(void) {
    Analyzer *analyzer = malloc(sizeof(Analyzer));
    if (!analyzer) {
        LOG("Error: failed to allocate memory for 'analyzer'.");
        return NULL;
    }

    for (int i = 0; i < VEHICLE_COUNT; i++) {
        analyzer->slot_mutex[i] = mutex_create();
        if (!analyzer->slot_mutex[i]) {
            LOG("Error: failed to create mutex for slot %d.", i);
            analyzer_destroy(analyzer);
            return NULL;
        }

        analyzer->slot_cond[i] = condvar_create();
        if (!analyzer->slot_cond[i]) {
            LOG("Error: failed to create condvar for slot %d.", i);
            analyzer_destroy(analyzer);
            return NULL;
        }

        analyzer->requests[0][i] = (MovementRequest){.status = REQUEST_EMPTY};
        analyzer->requests[1][i] = (MovementRequest){.status = REQUEST_EMPTY};
    }

    analyzer->analyzer_mutex = mutex_create();
    if (!analyzer->analyzer_mutex) {
        LOG("Error: failed to create analyzer mutex.");
        analyzer_destroy(analyzer);
        return NULL;
    }

    analyzer->analyzer_cond = condvar_create();
    if (!analyzer->analyzer_cond) {
        LOG("Error: failed to create analyzer condvar.");
        analyzer_destroy(analyzer);
        return NULL;
    }

    analyzer->active_request = 0;
    analyzer->pending_count = 0;

    return analyzer;
}

void analyzer_destroy(Analyzer *analyzer) {
    if (!analyzer) {
        LOG("Warning: parameter 'analyzer' is NULL.");
        return;
    }

    for (int i = 0; i < VEHICLE_COUNT; i++) {
        mutex_destroy(analyzer->slot_mutex[i]);
        condvar_destroy(analyzer->slot_cond[i]);
    }

    thread_destroy(analyzer->thread);
    mutex_destroy(analyzer->analyzer_mutex);
    condvar_destroy(analyzer->analyzer_cond);

    free(analyzer);
}

void analyzer_request(Analyzer *analyzer, const int id, MovementRequest request) {
    if (!analyzer) {
        LOG("Error: parameter 'analyzer' is NULL.");
        return;
    }

    if (id < 0 || id >= VEHICLE_COUNT) {
        LOG("Error: invalid id: %d. Must be between 0 and %d.",
            id, VEHICLE_COUNT - 1);
        return;
    }

    // Obtem o slot ativo (valor só é alterado ao final do tick, após todos term acabdo o processamento)
    const int active = analyzer->active_request;

    // Registra a requisição no slot
    LOCK (analyzer->slot_mutex[id]) {
        request.status = REQUEST_PENDING;
        analyzer->requests[active][id] = request;
    }

    // Incrementa contador e acorda o analisador se todos submeteram
    LOCK (analyzer->analyzer_mutex) {
        analyzer->pending_count++;
        if (analyzer->pending_count == VEHICLE_COUNT) {
            condvar_signal(analyzer->analyzer_cond);
        }
    }

    // Readquire slot_mutex para dormir
    LOCK (analyzer->slot_mutex[id]) {
        while (analyzer->requests[active][id].status == REQUEST_PENDING) {
            condvar_wait(analyzer->slot_cond[id], analyzer->slot_mutex[id]);
        }
    }
}

void analyzer_swap_buffers(Analyzer *analyzer) {
    if (!analyzer) {
        LOG("Error: parameter 'analyzer' is NULL.");
        return;
    }

    LOCK (analyzer->analyzer_mutex) {
        analyzer->active_request = analyzer->active_request? 0 : 1;
        for (int i = 0; i < VEHICLE_COUNT; i++) {
            analyzer->requests[analyzer->active_request][i].status = REQUEST_EMPTY;
        }
    }
}

void *analyzer_routine(void *args) {
    if (!args) {
        LOG("Error: parameter 'analyzer_args' is NULL.");
        return NULL;
    }
    const AnalyzerDeps *deps = (AnalyzerDeps *)args;

    if (!deps->analyzer) {
        LOG("Error: thread argument 'analyzer' is NULL.");
        return NULL;
    }

    if (!deps->clock) {
        LOG("Error: thread argument 'clock' is NULL.");
        return NULL;
    }

    if (!deps->map) {
        LOG("Error: thread argument 'map' is NULL.");
        return NULL;
    }

    Analyzer *analyzer = deps->analyzer;
    Map *map = deps->map;
    Clock *clock = deps->clock;

    const size_t map_width = map_get_width(map);
    const size_t map_height = map_get_height(map);

    /**
     * @internal
     * Matriz de resolução de conflitos de destino (VLA - Variable Length Array).
     * * Mapeia fisicamente o grid para garantir que dois ou mais veículos
     * não tentem ocupar o mesmo (x,y) simultaneamente no mesmo tick.
     * * @note Alocado na stack (Pilha). Como as dimensões são contidas (ex: max 255x255)
     * e um bool ocupa 1 byte, o consumo máximo é de ~65KB, o que é perfeitamente
     * seguro contra stack overflows em threads POSIX padrões (normalmente 2MB a 8MB).
     */
    bool destinations[map_width][map_height];

    const size_t total_ticks = clock_get_total_ticks(clock);
    for (size_t t = 0; t < total_ticks; t++) {
        // Faz reset das requisições (sizeof é avaliado em runtime)
        memset(destinations, false, sizeof(destinations));

        int active;
        LOCK (analyzer->analyzer_mutex) {
            while (analyzer->pending_count < VEHICLE_COUNT) {
                condvar_wait(analyzer->analyzer_cond, analyzer->analyzer_mutex);
            }
            analyzer->pending_count = 0;
            active = analyzer->active_request;
        }

        // Análise das requisições
        for (int i = 0; i < VEHICLE_COUNT; i++) {
            mutex_lock(analyzer->slot_mutex[i]);

            MovementRequest *request = &analyzer->requests[active][i];

            // Se o slot não está pendente, destrava e pula o veículo
            if (request->status != REQUEST_PENDING) {
                mutex_unlock(analyzer->slot_mutex[i]);
                continue;
            }

            const bool is_idle = request->from.x == request->to.x &&
                                 request->from.y == request->to.y;

            const bool is_occupied = destinations[request->to.x][request->to.y];

            if (is_idle) {
                destinations[request->to.x][request->to.y] = true;
                request->status = REQUEST_APPROVED;
            }
            else if (is_occupied) {
                request->status = REQUEST_DENIED;
            }
            else if (map_transfer_occupant(map, request->from, request->to)) {
                // Mapa aceitou a transferência física do veículo
                destinations[request->to.x][request->to.y] = true;
                request->status = REQUEST_APPROVED;
            }
            else {
                // Mapa recusou
                request->status = REQUEST_DENIED;
            }

            // Acorda o veículo correspondente e libera o seu slot mutex
            condvar_signal(analyzer->slot_cond[i]);
            mutex_unlock(analyzer->slot_mutex[i]);
        }

        // Dorme e espera o próximo tick
        const size_t tick = clock_get_tick(clock);
        clock_signal(clock, tick);
    }

    return NULL;
}


void analyzer_start(Analyzer *analyzer, AnalyzerDeps *deps) {
    if (!analyzer) {
        LOG("Error: parameter 'analyzer' is NULL.");
        return;
    }

    if (!deps) {
        LOG("Error: parameter 'deps' is NULL.");
        return;
    }

    thread_start(analyzer->thread, &analyzer_routine, deps);
}

void analyzer_join(Analyzer *analyzer) {
    if (!analyzer || !analyzer->thread) return;

    thread_join(analyzer->thread, NULL);
}

RequestStatus analyzer_get_status(Analyzer *analyzer, int id) {
    if (!analyzer) {
        LOG("Error: parameter 'analyzer' is NULL.");
        return REQUEST_EMPTY;
    }

    if (id < 0 || id >= VEHICLE_COUNT) {
        LOG("Error: invalid id: %d. Must be between 0 and %d.",
            id, VEHICLE_COUNT - 1);
        return REQUEST_EMPTY;
    }

    const int active = analyzer->active_request;
    RequestStatus status;

    LOCK (analyzer->slot_mutex[id]) {
        status = analyzer->requests[active][id].status;
    }

    return status;
}

MovementRequest *analyzer_get_previous_requests(Analyzer *analyzer) {
    if (!analyzer) {
        LOG("Error: parameter 'analyzer' is NULL.");
        return NULL;
    }

    const int inactive = 1 - analyzer->active_request;
    return analyzer->requests[inactive];
}
