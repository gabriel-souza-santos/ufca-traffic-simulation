/**
 * @file renderer.c
 *
 * @date 2026-04-07
 */

#include <stdlib.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>

#include "thread.h"
#include "renderer.h"
#include "clock.h"
#include "fleet.h"
#include "map.h"
#include "debug.h"
#include "signals.h"

/**
 * @internal
 * @brief Estado interno do renderizador ASCII simplificado.
 */
struct Renderer {
    RendererDeps deps;
    size_t tile_width;  /**< Largura de cada célula em caracteres. */
    size_t tile_height; /**< Altura de cada célula em linhas. */

    uint8_t *vehicle_assets[VEHICLE_TYPE_COUNT - 1][DIRECTION_COUNT - 1];
    uint8_t *tile_assets[TILE_TYPE_COUNT];
    uint8_t *signals_assets[3]; /* RED, GREEN, YELLOW. */

    char *buffer; /**< Buffer linear string (com terminação '\0') para renderização estável */

    size_t buffer_width;  /**< Largura total da tela em caracteres (tile_width * map_width). */
    size_t buffer_height; /**< Altura total da tela em linhas (tile_height * map_height). */

    Thread *thread; /**< Thread do renderizador. */
};


static int tile_type_to_index(const TileType type);
static int traffic_light_color_to_index(const TrafficLightColor color);

static uint8_t *load_asset_from_file(const char *file_name, size_t tile_width, size_t tile_height);
static uint8_t *load_asset_from_string(const char *sprite_data, size_t tile_width, size_t tile_height);

static void renderer_clear_internal_buffer(const Renderer *renderer);
static void renderer_write_tile(const Renderer *renderer, size_t x, size_t y, const uint8_t *asset);
static const uint8_t *renderer_get_vehicle_asset(const Renderer *renderer, VehicleType type, Direction direction);

static void *renderer_routine(void *args);

/* ============================================================================
 * API Pública
 * ============================================================================ */

Renderer *renderer_create(const Map *map, const size_t tile_width, const size_t tile_height) {
    RETURN_IF_NULL(map, nullptr);

    if (tile_width == 0) {
        LOG("Error: 'tile_width' cannot be 0.");
        return nullptr;
    }

    if (tile_height == 0) {
        LOG("Error: 'tile_height' cannot be 0.");
        return nullptr;
    }

    Renderer *renderer = malloc(sizeof(Renderer));
    RETURN_IF_ALLOC_FAIL(renderer, nullptr);

    renderer->tile_width  = tile_width;
    renderer->tile_height = tile_height;
    renderer->buffer_width  = tile_width  * map_get_width(map);
    renderer->buffer_height = tile_height * map_get_height(map);
    renderer->deps = (RendererDeps){0};

    renderer->thread = thread_create();
    GOTO_IF_ALLOC_FAIL(renderer->thread, cleanup);

    /* Tamanho exato da string: (largura + '\n') * altura + '\0' de terminação */
    const size_t buffer_size = (renderer->buffer_width + 1) * renderer->buffer_height + 1;

    renderer->buffer = malloc(buffer_size);
    GOTO_IF_ALLOC_FAIL(renderer->buffer, cleanup);

    memset(renderer->tile_assets, 0, sizeof(renderer->tile_assets));
    memset(renderer->vehicle_assets, 0, sizeof(renderer->vehicle_assets));
    memset(renderer->signals_assets, 0, sizeof(renderer->signals_assets));

    return renderer;

    cleanup:
        renderer_destroy(renderer);
        return nullptr;
}

void renderer_destroy(Renderer *renderer) {
    if (!renderer) return;

    free(renderer->buffer);
    thread_destroy(renderer->thread);

    for (int i = 0; i < TILE_TYPE_COUNT; i++) {
        free(renderer->tile_assets[i]);
    }

    for (int i = 0; i < 3; i++) {
        free(renderer->signals_assets[i]);
    }

    for (size_t i = 0; i < VEHICLE_TYPE_COUNT - 1; i++) {
        for (size_t j = 0; j < DIRECTION_COUNT - 1; j++) {
            free(renderer->vehicle_assets[i][j]);
        }
    }

    free(renderer);
}

void renderer_start(Renderer *renderer, RendererDeps *deps) {
    RETURN_VOID_IF_NULL(renderer);
    RETURN_VOID_IF_NULL(deps);
    RETURN_VOID_IF_NULL(renderer->thread);

    renderer->deps = *deps;
    thread_start(renderer->thread, &renderer_routine, renderer);
}

void renderer_join(Renderer *renderer) {
    RETURN_VOID_IF_NULL(renderer);
    RETURN_VOID_IF_NULL(renderer->thread);

    thread_join(renderer->thread, NULL);
}

void renderer_load_tile_asset(Renderer *renderer, const TileType type, const char *file_name) {
    if (!renderer || !file_name) return;

    const int mapped_index = tile_type_to_index(type);
    if (mapped_index < 0) return;

    uint8_t *asset = load_asset_from_file(file_name, renderer->tile_width,  renderer->tile_height);
    if (!asset) return;

    free(renderer->tile_assets[mapped_index]);
    renderer->tile_assets[mapped_index] = asset;
}


void renderer_load_tile_asset_multi(Renderer *renderer, const char *file_name, const TileType *types, const int count) {
    if (!renderer || !file_name || !types || count <= 0) return;

    uint8_t *source = load_asset_from_file(file_name, renderer->tile_width,  renderer->tile_height);
    if (!source) return;

    for (int i = 0; i < count; i++) {
        const int index = tile_type_to_index(types[i]);
        if (index < 0) continue;

        const size_t asset_size = renderer->tile_width * renderer->tile_height;

        uint8_t *copy = malloc(asset_size);
        if (!copy) continue;

        memcpy(copy, source, asset_size);
        free(renderer->tile_assets[index]);
        renderer->tile_assets[index] = copy;
    }

    free(source);
}


void renderer_load_vehicle_asset(Renderer *renderer, const VehicleType type, const Direction direction, const char *file_name) {
    if (!renderer || !file_name) return;
    if (type <= NO_VEHICLE || type >= VEHICLE_TYPE_COUNT) return;
    if (direction <= DIRECTION_NONE || direction >= DIRECTION_COUNT) return;

    uint8_t *asset = load_asset_from_file(file_name, renderer->tile_width,  renderer->tile_height);
    if (!asset) return;

    const int t = (int)type - 1;
    const int d = (int)direction - 1;

    free(renderer->vehicle_assets[t][d]);
    renderer->vehicle_assets[t][d] = asset;
}


void renderer_load_vehicle_asset_all_directions(Renderer *renderer, const VehicleType type, const char *file_name) {
    if (!renderer || !file_name) return;
    if (type <= NO_VEHICLE || type >= VEHICLE_TYPE_COUNT) return;

    uint8_t *source = load_asset_from_file(file_name, renderer->tile_width,  renderer->tile_height);
    if (!source) return;

    const size_t asset_size = renderer->tile_width * renderer->tile_height;
    const int t = (int)type - 1;

    for (size_t d = 0; d < DIRECTION_COUNT - 1; d++) {
        uint8_t *copy = malloc(asset_size);
        if (!copy) continue;

        memcpy(copy, source, asset_size);
        free(renderer->vehicle_assets[t][d]);
        renderer->vehicle_assets[t][d] = copy;
    }

    free(source);
}


void renderer_load_signals_asset(Renderer *renderer, const TrafficLightColor color, const char *file_name) {
    if (!renderer || !file_name) return;

    const int mapped_index = traffic_light_color_to_index(color);
    if (mapped_index < 0) return;

    uint8_t *asset = load_asset_from_file(file_name, renderer->tile_width, renderer->tile_height);
    if (!asset) return;

    free(renderer->signals_assets[mapped_index]);
    renderer->signals_assets[mapped_index] = asset;
}


void renderer_load_tile_asset_from_string(Renderer *renderer, const TileType type, const char *sprite_data) {
    if (!renderer || !sprite_data) return;

    const int mapped_index = tile_type_to_index(type);
    if (mapped_index < 0) return;

    uint8_t *asset = load_asset_from_string(sprite_data, renderer->tile_width, renderer->tile_height);
    if (!asset) return;

    free(renderer->tile_assets[mapped_index]);
    renderer->tile_assets[mapped_index] = asset;
}


void renderer_load_tile_asset_multi_from_string(Renderer *renderer, const char *sprite_data, const TileType *types, const int count) {
    if (!renderer || !sprite_data || !types || count <= 0) return;

    uint8_t *source = load_asset_from_string(sprite_data, renderer->tile_width, renderer->tile_height);
    if (!source) return;

    for (int i = 0; i < count; i++) {
        const int index = tile_type_to_index(types[i]);
        if (index < 0) continue;

        const size_t asset_size = renderer->tile_width * renderer->tile_height;

        uint8_t *copy = malloc(asset_size);
        if (!copy) continue;

        memcpy(copy, source, asset_size);
        free(renderer->tile_assets[index]);
        renderer->tile_assets[index] = copy;
    }

    free(source);
}


void renderer_load_vehicle_asset_from_string(Renderer *renderer, const VehicleType type, const Direction direction, const char *sprite_data) {
    if (!renderer || !sprite_data) return;
    if (type <= NO_VEHICLE || type >= VEHICLE_TYPE_COUNT) return;
    if (direction <= DIRECTION_NONE || direction >= DIRECTION_COUNT) return;

    uint8_t *asset = load_asset_from_string(sprite_data, renderer->tile_width, renderer->tile_height);
    if (!asset) return;

    const int t = (int)type - 1;
    const int d = (int)direction - 1;

    free(renderer->vehicle_assets[t][d]);
    renderer->vehicle_assets[t][d] = asset;
}


void renderer_load_vehicle_asset_all_directions_from_string(Renderer *renderer, const VehicleType type, const char *sprite_data) {
    if (!renderer || !sprite_data) return;
    if (type <= NO_VEHICLE || type >= VEHICLE_TYPE_COUNT) return;

    uint8_t *source = load_asset_from_string(sprite_data, renderer->tile_width, renderer->tile_height);
    if (!source) return;

    const size_t asset_size = renderer->tile_width * renderer->tile_height;
    const int t = (int)type - 1;

    for (size_t d = 0; d < DIRECTION_COUNT - 1; d++) {
        uint8_t *copy = malloc(asset_size);
        if (!copy) continue;

        memcpy(copy, source, asset_size);
        free(renderer->vehicle_assets[t][d]);
        renderer->vehicle_assets[t][d] = copy;
    }

    free(source);
}


void renderer_load_signals_asset_from_string(Renderer *renderer, const TrafficLightColor color, const char *sprite_data) {
    if (!renderer || !sprite_data) return;

    const int mapped_index = traffic_light_color_to_index(color);
    if (mapped_index < 0) return;

    uint8_t *asset = load_asset_from_string(sprite_data, renderer->tile_width, renderer->tile_height);
    if (!asset) return;

    free(renderer->signals_assets[mapped_index]);
    renderer->signals_assets[mapped_index] = asset;
}


/* ============================================================================
 * Funções auxiliares internas
 * ============================================================================ */

static void *renderer_routine(void *args) {
    RETURN_IF_NULL(args, nullptr);

    Renderer *renderer = (Renderer *)args;
    const RendererDeps deps = renderer->deps;

    RETURN_IF_NULL(deps.clock, nullptr);
    RETURN_IF_NULL(deps.map, nullptr);
    RETURN_IF_NULL(deps.fleet, nullptr);
    RETURN_IF_NULL(deps.signals, nullptr);

    const size_t map_width  = map_get_width(deps.map);
    const size_t map_height = map_get_height(deps.map);

    const ClockTick total_ticks = clock_get_total_ticks(deps.clock);
    for (ClockTick t = 0; t < total_ticks; t++) {
        const ClockTick current_tick = clock_get_tick(deps.clock);


        /* Reseta a estrutura do buffer preenchendo-o com espaços e quebras de linha */
        renderer_clear_internal_buffer(renderer);

        /* Redesenho Total: Reconstrói os tiles do mapa de fundo no buffer */
        for (size_t y = 0; y < map_height; y++) {
            for (size_t x = 0; x < map_width; x++) {
                const MapCoord position = {(int)x, (int)y};
                const TileType type = map_get_tile_type(deps.map, position);
                const int index = tile_type_to_index(type);

                const uint8_t *asset =
                    index >= 0 && renderer->tile_assets[index]
                        ? renderer->tile_assets[index]
                        : nullptr;

                renderer_write_tile(renderer, x, y, asset);
            }
        }

        /* Sobreposição: aplica o estado (já validado) dos semáforos por
         * cima das células de espera correspondentes. O buffer retornado
         * é o "inativo" do double buffer do signals, ou seja, um
         * snapshot consistente e congelado do tick anterior. */
        const SignalsBuffer *light_state = signals_get_last_state(deps.signals);

        if (light_state) {
            for (int i = 0; i < light_state->light_count; i++) {
                const SignalsSnapshot snapshot = light_state->lights[i];
                const int light_index = traffic_light_color_to_index(snapshot.color);

                const uint8_t *light_asset =
                    light_index >= 0 ? renderer->signals_assets[light_index]
                                     : nullptr;

                /* Só sobrescreve o tile se houver um asset de fato
                 * carregado para essa cor. Caso contrário, mantemos o
                 * tile de estrada (TILE_WAIT) já desenhado — evitando
                 * apagar a célula com espaços em branco. */
                if (light_asset && map_is_within_bounds(deps.map, snapshot.position)) {
                    renderer_write_tile(renderer, (size_t)snapshot.position.x, (size_t)snapshot.position.y, light_asset);
                }
            }
        }

        /* Sobreposição: Insere TODOS os veículos ativos nas posições atuais */
        for (size_t i = 0; i < VEHICLE_COUNT; i++) {
            const VehicleSnapshot vehicle = fleet_get_snapshot(deps.fleet, i);

            const uint8_t *asset = renderer_get_vehicle_asset(renderer, vehicle.type, vehicle.direction);

            /* Validação de salvaguarda de limites do mapa antes de injetar */
            if (map_is_within_bounds(deps.map, vehicle.position)) {
                renderer_write_tile(renderer, vehicle.position.x, vehicle.position.y, asset);
            }
        }


        if (system("clear") == 0) {
            printf("Tick: %zu\n", current_tick);

            const MapCoord priority = fleet_get_priority_coord(deps.fleet);
            if (priority.x == NULL_COORD.x && priority.y == NULL_COORD.y) {
                printf("Priority X: ---\nPriority Y: ---\n");
            }
            else if (priority.x != NULL_COORD.x && priority.y != NULL_COORD.y) {
                printf("Priority X: %d\nPriority Y: %d\n", priority.x, priority.y);
            }
            else if (priority.x != NULL_COORD.x) {
                printf("Priority X: %d\nPriority Y: ---\n", priority.x);
            }
            else {
                printf("Priority X: ---\nPriority Y: %d\n", priority.y);
            }

            printf("%s", renderer->buffer);
            fflush(stdout); // Limpa o terminal, descarrega a string e sincroniza
        }

        clock_signal(deps.clock, current_tick);
    }

    return nullptr;
}

/**
 * @internal
 * @brief Mapeia um TileType para um índice consecutivo no array tile_assets.
 */
static int tile_type_to_index(const TileType type) {
    switch (type) {
        case TILE_BLOCKED:    return 0;
        case TILE_ROAD_UP:    return 1;
        case TILE_ROAD_DOWN:  return 2;
        case TILE_ROAD_LEFT:  return 3;
        case TILE_ROAD_RIGHT: return 4;
        case TILE_TURN_UP:    return 5;
        case TILE_TURN_DOWN:  return 6;
        case TILE_TURN_LEFT:  return 7;
        case TILE_TURN_RIGHT: return 8;
        case TILE_ROAD:       return 9;
        case TILE_WAIT:       return 10;
        default:              return -1;
    }
}

/**
 * @internal
 * @brief Mapeia uma TrafficLightColor para um índice consecutivo no array
 *        signals_assets.
 *
 * @details
 * TRAFFIC_LIGHT_NONE não possui asset próprio: a ausência de semáforo
 * significa simplesmente que nenhuma sobreposição deve ser desenhada,
 * por isso não recebe índice válido.
 */
static int traffic_light_color_to_index(const TrafficLightColor color) {
    switch (color) {
        case TRAFFIC_LIGHT_RED:    return 0;
        case TRAFFIC_LIGHT_GREEN:  return 1;
        case TRAFFIC_LIGHT_YELLOW: return 2;
        default:                   return -1;
    }
}

/**
 * @internal
 * @brief Lê um arquivo de asset mantendo o alinhamento bidimensional rígido.
 * Preenche com espaços as linhas do arquivo que forem menores que a largura do tile.
 */
static uint8_t *load_asset_from_file(const char *file_name, const size_t tile_width, const size_t tile_height) {
    if (!file_name || tile_width == 0 || tile_height == 0) return NULL;

    const size_t asset_size = tile_width * tile_height;
    FILE *file = fopen(file_name, "r");
    if (!file) {
        LOG("Error: failed to open file '%s'.", file_name);
        return nullptr;
    }

    uint8_t *buffer = malloc(asset_size);
    if (!buffer) {
        LOG("Error: failed to allocate memory for 'buffer'.'");
        fclose(file);
        return nullptr;
    }

    /* Inicializa tudo com espaços para garantir fundos limpos */
    memset(buffer, ' ', asset_size);

    size_t current_row = 0;
    size_t current_column = 0;
    int symbol;

    while ((symbol = fgetc(file)) != EOF && current_row < tile_height) {
        if (symbol == '\r') {
            continue;
        }

        /* O '\n' passa a ser o único e exclusivo delimitador de fim de linha */
        if (symbol == '\n') {
            if (current_column > 0) {
                current_row++;
                current_column = 0;
            }
            continue;
        }

        /* Se ainda couber na largura do tile, insere o caractere */
        if (current_column < tile_width) {
            const size_t target_index = current_row * tile_width + current_column;
            buffer[target_index] = (uint8_t)symbol;
            current_column++;
        }
    }

    fclose(file);
    return buffer;
}


/**
 * @internal
 * @brief Lê um asset a partir de uma string mantendo o alinhamento bidimensional.
 * Preenche com espaços as linhas que forem menores que a largura do tile.
 */
static uint8_t *load_asset_from_string(const char *sprite_data, const size_t tile_width, const size_t tile_height) {
    if (!sprite_data || tile_width == 0 || tile_height == 0) return NULL;

    const size_t asset_size = tile_width * tile_height;
    uint8_t *buffer = malloc(asset_size);
    if (!buffer) {
        LOG("Error: failed to allocate memory for 'buffer' in string loader.");
        return nullptr;
    }

    /* Inicializa tudo com espaços para garantir fundos limpos */
    memset(buffer, ' ', asset_size);

    size_t current_row = 0;
    size_t current_column = 0;

    for (size_t i = 0; sprite_data[i] != '\0' && current_row < tile_height; i++) {
        char symbol = sprite_data[i];

        if (symbol == '\r') {
            continue;
        }

        if (symbol == '\n') {
            /* Permite pular quebras de linha puramente estéticas no início de strings literais */
            if (current_column > 0 || i > 0) {
                current_row++;
                current_column = 0;
            }
            continue;
        }

        /* Se ainda couber na largura do tile, insere o caractere */
        if (current_column < tile_width) {
            const size_t target_index = current_row * tile_width + current_column;
            buffer[target_index] = (uint8_t)symbol;
            current_column++;
        }
    }

    return buffer;
}


/**
 * @internal
 * @brief Limpa o buffer de caracteres preenchendo-o com espaços e aplicando as quebras de linha corretas.
 */
static void renderer_clear_internal_buffer(const Renderer *renderer) {
    size_t out = 0;
    for (size_t row = 0; row < renderer->buffer_height; row++) {
        memset(renderer->buffer + out, ' ', renderer->buffer_width);
        out += renderer->buffer_width;
        renderer->buffer[out++] = '\n';
    }
    renderer->buffer[out] = '\0'; /* Finaliza a string de forma segura */
}

/**
 * @internal
 * @brief Escreve um asset na matriz lógica do buffer de caracteres.
 */
static void renderer_write_tile(const Renderer *renderer, const size_t x, const size_t y, const uint8_t *asset) {
    const size_t row_stride = renderer->buffer_width + 1; /* +1 para o '\n' */

    for (size_t row = 0; row < renderer->tile_height; row++) {
        const size_t buf_offset = (y * renderer->tile_height + row) * row_stride + x * renderer->tile_width;
        const size_t asset_offset = row * renderer->tile_width;

        if (asset) {
            memcpy(renderer->buffer + buf_offset, asset + asset_offset, renderer->tile_width);
        } else {
            memset(renderer->buffer + buf_offset, ' ', renderer->tile_width);
        }
    }
}

/**
 * @internal
 * @brief Retorna o asset de um veículo para uma combinação de tipo e direção.
 */
static const uint8_t *renderer_get_vehicle_asset(const Renderer *renderer, const VehicleType type, const Direction direction) {
    if (type <= NO_VEHICLE || type >= VEHICLE_TYPE_COUNT) return NULL;
    if (direction <= DIRECTION_NONE || direction >= DIRECTION_COUNT) return NULL;

    const int t = (int)type - 1;
    const int d = (int)direction - 1;

    return renderer->vehicle_assets[t][d];
}
