/**
 * @file simulation.c
 *
 * @date 2026-07-05
 */
#include <stdlib.h>
#include <ctype.h>
#include <stdio.h>
#include <time.h>

#include "thread.h"
#include "simulation.h"
#include "analyzer.h"
#include "renderer.h"
#include "map.h"
#include "fleet.h"
#include "clock.h"
#include "debug.h"
#include "signals.h"


#define PATH_MAP_DATA "res/data/map-data.txt"

#define PATH_LIGHT_RED    "res/traffic-light/light-red.txt"
#define PATH_LIGHT_GREEN  "res/traffic-light/light-green.txt"
#define PATH_LIGHT_YELLOW "res/traffic-light/light-yellow.txt"

#define PATH_TILE_ROAD    "res/tile/tile-road.txt"
#define PATH_TILE_BLOCKED "res/tile/tile-blocked.txt"

#define PATH_AMBULANCE_LEFT   "res/vehicle/ambulance-left.txt"
#define PATH_AMBULANCE_RIGHT  "res/vehicle/ambulance-right.txt"
#define PATH_CAR_FAST_LEFT    "res/vehicle/car-fast-left.txt"
#define PATH_CAR_FAST_RIGHT   "res/vehicle/car-fast-right.txt"
#define PATH_CAR_MEDIUM_LEFT  "res/vehicle/car-medium-left.txt"
#define PATH_CAR_MEDIUM_RIGHT "res/vehicle/car-medium-right.txt"
#define PATH_CAR_SLOW_LEFT    "res/vehicle/car-slow-left.txt"
#define PATH_CAR_SLOW_RIGHT   "res/vehicle/car-slow-right.txt"

#define INTERSECTION_COUNT 8

struct Simulation {
    Analyzer *analyzer;
    Clock *clock;
    Map *map;
    Renderer *renderer;
    Signals *signals;
    Fleet *fleet;
};

typedef enum {
    RENDERING_MODE_ASCII_ARTS  = 'A',
    RENDERING_MODE_SINGLE_CHAR = 'C'
} RenderingMode;

static Intersection g_intersections[INTERSECTION_COUNT];

static void cli_prompt_config(size_t *out_ticks, RenderingMode *out_mode);
static void load_vehicle_assets(Renderer *renderer, VehicleType type, const char *path_left, const char *path_right);
static void load_simulation_assets(Renderer *renderer, RenderingMode mode);



/* ============================================================================
 * API Pública
 * ============================================================================ */

Simulation *simulation_create(void) {
    srand(time(NULL));
    DEBUG_INIT("out/debug.log");

    Simulation *simulation = malloc(sizeof(Simulation));
    if (!simulation) {
        LOG("Error: failed to allocate memory for 'simulation'.");
        return NULL;
    }

    /* Valores padrão */
    size_t total_ticks = 100;
    RenderingMode rendering_mode = RENDERING_MODE_ASCII_ARTS;

    /* Invoca a interface de linha de comando para sobrescrever os padrões se desejado */
    cli_prompt_config(&total_ticks, &rendering_mode);

    /* Dimensões da célula dependem do modo de renderização escolhido */
    const bool is_ascii_art_mode = rendering_mode == RENDERING_MODE_ASCII_ARTS;
    const size_t tile_width      = is_ascii_art_mode? 16 : 3;
    const size_t tile_height     = is_ascii_art_mode? 4  : 1;
    const size_t total_workers   = VEHICLE_COUNT + 3; /* analyzer, renderer, signals */

    simulation->analyzer = analyzer_create();
    simulation->clock    = clock_create(total_workers, total_ticks);
    simulation->map      = map_create(PATH_MAP_DATA);
    simulation->renderer = renderer_create(simulation->map, tile_width, tile_height);
    simulation->signals  = signals_create(simulation->map, INTERSECTION_COUNT, g_intersections);
    simulation->fleet    = fleet_create(simulation->map, VEHICLE_COUNT);

    load_simulation_assets(simulation->renderer, rendering_mode);

    return simulation;
}

void simulation_run(Simulation *simulation) {
    if (!simulation || !simulation->analyzer || !simulation->clock ||
        !simulation->map || !simulation->renderer || !simulation->signals) {
        LOG("Error: critical simulation components are missing.");
        return;
    }

    system("clear");

    clock_start(simulation->clock, &(ClockDeps){
        .clock    = simulation->clock,
        .analyzer = simulation->analyzer,
        .signals  = simulation->signals,
    });

    analyzer_start(simulation->analyzer, &(AnalyzerDeps){
        .analyzer = simulation->analyzer,
        .clock    = simulation->clock,
        .map      = simulation->map,
    });

    signals_start(simulation->signals, &(SignalsDeps){
        .signals  = simulation->signals,
        .clock    = simulation->clock,
        .map      = simulation->map,
        .fleet    = simulation->fleet,
    });

    renderer_start(simulation->renderer, &(RendererDeps){
        .analyzer = simulation->analyzer,
        .clock    = simulation->clock,
        .map      = simulation->map,
        .renderer = simulation->renderer,
        .fleet    = simulation->fleet,
        .signals  = simulation->signals,
    });

    fleet_start(simulation->fleet, &(FleetDeps){
        .clock    = simulation->clock,
        .map      = simulation->map,
        .analyzer = simulation->analyzer,
        .signals  = simulation->signals,
    });

    clock_join(simulation->clock);
    analyzer_join(simulation->analyzer);
    signals_join(simulation->signals);
    renderer_join(simulation->renderer);
    fleet_join(simulation->fleet);
}

void simulation_destroy(Simulation *simulation) {
    if (!simulation) return;

    clock_destroy(simulation->clock);
    analyzer_destroy(simulation->analyzer);
    map_destroy(simulation->map);
    renderer_destroy(simulation->renderer);
    signals_destroy(simulation->signals);
    fleet_destroy(simulation->fleet);

    free(simulation);
    DEBUG_CLOSE;
}


/* ============================================================================
 * Funções Auxiliares Internas
 * ============================================================================ */



/**
 * @internal
 * @brief Exibe e processa o menu CLI antes da simulação iniciar.
 */
static void cli_prompt_config(size_t *out_ticks, RenderingMode *out_mode) {
    char buffer[256];

    printf("=== Urban Traffic Simulator ===\n\n");
    printf("Use default settings? [Y/n] ");

    if (!fgets(buffer, sizeof(buffer), stdin)) return;

    /* Se o usuário digitar 'n' ou 'N', entramos no modo de configuração manual */
    if (buffer[0] == 'n' || buffer[0] == 'N') {
        printf("\n> Total ticks [%zu]: ", *out_ticks);
        if (fgets(buffer, sizeof(buffer), stdin) && buffer[0] != '\n') {
            long ticks = strtol(buffer, NULL, 10);
            if (ticks > 0) {
                *out_ticks = (size_t)ticks;
            }
        }

        printf("\n- %c: ASCII arts (16x4 tiles)\n"
            "- %c: Single characters (1x1 tiles)\n"
            "> Rendering Mode [%c/c]: ",
            RENDERING_MODE_ASCII_ARTS,
            RENDERING_MODE_SINGLE_CHAR,
            *out_mode);

        if (fgets(buffer, sizeof(buffer), stdin) && buffer[0] != '\n') {
            char mode = (char)toupper(buffer[0]);
            if (mode == RENDERING_MODE_ASCII_ARTS || mode == RENDERING_MODE_SINGLE_CHAR) {
                *out_mode = mode;
            }
        }
        printf("\n");
    }
}

/**
 * @internal
 * @brief Carrega os assets de um veículo agrupando direções que compartilham a mesma arte.
 */
static void load_vehicle_assets(Renderer *renderer, VehicleType type, const char *path_left, const char *path_right) {
    renderer_load_vehicle_asset(renderer, type, DIRECTION_LEFT,  path_left);
    renderer_load_vehicle_asset(renderer, type, DIRECTION_DOWN,  path_left);
    renderer_load_vehicle_asset(renderer, type, DIRECTION_RIGHT, path_right);
    renderer_load_vehicle_asset(renderer, type, DIRECTION_UP,    path_right);
}

static void load_simulation_assets(Renderer *renderer, RenderingMode mode) {
    const TileType roads[9] = {
        TILE_ROAD_UP, TILE_ROAD_DOWN, TILE_ROAD_LEFT, TILE_ROAD_RIGHT,
        TILE_TURN_UP, TILE_TURN_DOWN, TILE_TURN_LEFT, TILE_TURN_RIGHT,
        TILE_ROAD
    };

    if (mode == RENDERING_MODE_ASCII_ARTS) {
        load_vehicle_assets(renderer, AMBULANCE,  PATH_AMBULANCE_LEFT,  PATH_AMBULANCE_RIGHT);
        load_vehicle_assets(renderer, CAR_FAST,   PATH_CAR_FAST_LEFT,   PATH_CAR_FAST_RIGHT);
        load_vehicle_assets(renderer, CAR_MEDIUM, PATH_CAR_MEDIUM_LEFT, PATH_CAR_MEDIUM_RIGHT);
        load_vehicle_assets(renderer, CAR_SLOW,   PATH_CAR_SLOW_LEFT,   PATH_CAR_SLOW_RIGHT);

        renderer_load_tile_asset_multi(renderer, PATH_TILE_ROAD, roads, 9);
        renderer_load_tile_asset(renderer, TILE_BLOCKED, PATH_TILE_BLOCKED);

        renderer_load_signals_asset(renderer, TRAFFIC_LIGHT_RED,    PATH_LIGHT_RED);
        renderer_load_signals_asset(renderer, TRAFFIC_LIGHT_GREEN,  PATH_LIGHT_GREEN);
        renderer_load_signals_asset(renderer, TRAFFIC_LIGHT_YELLOW, PATH_LIGHT_YELLOW);
    } else { // Modo 'C' - Single Characters
        renderer_load_vehicle_asset_all_directions_from_string(renderer, AMBULANCE, " A ");
        renderer_load_vehicle_asset_all_directions_from_string(renderer, CAR_FAST,  " F ");
        renderer_load_vehicle_asset_all_directions_from_string(renderer, CAR_MEDIUM," M ");
        renderer_load_vehicle_asset_all_directions_from_string(renderer, CAR_SLOW,  " S ");

        renderer_load_tile_asset_multi_from_string(renderer, " . ", roads, 9);
        renderer_load_tile_asset_from_string(renderer, TILE_BLOCKED, " # ");

        renderer_load_signals_asset_from_string(renderer, TRAFFIC_LIGHT_RED,    " r ");
        renderer_load_signals_asset_from_string(renderer, TRAFFIC_LIGHT_GREEN,  " g ");
        renderer_load_signals_asset_from_string(renderer, TRAFFIC_LIGHT_YELLOW, " y ");
    }
}

static WaitPoint wait_points[] = {
    // Interseção 0 (2 pontos: índices 0 a 1)
    {{5, 0}, DIRECTION_LEFT},
    {{4, 1}, DIRECTION_UP},

    // Interseção 1 (2 pontos: índices 2 a 3)
    {{0, 2}, DIRECTION_DOWN},
    {{1, 3}, DIRECTION_LEFT},

    // Interseção 2 (4 pontos: índices 4 a 7)
    {{3, 2}, DIRECTION_DOWN},
    {{5, 3}, DIRECTION_LEFT},
    {{2, 4}, DIRECTION_RIGHT},
    {{4, 5}, DIRECTION_UP},

    // Interseção 3 (2 pontos: índices 8 a 9)
    {{6, 4}, DIRECTION_LEFT},
    {{7, 5}, DIRECTION_UP},

    // Interseção 4 (2 pontos: índices 10 a 11)
    {{0, 6}, DIRECTION_DOWN},
    {{1, 7}, DIRECTION_LEFT},

    // Interseção 5 (4 pontos: índices 12 a 15)
    {{3, 6}, DIRECTION_DOWN},
    {{5, 7}, DIRECTION_LEFT},
    {{2, 8}, DIRECTION_RIGHT},
    {{4, 9}, DIRECTION_UP},

    // Interseção 6 (2 pontos: índices 16 a 17)
    {{6, 8}, DIRECTION_RIGHT},
    {{7, 9}, DIRECTION_UP},

    // Interseção 7 (2 pontos: índices 18 a 19)
    {{3, 10}, DIRECTION_DOWN},
    {{2, 11}, DIRECTION_LEFT}
};

static Intersection g_intersections[INTERSECTION_COUNT] = {
    { .count = 2, .wait_points = &wait_points[0]  },
    { .count = 2, .wait_points = &wait_points[2]  },
    { .count = 4, .wait_points = &wait_points[4]  },
    { .count = 2, .wait_points = &wait_points[8]  },
    { .count = 2, .wait_points = &wait_points[10] },
    { .count = 4, .wait_points = &wait_points[12] },
    { .count = 2, .wait_points = &wait_points[16] },
    { .count = 2, .wait_points = &wait_points[18] },
};
