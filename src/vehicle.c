/**
 * @file vehicle.c
 *
 * @brief Implementação do estado e das regras de deslocamento de um veículo.
 *
 * @author José Dhonatan
 * @author Leticía Dias
 *
 * @date 2026-06-25
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <time.h>

#include "clock.h"
#include "debug.h"
#include "map.h"
#include "signals.h"
#include "vehicle.h"

/**
 * @internal
 * @brief Representa o estado de um veículo num dado instante da simulação.
 */
struct Vehicle {
    int id;              /**< Identificador único do veículo. */
    MapCoord position;   /**< Posição atual na malha do mapa. */
    Direction direction; /**< Direção de movimento atual. */
    VehicleType type;    /**< Tipo do veículo (define velocidade e prioridade). */
    unsigned seed;       /**< Semente própria para rand_r (evita data race). */
};


static Direction find_direction_from_tile(TileType tile_type, unsigned *seed);
static MapCoord find_next_position(const Vehicle *vehicle);

static bool should_move_now(const Vehicle *vehicle, const Clock *clock);
static bool is_adjacent(const Map *map, const Vehicle *vehicle, MapCoord target);
static bool is_overtaking(const Map *map, const Vehicle *vehicle, MapCoord target);

/*
 * ============================================================================
 * API
 * ============================================================================
 */

Vehicle *vehicle_create(const Map *map, const int id) {
    Vehicle *vehicle = malloc(sizeof(Vehicle));
    if (!vehicle) {
        LOG("Error: failed to allocate memory for 'vehicle'");
        return nullptr;
    }

    vehicle->id = id;
    vehicle->seed = (unsigned)time(nullptr) ^ ((unsigned)id * 2654435761u);

    if (id == 0) {
        vehicle->type = AMBULANCE;
    } else {
        switch ((id - 1) % 3) {
            case 0:     vehicle->type = CAR_FAST;       break;
            case 1:     vehicle->type = CAR_MEDIUM;     break;
            case 2:     vehicle->type = CAR_SLOW;       break;
            default:    vehicle->type = NO_VEHICLE;     break;
        }
    }

    if (vehicle->type == NO_VEHICLE) {
        LOG("Error: 'vehicle->type' have not been properly defined.");
        free(vehicle);
        return nullptr;
    }

    vehicle->position = map_reserve_spawn_point(map);

    if (vehicle->position.x == NULL_COORD.x ||
        vehicle->position.y == NULL_COORD.y) {
        free(vehicle);
        return nullptr;
    }

    const TileType tile = map_get_tile_type(map, vehicle->position);
    vehicle->direction = find_direction_from_tile(tile, &vehicle->seed);

    if (vehicle->direction == DIRECTION_NONE) {
        LOG("Error: 'vehicle->direction' have not been properly defined.");
        free(vehicle);
        return nullptr;
    }

    return vehicle;
}

void vehicle_destroy(Vehicle *vehicle) {
    if (!vehicle) {
        LOG("Error: parameter 'vehicle' cannot be NULL.");
        return;
    }

    free(vehicle);
}

MovementRequest vehicle_plan_move(const Vehicle *vehicle, const Map *map,
                                  const Clock *clock, const Signals *signals) {
    MovementRequest request = {
        .from   = NULL_COORD,
        .to     = NULL_COORD,
        .status = REQUEST_PENDING,
    };

    if (!vehicle || !map || !clock || !signals) {
        LOG("Error: vehicle_plan_move received a NULL argument.");
        return request;
    }

    MapCoord target = vehicle->position;

    // Verifica se o veículo DEVE e PODE tentar se mover neste tick
    if (should_move_now(vehicle, clock)) {
        const MapCoord intended = find_next_position(vehicle);

        // Validações locais (fronteiras e física), da mais barata à mais cara
        if (!map_is_within_bounds(map, intended)) {
            LOG("Warning: vehicle(%d) tried to go out of the map bounds.", vehicle->id);
        }
        else if (!is_adjacent(map, vehicle, intended)) {
            LOG("Warning: vehicle(%d) tried an illegal teleport (not adjacent).", vehicle->id);
        }
        else if (is_overtaking(map, vehicle, intended)) {
            LOG("Info: vehicle(%d) detected forbidden overtaking scheme.", vehicle->id);
        }
        else if (map_get_tile_type(map, intended) == TILE_WAIT &&
                 signals_get_color(signals, intended) != TRAFFIC_LIGHT_GREEN) {
            /* Semáforo não está verde: o veículo aguarda na posição atual. */
        }
        else {
            target = intended;
        }
    }

    request.from = vehicle->position;
    request.to   = target;
    return request;
}

void vehicle_move_to(Vehicle *vehicle, const Map *map, const MapCoord target) {
    if (!vehicle || !map) {
        LOG("Error: vehicle_move_to received a NULL argument.");
        return;
    }

    vehicle->position = target;

    // Atualiza a direção com base no novo tile
    const TileType tile = map_get_tile_type(map, vehicle->position);
    const Direction new_direction = find_direction_from_tile(tile, &vehicle->seed);

    if (new_direction != DIRECTION_NONE) {
        vehicle->direction = new_direction;
    }
}

MapCoord vehicle_priority_coord(const Vehicle *vehicle) {
    MapCoord priority = NULL_COORD;

    if (!vehicle || vehicle->type != AMBULANCE) {
        return priority;
    }

    switch (vehicle->direction) {
        case DIRECTION_LEFT:
        case DIRECTION_RIGHT:
            priority.y = vehicle->position.y;
            break;

        case DIRECTION_UP:
        case DIRECTION_DOWN:
            priority.x = vehicle->position.x;
            break;

        default:
            break;
    }

    return priority;
}

int vehicle_get_id(const Vehicle *vehicle) {
    return vehicle ? vehicle->id : VEHICLE_NULL_ID;
}

MapCoord vehicle_get_position(const Vehicle *vehicle) {
    if (!vehicle) {
        return NULL_COORD;
    }

    return vehicle->position;
}

VehicleType vehicle_get_type(const Vehicle *vehicle) {
    if (!vehicle) {
        return NO_VEHICLE;
    }

    return vehicle->type;
}

Direction vehicle_get_direction(const Vehicle *vehicle) {
    if (!vehicle) {
        return DIRECTION_NONE;
    }

    return vehicle->direction;
}


/**
 * @internal
 * @brief Deriva a direção de movimento a partir do tipo de tile.
 *
 * Mapeia os quatro tipos de via direcional (TILE_ROAD_*) para a Direction
 * correspondente. Em tiles de curva (TILE_TURN_*), decide aleatoriamente
 * se o veículo faz a curva.
 *
 * @param tile_type Tipo de tile a ser interpretado.
 * @param seed Semente do veículo, usada por @c rand_r.
 * @return A direção correspondente, ou DIRECTION_NONE se o tile não definir
 *         um sentido (ex: TILE_ROAD, TILE_WAIT, TILE_BLOCKED) ou se o
 *         veículo optar por não virar.
 */
static Direction find_direction_from_tile(const TileType tile_type, unsigned *seed) {
    const bool should_turn = rand_r(seed) % 2 == 0;

    switch (tile_type) {
        case TILE_ROAD_UP:      return DIRECTION_UP;
        case TILE_ROAD_DOWN:    return DIRECTION_DOWN;
        case TILE_ROAD_LEFT:    return DIRECTION_LEFT;
        case TILE_ROAD_RIGHT:   return DIRECTION_RIGHT;

        case TILE_TURN_UP:      return should_turn ? DIRECTION_UP    : DIRECTION_NONE;
        case TILE_TURN_DOWN:    return should_turn ? DIRECTION_DOWN  : DIRECTION_NONE;
        case TILE_TURN_LEFT:    return should_turn ? DIRECTION_LEFT  : DIRECTION_NONE;
        case TILE_TURN_RIGHT:   return should_turn ? DIRECTION_RIGHT : DIRECTION_NONE;

        default:                return DIRECTION_NONE;
    }
}

/**
 * @internal
 * @brief Projeta a coordenada seguinte no mapa com base na direção atual.
 *
 * @param vehicle Veículo cuja posição e direção servem de base.
 * @return A coordenada adjacente na direção do veículo, ou a posição
 *         atual inalterada caso a direção seja inválida/nula.
 *
 * @warning Não verifica limites do mapa; a validação é do chamador.
 * @see map_is_within_bounds()
 */
static MapCoord find_next_position(const Vehicle *vehicle) {
    MapCoord next = vehicle->position;

    switch (vehicle->direction) {
        case DIRECTION_UP:      next.y--;   break;
        case DIRECTION_DOWN:    next.y++;   break;
        case DIRECTION_LEFT:    next.x--;   break;
        case DIRECTION_RIGHT:   next.x++;   break;
        default:                            break;
    }

    return next;
}

/**
 * @internal
 * @brief Verifica se o veículo está autorizado a mover-se no tick atual
 *        com base na sua velocidade.
 *
 * @return true para ambulância e carro rápido (todo tick), carro médio em
 *         ticks múltiplos de 2 e carro lento em ticks múltiplos de 4.
 * @return false se o veículo for NULL, de tipo inválido ou se a condição
 *         de tick não for satisfeita.
 */
static bool should_move_now(const Vehicle *vehicle, const Clock *clock) {
    if (!vehicle) return false;

    const size_t current_tick = clock_get_tick(clock);

    switch (vehicle->type) {
        case AMBULANCE:     return true;
        case CAR_FAST:      return true;
        case CAR_MEDIUM:    return current_tick % 2 == 0;
        case CAR_SLOW:      return current_tick % 4 == 0;
        default:            return false;
    }
}

/**
 * @internal
 * @brief Verifica se a célula destino é um vizinho ortogonal direto.
 *
 * @return true se o destino estiver dentro do mapa e a exatamente 1 unidade
 *         de distância ortogonal da posição atual.
 * @return false se algum ponteiro for NULL, o destino estiver fora dos
 *         limites, ou o movimento for diagonal/nulo.
 */
static bool is_adjacent(const Map *map, const Vehicle *vehicle, const MapCoord target) {
    if (!map || !vehicle) return false;

    if (map_is_within_bounds(map, target) == false) {
        return false;
    }

    const MapCoord current = vehicle->position;

    const int diff_x = abs(target.x - current.x);
    const int diff_y = abs(target.y - current.y);

    return diff_x + diff_y == 1;
}

/**
 * @internal
 * @brief Determina se o movimento pretendido caracteriza ultrapassagem
 *        lateral proibida em vias de sentido único.
 *
 * @return true se o veículo estiver numa via vertical estrita (`^`/`v`) e
 *         tentar mover-se para os lados, ou numa via horizontal estrita
 *         (`<`/`>`) e tentar mover-se para cima/baixo.
 * @return false se o veículo for NULL, estiver em cruzamento (TILE_ROAD)
 *         ou ponto de espera (TILE_WAIT), ou seguir o fluxo da via.
 */
static bool is_overtaking(const Map *map, const Vehicle *vehicle, const MapCoord target) {
    if (!vehicle) return false;

    const MapCoord current_position = vehicle->position;
    const TileType current_tile = map_get_tile_type(map, current_position);

    // Interseções e pontos de espera permitem conversões/mudanças livres
    if (current_tile == TILE_ROAD || current_tile == TILE_WAIT) {
        return false;
    }

    if (current_tile == TILE_ROAD_UP || current_tile == TILE_ROAD_DOWN) {
        if (target.x != current_position.x) {
            return true;
        }
    }

    if (current_tile == TILE_ROAD_LEFT || current_tile == TILE_ROAD_RIGHT) {
        if (target.y != current_position.y) {
            return true;
        }
    }

    return false;
}
