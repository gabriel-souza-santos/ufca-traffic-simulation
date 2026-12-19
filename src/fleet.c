/**
 * @file fleet.c
 *
 * @brief Implementação da frota: criação dos veículos, threads, estado
 *        compartilhado e consultas.
 *
 * @date 2026-12-18
 */

#include <stdbool.h>
#include <stdlib.h>

#include "clock.h"
#include "debug.h"
#include "fleet.h"
#include "map.h"
#include "thread.h"
#include "vehicle.h"

/**
 * @internal
 * @brief Argumento passado a cada thread: um veículo e a frota que o possui.
 *
 * Os contextos vivem em @c Fleet::contexts, então os ponteiros passados a
 * @c thread_start permanecem válidos enquanto a frota existir.
 */
typedef struct {
    Fleet *fleet;
    Vehicle *vehicle;
} VehicleContext;

/**
 * @internal
 * @brief Estado da frota.
 */
struct Fleet {
    FleetDeps deps;           /**< Dependências compartilhadas (cópia). */
    size_t count;             /**< Quantidade de veículos criados. */
    Vehicle **vehicles;       /**< Veículos pertencentes à frota. */
    VehicleContext *contexts; /**< Um contexto por thread. */
    Thread **threads;         /**< Uma thread por veículo (NULL fora de execução). */
    Mutex *mutex;             /**< Protege posição/direção dos veículos e priority_coord. */
    MapCoord priority_coord;  /**< Estado global: prioridade de passagem da ambulância. */
    bool running;             /**< true entre fleet_start e fleet_join. */
};

/*
 * ============================================================================
 * Funções internas
 * ============================================================================
 */

static bool is_valid_coord(const MapCoord coord) {
    return coord.x != NULL_COORD.x || coord.y != NULL_COORD.y;
}

static bool same_coord(const MapCoord a, const MapCoord b) {
    return a.x == b.x && a.y == b.y;
}

/**
 * @internal
 * @brief Recalcula @c priority_coord a partir de todas as ambulâncias.
 *
 * @pre O mutex da frota deve estar travado pelo chamador.
 *
 * Vale a primeira ambulância (por id) com coordenada válida. Como o valor é
 * recalculado do zero, várias ambulâncias não se sobrescrevem às cegas.
 */
static void refresh_priority_locked(Fleet *fleet) {
    MapCoord result = NULL_COORD;

    for (size_t i = 0; i < fleet->count; i++) {
        const MapCoord candidate = vehicle_priority_coord(fleet->vehicles[i]);

        if (is_valid_coord(candidate)) {
            result = candidate;
            break;
        }
    }

    fleet->priority_coord = result;
}

/**
 * @internal
 * @brief Rotina executada pela thread de cada veículo.
 *
 * A cada tick: planeja a intenção de movimento (@c vehicle_plan_move),
 * submete ao Analisador, bloqueia até o veredito e, se aprovado, aplica o
 * movimento e atualiza o estado global sob o mutex da frota.
 */
static void *fleet_vehicle_thread(void *arg) {
    VehicleContext *ctx = arg;

    if (!ctx || !ctx->fleet || !ctx->vehicle) {
        LOG("Error: invalid vehicle thread context.");
        return NULL;
    }

    Fleet *fleet = ctx->fleet;
    Vehicle *vehicle = ctx->vehicle;
    const FleetDeps *deps = &fleet->deps;

    const int id = vehicle_get_id(vehicle);
    const bool is_ambulance = vehicle_get_type(vehicle) == AMBULANCE;
    const size_t total_ticks = clock_get_total_ticks(deps->clock);

    for (size_t t = 0; t < total_ticks; t++) {
        const size_t current_tick = clock_get_tick(deps->clock);

        // Só esta thread escreve no próprio veículo, então ler sem lock é seguro.
        const MovementRequest request = vehicle_plan_move(
            vehicle, deps->map, deps->clock, deps->signals);

        // Bloqueia a thread do veículo até que o Analisador decida por todos
        analyzer_request(deps->analyzer, id, request);
        const RequestStatus verdict = analyzer_get_status(deps->analyzer, id);

        if (verdict == REQUEST_APPROVED && !same_coord(request.from, request.to)) {
            LOCK (fleet->mutex) {
                vehicle_move_to(vehicle, deps->map, request.to);

                if (is_ambulance) {
                    refresh_priority_locked(fleet);
                }
            }
        }

        clock_signal(deps->clock, current_tick);
    }

    return NULL;
}

/*
 * ============================================================================
 * Ciclo de vida
 * ============================================================================
 */

Fleet *fleet_create(const FleetDeps *deps, const size_t vehicle_count) {
    if (!deps || vehicle_count == 0) {
        LOG("Error: invalid arguments for 'fleet_create'.");
        return NULL;
    }

    if (!deps->analyzer || !deps->clock || !deps->map || !deps->signals) {
        LOG("Error: all 'deps' fields must be non-NULL.");
        return NULL;
    }

    Fleet *fleet = calloc(1, sizeof *fleet);
    if (!fleet) {
        LOG("Error: failed to allocate memory for 'fleet'.");
        return NULL;
    }

    fleet->deps = *deps;
    fleet->priority_coord = NULL_COORD;
    fleet->vehicles = calloc(vehicle_count, sizeof *fleet->vehicles);
    fleet->contexts = calloc(vehicle_count, sizeof *fleet->contexts);
    fleet->threads  = calloc(vehicle_count, sizeof *fleet->threads);
    fleet->mutex    = mutex_create();

    if (!fleet->vehicles || !fleet->contexts || !fleet->threads || !fleet->mutex) {
        LOG("Error: failed to allocate resources for 'fleet'.");
        fleet_destroy(fleet);
        return NULL;
    }

    for (size_t i = 0; i < vehicle_count; i++) {
        Vehicle *vehicle = vehicle_create(deps->map, (int)i);
        if (!vehicle) {
            LOG("Error: failed to create vehicle %zu.", i);
            fleet_destroy(fleet);
            return NULL;
        }

        fleet->vehicles[i] = vehicle;
        fleet->contexts[i] = (VehicleContext){ .fleet = fleet, .vehicle = vehicle };
        fleet->count++; // só conta o que foi efetivamente criado
    }

    return fleet;
}

bool fleet_start(Fleet *fleet) {
    if (!fleet) {
        LOG("Error: parameter 'fleet' cannot be NULL.");
        return false;
    }

    if (fleet->running) {
        LOG("Error: fleet is already running.");
        return false;
    }

    // Cria todos os objetos Thread antes de iniciar qualquer um, para que uma
    // falha não deixe veículos rodando sem os demais (o relógio os esperaria).
    for (size_t i = 0; i < fleet->count; i++) {
        fleet->threads[i] = thread_create();

        if (!fleet->threads[i]) {
            LOG("Error: failed to create thread for vehicle %zu.", i);

            for (size_t j = 0; j < i; j++) {
                thread_destroy(fleet->threads[j]);
                fleet->threads[j] = NULL;
            }
            return false;
        }
    }

    fleet->running = true;

    for (size_t i = 0; i < fleet->count; i++) {
        thread_start(fleet->threads[i], fleet_vehicle_thread, &fleet->contexts[i]);
    }

    return true;
}

void fleet_join(Fleet *fleet) {
    if (!fleet || !fleet->running) {
        return;
    }

    for (size_t i = 0; i < fleet->count; i++) {
        thread_join(fleet->threads[i], NULL);
        thread_destroy(fleet->threads[i]);
        fleet->threads[i] = NULL;
    }

    fleet->running = false;
}

void fleet_destroy(Fleet *fleet) {
    if (!fleet) {
        return;
    }

    // Nunca libera veículos enquanto as threads ainda os usam.
    if (fleet->running) {
        fleet_join(fleet);
    }

    // Tolera estado parcial: vehicles/threads vêm de calloc, logo as posições
    // não preenchidas são NULL.
    for (size_t i = 0; i < fleet->count; i++) {
        if (fleet->threads && fleet->threads[i]) {
            thread_destroy(fleet->threads[i]);
        }

        if (fleet->vehicles && fleet->vehicles[i]) {
            vehicle_destroy(fleet->vehicles[i]);
        }
    }

    if (fleet->mutex) {
        mutex_destroy(fleet->mutex);
    }

    free(fleet->threads);
    free(fleet->contexts);
    free(fleet->vehicles);
    free(fleet);
}

/*
 * ============================================================================
 * Consultas
 * ============================================================================
 */

size_t fleet_count(const Fleet *fleet) {
    return fleet ? fleet->count : 0;
}

VehicleSnapshot fleet_get_snapshot(const Fleet *fleet, const size_t index) {
    if (!fleet || index >= fleet->count) {
        return VEHICLE_SNAPSHOT_NULL;
    }

    int id = VEHICLE_NULL_ID;
    MapCoord position = NULL_COORD;
    Direction direction = DIRECTION_NONE;
    VehicleType type = NO_VEHICLE;

    LOCK (fleet->mutex) {
        const Vehicle *vehicle = fleet->vehicles[index];

        id = vehicle_get_id(vehicle);
        position = vehicle_get_position(vehicle);
        direction = vehicle_get_direction(vehicle),
        type = vehicle_get_type(vehicle);
    }

    return (VehicleSnapshot) {
        .id = id,
        .position = position,
        .direction = direction,
        .type = type
    };
}

MapCoord fleet_get_position(const Fleet *fleet, const size_t index) {
    return fleet_get_snapshot(fleet, index).position;
}

VehicleType fleet_get_type(const Fleet *fleet, const size_t index) {
    return fleet_get_snapshot(fleet, index).type;
}

Direction fleet_get_direction(const Fleet *fleet, const size_t index) {
    return fleet_get_snapshot(fleet, index).direction;
}

MapCoord fleet_get_priority_coord(const Fleet *fleet) {
    MapCoord priority = NULL_COORD;

    if (!fleet) {
        return priority;
    }

    LOCK (fleet->mutex) {
        priority = fleet->priority_coord;
    }

    return priority;
}
