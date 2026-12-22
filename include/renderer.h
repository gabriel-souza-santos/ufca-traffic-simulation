/**
 * @file renderer.h
 * @brief Interface do sistema de renderização ASCII da simulação.
 *
 * Este módulo é responsável por desenhar o estado atual da simulação no
 * terminal, representando o mapa, os veículos e os semáforos como blocos
 * de texto (assets) organizados numa grade de células de dimensão fixa.
 *
 * A renderização utiliza códigos de escape ANSI internamente para
 * posicionamento de cursor e formatação. Opcionalmente, pode empregar
 * double buffering para evitar flickering na atualização da tela.
 *
 * @date 2026-06-11
 */
#ifndef URBAN_TRAFFIC_RENDERER_H
#define URBAN_TRAFFIC_RENDERER_H

#include <stddef.h>

#include "analyzer.h"
#include "clock.h"
#include "map.h"
#include "fleet.h"
#include "signals.h"

#include "nullability.h"
ASSUME_NONNULL_BEGIN

/** @name Estruturas de dados */
/** @{ */

/**
 * @brief Tipo opaco que representa o estado interno do renderizador.
 *
 * Deve ser sempre usado por meio de um ponteiro:
 * @code{.c}
 * Renderer *renderer;
 * @endcode
 */
typedef struct Renderer Renderer;

/**
 * @brief Argumentos passados para a thread do renderizador via @c pthread_create.
 */
typedef struct {
    const Analyzer *analyzer;
    const Map *map;             /**< Mapa da simulação a ser renderizado. */
    const Fleet *fleet;         /**< Frota de veículos, usada para consultar o estado atual. */
    const Signals *signals;
    Clock *clock;               /**< Relógio global, usado para sincronizar a renderização. */
} RendererDeps;

/** @} */


/**
 * @brief Cria e inicializa uma nova instância do renderizador.
 *
 * As dimensões de cada célula definem o tamanho esperado dos assets
 * carregados via @c renderer_load_tile_asset e
 * @c renderer_load_vehicle_asset. Assets com dimensões divergentes
 * podem produzir saída malformada no terminal.
 *
 * @param map         Mapa da simulação.
 * @param tile_width  Largura de cada célula em caracteres.
 * @param tile_height Altura de cada célula em linhas.
 * @return Ponteiro para a nova instância, ou NULL em caso de falha.
 */
Renderer *NULLABLE renderer_create(const Map *map, size_t tile_width, size_t tile_height);

/**
 * @brief Destrói a instância do renderizador e libera todos os recursos
 *        associados, incluindo os assets carregados.
 *
 * @param renderer Ponteiro para o renderizador a ser destruído.
 */
void renderer_destroy(Renderer *NULLABLE renderer);

/**
 * @brief Rotina principal da thread do renderizador.
 *
 * A cada tick do relógio, lê o estado atual do mapa e dos veículos
 * fornecidos em @c RendererArgs e atualiza a exibição no terminal,
 * compondo cada célula com o asset correspondente ao seu tipo e estado.
 *
 * @note A thread bloqueia sem busy-waiting entre ticks, sincronizada
 *       via @c clock_signal.
 * @note Cells sem asset carregado são renderizadas como blocos de espaços
 *       em branco com as dimensões configuradas em @c renderer_create.
 *
 * @param renderer_args Ponteiro para @c RendererArgs, passado como @c void* pela
 *             API Pthreads.
 * @return NULL, respeitando a assinatura padrão exigida pela API Pthreads.
 */
void *NULLABLE renderer_routine(void *args);

void renderer_start(Renderer *renderer, RendererDeps *deps);
void renderer_join(Renderer *renderer);

/**
 * @brief Carrega um asset de célula do mapa a partir de um arquivo de texto.
 *
 * O arquivo deve conter um bloco de texto com exatamente as dimensões
 * configuradas em @c renderer_create (@c tile_width × @c tile_height caracteres
 * por linha). O asset é associado ao @p type informado e será utilizado
 * sempre que uma célula desse tipo for renderizada.
 *
 * Caso nenhum asset seja carregado para um determinado @c TileType, aquela
 * célula será renderizada como um bloco de espaços em branco.
 *
 * @param renderer  Ponteiro para a instância do renderizador.
 * @param type      Tipo de célula do mapa ao qual o asset será associado.
 * @param file_name Caminho do arquivo de texto contendo o asset.
 */
void renderer_load_tile_asset(Renderer *renderer,
    TileType type, const char *file_name);

/**
 * @brief Carrega um asset de veículo a partir de um arquivo de texto.
 *
 * O arquivo deve conter um bloco de texto com exatamente as dimensões
 * configuradas em @c renderer_create. O asset é associado à combinação
 * (@p type, @p direction), permitindo que um mesmo tipo de veículo tenha
 * representações visuais distintas por direção de movimento.
 *
 * Caso nenhum asset seja carregado para uma combinação específica, o
 * veículo será renderizado como um bloco de espaços em branco.
 *
 * @param renderer  Ponteiro para a instância do renderizador.
 * @param type      Tipo do veículo ao qual o asset será associado.
 * @param direction Direção de movimento associada a este asset.
 * @param file_name Caminho do arquivo de texto contendo o asset.
 */
void renderer_load_vehicle_asset(Renderer *renderer,
    VehicleType type, Direction direction, const char *file_name);


/**
 * @brief Carrega um asset de célula e o associa a múltiplos tipos de tile.
 *
 * Lê o arquivo uma única vez e associa o mesmo bloco de texto a todos os
 * @c TileType informados em @p types, evitando releituras redundantes do
 * arquivo para tiles que compartilham a mesma representação visual.
 *
 * O arquivo deve conter um bloco de texto com exatamente as dimensões
 * configuradas em @c renderer_create. Tipos sem asset carregado são
 * renderizados como blocos de espaços em branco.
 *
 * @param renderer  Ponteiro para a instância do renderizador.
 * @param file_name Caminho do arquivo de texto contendo o asset.
 * @param types     Array de tipos de tile que receberão este asset.
 * @param count     Número de elementos em @p types.
 */
void renderer_load_tile_asset_multi(Renderer *renderer,
    const char *file_name, const TileType *types, int count);

/**
 * @brief Carrega um asset de veículo e o associa a todas as direções.
 *
 * Lê o arquivo uma única vez e registra o mesmo bloco de texto para todas
 * as combinações (@p type, Direction), útil para veículos cuja
 * representação visual não varia com a direção de movimento.
 *
 * Direções individualmente sobrescritas após esta chamada (via
 * @c renderer_load_vehicle_asset) têm precedência sobre o asset genérico
 * aqui registrado.
 *
 * @param renderer  Ponteiro para a instância do renderizador.
 * @param type      Tipo do veículo ao qual o asset será associado.
 * @param file_name Caminho do arquivo de texto contendo o asset.
 */
void renderer_load_vehicle_asset_all_directions(Renderer *renderer,
    VehicleType type, const char *file_name);

/**
 * @brief Carrega o asset visual associado a uma cor de semáforo.
 *
 * @param renderer Ponteiro para o renderizador.
 * @param color Cor do semáforo (RED, GREEN ou YELLOW).
 * @param file_name Caminho do arquivo de asset a ser carregado.
 */
void renderer_load_signals_asset(Renderer *renderer, TrafficLightColor color, const char *file_name);


/**
 * @brief Carrega a sprite de um tile específico diretamente a partir de uma string.
 *
 * @param renderer Ponteiro para o renderizador.
 * @param type Tipo do tile que receberá a sprite.
 * @param sprite_data String contendo o desenho ASCII.
 */
void renderer_load_tile_asset_from_string(Renderer *renderer, TileType type, const char *sprite_data);

/**
 * @brief Carrega a mesma sprite para múltiplos tipos de tiles simultaneamente a partir de uma string.
 *
 * @param renderer Ponteiro para o renderizador.
 * @param sprite_data String contendo o desenho ASCII.
 * @param types Array contendo os tipos de tiles que receberão a sprite.
 * @param count Quantidade de elementos no array 'types'.
 */
void renderer_load_tile_asset_multi_from_string(Renderer *renderer, const char *sprite_data, const TileType *types, int count);

/**
 * @brief Carrega a sprite de um veículo para uma direção específica a partir de uma string.
 *
 * @param renderer Ponteiro para o renderizador.
 * @param type Tipo do veículo.
 * @param direction Direção correspondente à sprite.
 * @param sprite_data String contendo o desenho ASCII.
 */
void renderer_load_vehicle_asset_from_string(Renderer *renderer, VehicleType type, Direction direction, const char *sprite_data);

/**
 * @brief Carrega a mesma sprite para todas as direções de um tipo de veículo a partir de uma string.
 *
 * @param renderer Ponteiro para o renderizador.
 * @param type Tipo do veículo.
 * @param sprite_data String contendo o desenho ASCII.
 */
void renderer_load_vehicle_asset_all_directions_from_string(Renderer *renderer, VehicleType type, const char *sprite_data);

/**
 * @brief Carrega a sprite de um estado (cor) do semáforo a partir de uma string.
 *
 * @param renderer Ponteiro para o renderizador.
 * @param color Cor do semáforo que receberá a sprite.
 * @param sprite_data String contendo o desenho ASCII.
 */
void renderer_load_signals_asset_from_string(Renderer *renderer, TrafficLightColor color, const char *sprite_data);

ASSUME_NONNULL_END
#endif //URBAN_TRAFFIC_RENDERER_H
