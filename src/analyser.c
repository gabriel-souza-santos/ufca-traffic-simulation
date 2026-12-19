/**
 * @file analyser.c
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
#include "analyser.h"
#include "clock.h"
#include "debug.h"
#include "map.h"
#include "vehicle.h"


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
struct Analyser {
    MovementRequest requests[2][VEHICLE_COUNT];

    Mutex *slot_mutex[VEHICLE_COUNT];
    CondVar *slot_cond[VEHICLE_COUNT];

    Mutex *analyser_mutex;
    CondVar *analyser_cond;

    size_t pending_count;
    int active_request;
};

Analyser *analyser_new(void) {
    Analyser *analyser = malloc(sizeof(Analyser));
    if (!analyser) {
        LOG("Error: failed to allocate memory for 'analyser'.");
        return NULL;
    }

    for (int i = 0; i < VEHICLE_COUNT; i++) {
        analyser->slot_mutex[i] = mutex_new();
        if (!analyser->slot_mutex[i]) {
            LOG("Error: failed to create mutex for slot %d.", i);
            analyser_destroy(analyser);
            return NULL;
        }

        analyser->slot_cond[i] = condvar_new();
        if (!analyser->slot_cond[i]) {
            LOG("Error: failed to create condvar for slot %d.", i);
            analyser_destroy(analyser);
            return NULL;
        }

        analyser->requests[0][i] = (MovementRequest){.status = REQUEST_EMPTY};
        analyser->requests[1][i] = (MovementRequest){.status = REQUEST_EMPTY};
    }

    analyser->analyser_mutex = mutex_new();
    if (!analyser->analyser_mutex) {
        LOG("Error: failed to create analyser mutex.");
        analyser_destroy(analyser);
        return NULL;
    }

    analyser->analyser_cond = condvar_new();
    if (!analyser->analyser_cond) {
        LOG("Error: failed to create analyser condvar.");
        analyser_destroy(analyser);
        return NULL;
    }

    analyser->active_request = 0;
    analyser->pending_count = 0;

    return analyser;
}

void analyser_destroy(Analyser *analyser) {
    if (!analyser) {
        LOG("Warning: parameter 'analyser' is NULL.");
        return;
    }

    for (int i = 0; i < VEHICLE_COUNT; i++) {
        mutex_destroy(analyser->slot_mutex[i]);
        condvar_destroy(analyser->slot_cond[i]);
    }

    mutex_destroy(analyser->analyser_mutex);
    condvar_destroy(analyser->analyser_cond);

    free(analyser);
}

void analyser_request(Analyser *analyser, const int id, MovementRequest request) {
    if (!analyser) {
        LOG("Error: parameter 'analyser' is NULL.");
        return;
    }

    if (id < 0 || id >= VEHICLE_COUNT) {
        LOG("Error: invalid id: %d. Must be between 0 and %d.",
            id, VEHICLE_COUNT - 1);
        return;
    }

    // Obtem o slot ativo (valor só é alterado ao final do tick, após todos term acabdo o processamento)
    const int active = analyser->active_request;

    // Registra a requisição no slot
    LOCK (analyser->slot_mutex[id]) {
        request.status = REQUEST_PENDING;
        analyser->requests[active][id] = request;
    }

    // Incrementa contador e acorda o analisador se todos submeteram
    LOCK (analyser->analyser_mutex) {
        analyser->pending_count++;
        if (analyser->pending_count == VEHICLE_COUNT) {
            condvar_signal(analyser->analyser_cond);
        }
    }

    // Readquire slot_mutex para dormir
    LOCK (analyser->slot_mutex[id]) {
        while (analyser->requests[active][id].status == REQUEST_PENDING) {
            condvar_wait(analyser->slot_cond[id], analyser->slot_mutex[id]);
        }
    }
}

void analyser_swap_buffers(Analyser *analyser) {
    if (!analyser) {
        LOG("Error: parameter 'analyser' is NULL.");
        return;
    }

    LOCK (analyser->analyser_mutex) {
        analyser->active_request = analyser->active_request? 0 : 1;
        for (int i = 0; i < VEHICLE_COUNT; i++) {
            analyser->requests[analyser->active_request][i].status = REQUEST_EMPTY;
        }
    }
}



void *analyser_update(void *analyser_args) {
    if (!analyser_args) {
        LOG("Error: parameter 'analyser_args' is NULL.");
        return NULL;
    }
    const AnalyserArgs *args = (AnalyserArgs *) analyser_args;

    if (!args->analyser) {
        LOG("Error: thread argument 'analyser' is NULL.");
        return NULL;
    }

    if (!args->clock) {
        LOG("Error: thread argument 'clock' is NULL.");
        return NULL;
    }

    if (!args->map) {
        LOG("Error: thread argument 'map' is NULL.");
        return NULL;
    }

    Analyser *analyser = args->analyser;
    Map *map = args->map;
    Clock *clock = args->clock;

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
        LOCK (analyser->analyser_mutex) {
            while (analyser->pending_count < VEHICLE_COUNT) {
                condvar_wait(analyser->analyser_cond, analyser->analyser_mutex);
            }
            analyser->pending_count = 0;
            active = analyser->active_request;
        }

        // Análise das requisições
        for (int i = 0; i < VEHICLE_COUNT; i++) {
            mutex_lock(analyser->slot_mutex[i]);

            MovementRequest *request = &analyser->requests[active][i];

            // Se o slot não está pendente, destrava e pula o veículo
            if (request->status != REQUEST_PENDING) {
                mutex_unlock(analyser->slot_mutex[i]);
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
            condvar_signal(analyser->slot_cond[i]);
            mutex_unlock(analyser->slot_mutex[i]);
        }

        // Dorme e espera o próximo tick
        const size_t tick = clock_get_tick(clock);
        clock_signal(clock, tick);
    }

    return NULL;
}

RequestStatus analyser_get_status(Analyser *analyser, int id) {
    if (!analyser) {
        LOG("Error: parameter 'analyser' is NULL.");
        return REQUEST_EMPTY;
    }

    if (id < 0 || id >= VEHICLE_COUNT) {
        LOG("Error: invalid id: %d. Must be between 0 and %d.",
            id, VEHICLE_COUNT - 1);
        return REQUEST_EMPTY;
    }

    const int active = analyser->active_request;
    RequestStatus status;

    LOCK (analyser->slot_mutex[id]) {
        status = analyser->requests[active][id].status;
    }

    return status;
}

MovementRequest *analyser_get_previous_requests(Analyser *analyser) {
    if (!analyser) {
        LOG("Error: parameter 'analyser' is NULL.");
        return NULL;
    }

    const int inactive = 1 - analyser->active_request;
    return analyser->requests[inactive];
}
