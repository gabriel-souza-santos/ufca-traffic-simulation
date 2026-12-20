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



struct Simulation {
    Analyzer *analyzer;
    Clock *clock;
    Map *map;
    Renderer *renderer;
    Signals *signals;
    Fleet *fleet;

    Thread *thread_analyzer;
    Thread *thread_clock;
    Thread *thread_renderer;
    Thread *thread_signals;
};

/* ============================================================================
 * Funções Auxiliares Internas
 * ============================================================================ */


/**
 * @internal
 * @brief Exibe e processa o menu CLI antes da simulação iniciar.
 */
static void prompt_cli_configuration(size_t *out_ticks, char *out_mode) {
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

        printf("\n- A: ASCII arts (16x4 tiles)\n- C: Single characters (1x1 tiles)\n> Rendering Mode [%c/c]: ", *out_mode);
        if (fgets(buffer, sizeof(buffer), stdin) && buffer[0] != '\n') {
            char mode = (char)toupper(buffer[0]);
            if (mode == 'A' || mode == 'C') {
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
    char render_mode = 'A';

    /* Invoca a interface de linha de comando para sobrescrever os padrões se desejado */
    prompt_cli_configuration(&total_ticks, &render_mode);

    /* Dimensões da célula dependem do modo de renderização escolhido */
    const size_t tile_width  = (render_mode == 'A') ? 16 : 3;
    const size_t tile_height = (render_mode == 'A') ? 4  : 1;
    const size_t total_workers = VEHICLE_COUNT + 3; /* analyzer, renderer, signals */

    simulation->analyzer = analyzer_create();
    simulation->clock = clock_create(total_workers, total_ticks);
    simulation->map = map_create(PATH_MAP_DATA);
    simulation->renderer = renderer_create(simulation->map, tile_width, tile_height);

    const TileType roads[9] = {
        TILE_ROAD_UP, TILE_ROAD_DOWN, TILE_ROAD_LEFT, TILE_ROAD_RIGHT,
        TILE_TURN_UP, TILE_TURN_DOWN, TILE_TURN_LEFT, TILE_TURN_RIGHT,
        TILE_ROAD
    };

    /* Carregamento condicional de assets baseado na escolha do usuário */
    if (render_mode == 'A') {
        load_vehicle_assets(simulation->renderer, AMBULANCE,  PATH_AMBULANCE_LEFT,  PATH_AMBULANCE_RIGHT);
        load_vehicle_assets(simulation->renderer, CAR_FAST,   PATH_CAR_FAST_LEFT,   PATH_CAR_FAST_RIGHT);
        load_vehicle_assets(simulation->renderer, CAR_MEDIUM, PATH_CAR_MEDIUM_LEFT, PATH_CAR_MEDIUM_RIGHT);
        load_vehicle_assets(simulation->renderer, CAR_SLOW,   PATH_CAR_SLOW_LEFT,   PATH_CAR_SLOW_RIGHT);

        renderer_load_tile_asset_multi(simulation->renderer, PATH_TILE_ROAD, roads, 9);
        renderer_load_tile_asset(simulation->renderer, TILE_BLOCKED, PATH_TILE_BLOCKED);

        renderer_load_signals_asset(simulation->renderer, TRAFFIC_LIGHT_RED,    PATH_LIGHT_RED);
        renderer_load_signals_asset(simulation->renderer, TRAFFIC_LIGHT_GREEN,  PATH_LIGHT_GREEN);
        renderer_load_signals_asset(simulation->renderer, TRAFFIC_LIGHT_YELLOW, PATH_LIGHT_YELLOW);
    }
    else { // Modo 'C' - Single Characters
        renderer_load_vehicle_asset_all_directions_from_string(simulation->renderer, AMBULANCE, " A ");
        renderer_load_vehicle_asset_all_directions_from_string(simulation->renderer, CAR_FAST,  " F ");
        renderer_load_vehicle_asset_all_directions_from_string(simulation->renderer, CAR_MEDIUM," M ");
        renderer_load_vehicle_asset_all_directions_from_string(simulation->renderer, CAR_SLOW,  " S ");

        renderer_load_tile_asset_multi_from_string(simulation->renderer, " . ", roads, 9);
        renderer_load_tile_asset_from_string(simulation->renderer, TILE_BLOCKED, " # ");

        renderer_load_signals_asset_from_string(simulation->renderer, TRAFFIC_LIGHT_RED,    " r ");
        renderer_load_signals_asset_from_string(simulation->renderer, TRAFFIC_LIGHT_GREEN,  " g ");
        renderer_load_signals_asset_from_string(simulation->renderer, TRAFFIC_LIGHT_YELLOW, " y ");
    }

    /* Mapeamento de Interseções via Compound Literals */
    Intersection intersections[8] = {
        {
            .count = 2,
            .wait_points = (WaitPoint[]) {
                {{5, 0}, DIRECTION_LEFT},
                {{4, 1}, DIRECTION_UP}
            }
        },
        {
            .count = 2,
            .wait_points = (WaitPoint[]) {
                {{0, 2}, DIRECTION_DOWN},
                {{1, 3}, DIRECTION_LEFT}
            }
        },
        {
            .count = 4,
            .wait_points = (WaitPoint[]) {
                {{3, 2}, DIRECTION_DOWN},
                {{5, 3}, DIRECTION_LEFT},
                {{2, 4}, DIRECTION_RIGHT},
                {{4, 5}, DIRECTION_UP}
            }
        },
        { .count = 2,
            .wait_points = (WaitPoint[]) {
                {{6, 4}, DIRECTION_LEFT},
                {{7, 5}, DIRECTION_UP} }
        },
        { .count = 2,
            .wait_points = (WaitPoint[]) {
                {{0, 6}, DIRECTION_DOWN},
                {{1, 7}, DIRECTION_LEFT}
            }
        },
        {
            .count = 4,
            .wait_points = (WaitPoint[]) {
                {{3, 6}, DIRECTION_DOWN},
                {{5, 7}, DIRECTION_LEFT},
                {{2, 8}, DIRECTION_RIGHT},
                {{4, 9}, DIRECTION_UP}
            }
        },
        {
            .count = 2,
            .wait_points = (WaitPoint[]) {
                {{6, 8}, DIRECTION_RIGHT},
                {{7, 9}, DIRECTION_UP}
            }
        },
        {
            .count = 2,
            .wait_points = (WaitPoint[]) {
                {{3, 10}, DIRECTION_DOWN},
                {{2, 11}, DIRECTION_LEFT}
            }
        },
    };

    simulation->signals = signals_create(simulation->map, 8, intersections);

     const FleetDeps deps = {
        .analyzer = simulation->analyzer,
        .clock = simulation->clock,
        .map = simulation->map,
        .signals = simulation->signals
    };
    simulation->fleet = fleet_create(&deps, VEHICLE_COUNT);

    simulation->thread_analyzer = thread_create();
    simulation->thread_clock = thread_create();
    simulation->thread_renderer = thread_create();
    simulation->thread_signals = thread_create();

    return simulation;
}

void simulation_run(Simulation *simulation) {
    if (!simulation || !simulation->analyzer || !simulation->clock ||
        !simulation->map || !simulation->renderer || !simulation->signals) {
        LOG("Error: critical simulation components are missing.");
        return;
    }


    RendererArgs renderer_args = {
        .analyzer = simulation->analyzer,
        .clock = simulation->clock,
        .map = simulation->map,
        .renderer = simulation->renderer,
        .fleet = simulation->fleet,
        .vehicle_count = VEHICLE_COUNT,
        .signals = simulation->signals,
    };

    AnalyzerArgs analyzer_args = {
        .analyzer = simulation->analyzer,
        .clock = simulation->clock,
        .map = simulation->map,
    };

    ClockArgs clock_args = {
        .clock = simulation->clock,
        .analyzer = simulation->analyzer,
        .signals = simulation->signals,
    };

    SignalsArgs signals_args = {
        .signals = simulation->signals,
        .clock = simulation->clock,
        .map = simulation->map,
        .fleet = simulation->fleet,
    };

    system("clear");

    /* Disparo das Threads de Controle */
    thread_start(simulation->thread_clock, clock_update, &clock_args);
    thread_start(simulation->thread_signals, signals_update, &signals_args);
    thread_start(simulation->thread_analyzer, analyzer_update, &analyzer_args);
    thread_start(simulation->thread_renderer, renderer_update, &renderer_args);

    /* Disparo das Threads dos Veículos */
    fleet_start(simulation->fleet);

    /* Sincronização Final */
    thread_join(simulation->thread_clock, NULL);
    thread_join(simulation->thread_analyzer, NULL);
    thread_join(simulation->thread_signals, NULL);
    thread_join(simulation->thread_renderer, NULL);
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
