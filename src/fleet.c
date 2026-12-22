/**
 * @file fleet.c
 *
 * @brief Implementação da frota: criação dos veículos, threads, estado
 *        compartilhado e consultas.
 *
 * @date 2026-12-18
 */

#include <stdbool.h>
#include <stddef.h>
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


static bool is_valid_coord(MapCoord coord);
static bool same_coord(const MapCoord a, MapCoord b);

static void refresh_priority_locked(Fleet *fleet);
static void *fleet_vehicle_routine(void *args);


/*
 * ============================================================================
 * Ciclo de vida
 * ============================================================================
 */

Fleet *fleet_create(const Map *map, const size_t vehicle_count) {
    RETURN_IF_NULL(map, nullptr);

    if (vehicle_count == 0) {
        LOG("Error: 'vehicle_count' cannot be 0.");
        return nullptr;
    }

    Fleet *fleet = calloc(1, sizeof *fleet);
    RETURN_IF_ALLOC_FAIL(fleet, nullptr);

    fleet->deps = (FleetDeps){0}; // Será preenchida em fleet_start
    fleet->priority_coord = NULL_COORD;
    fleet->count = 0;

    fleet->vehicles = calloc(vehicle_count, sizeof *fleet->vehicles);
    GOTO_IF_ALLOC_FAIL(fleet->vehicles, cleanup);

    fleet->contexts = calloc(vehicle_count, sizeof *fleet->contexts);
    GOTO_IF_ALLOC_FAIL(fleet->contexts, cleanup);

    fleet->threads = calloc(vehicle_count, sizeof *fleet->threads);
    GOTO_IF_ALLOC_FAIL(fleet->threads, cleanup);

    fleet->mutex = mutex_create();
    GOTO_IF_ALLOC_FAIL(fleet->mutex, cleanup);

    for (size_t i = 0; i < vehicle_count; i++) {
        Vehicle *vehicle = vehicle_create(map, (int)i);
        if (!vehicle) {
            LOG("Error: failed to create vehicle %zu.", i);
            fleet_destroy(fleet);
            return nullptr;
        }

        fleet->vehicles[i] = vehicle;
        fleet->contexts[i] = (VehicleContext){ .fleet = fleet, .vehicle = vehicle };
        fleet->count++; // só conta o que foi efetivamente criado
    }

    // Cria todos os objetos Thread antes de iniciar qualquer um, para que uma
    // falha não deixe veículos rodando sem os demais (o relógio os esperaria).
    for (size_t i = 0; i < fleet->count; i++) {
        fleet->threads[i] = thread_create();
        GOTO_IF_ALLOC_FAIL(fleet->threads[i], cleanup);
    }

    return fleet;

    cleanup:
        fleet_destroy(fleet);
        return nullptr;
}

void fleet_start(Fleet *fleet, FleetDeps *deps) {
    RETURN_VOID_IF_NULL(fleet);
    RETURN_VOID_IF_NULL(deps);

    for (size_t i = 0; i < fleet->count; i++) {
        RETURN_VOID_IF_NULL(fleet->threads[i]);
    }

    if (fleet->running) {
        LOG("Error: fleet is already running.");
        return;
    }

    fleet->deps = *deps; // copia as dependências compartilhadas
    fleet->running = true;

    for (size_t i = 0; i < fleet->count; i++) {
        thread_start(fleet->threads[i], &fleet_vehicle_routine, &fleet->contexts[i]);
    }

    return;
}

void fleet_join(Fleet *fleet) {
    if (!fleet || !fleet->running) {
        return;
    }

    for (size_t i = 0; i < fleet->count; i++) {
        thread_join(fleet->threads[i], nullptr);
        thread_destroy(fleet->threads[i]);
        fleet->threads[i] = nullptr;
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
static void *fleet_vehicle_routine(void *args) {
    RETURN_IF_NULL(args, nullptr);

    VehicleContext *ctx = args;

    RETURN_IF_NULL(ctx->fleet, nullptr);
    RETURN_IF_NULL(ctx->vehicle, nullptr);

    Fleet *fleet = ctx->fleet;
    Vehicle *vehicle = ctx->vehicle;
    const FleetDeps deps = fleet->deps;

    RETURN_IF_NULL(deps.clock, nullptr);
    RETURN_IF_NULL(deps.analyzer, nullptr);
    RETURN_IF_NULL(deps.map, nullptr);
    RETURN_IF_NULL(deps.signals, nullptr);

    const int id = vehicle_get_id(vehicle);
    const bool is_ambulance = vehicle_get_type(vehicle) == AMBULANCE;
    const ClockTick total_ticks = clock_get_total_ticks(deps.clock);

    for (ClockTick t = 0; t < total_ticks; t++) {
        const ClockTick current_tick = clock_get_tick(deps.clock);

        // Só esta thread escreve no próprio veículo, então ler sem lock é seguro.
        const MovementRequest request = vehicle_plan_move(
            vehicle, deps.map, deps.clock, deps.signals);

        // Bloqueia a thread do veículo até que o Analisador decida por todos
        analyzer_request(deps.analyzer, id, request);
        const RequestStatus verdict = analyzer_get_status(deps.analyzer, id);

        if (verdict == REQUEST_APPROVED && !same_coord(request.from, request.to)) {
            LOCK (fleet->mutex) {
                vehicle_move_to(vehicle, deps.map, request.to);

                if (is_ambulance) {
                    refresh_priority_locked(fleet);
                }
            }
        }

        clock_signal(deps.clock, current_tick);
    }

    return nullptr;
}
