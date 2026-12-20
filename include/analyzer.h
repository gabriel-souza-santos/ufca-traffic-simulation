/**
 * @file analyzer.h
 *
 * @brief Gerenciamento de requisições de movimentação e
 * prevenção de deadlocks
 *
 * @date 2026-07-04
 */

#ifndef URBAN_TRAFFIC_ANALYZER_H
#define URBAN_TRAFFIC_ANALYZER_H

#include "map.h"

/** @name Estruturas de dados */
/** @{ */

// Forward declaration
typedef struct Clock Clock;

/**
 * @brief Estado atual de uma requisição de movimento.
 */
typedef enum {
    REQUEST_EMPTY,    /**< O slot está livre/limpo no buffer atual. */
    REQUEST_PENDING,  /**< O veículo submeteu a intenção, aguardando análise. */
    REQUEST_APPROVED, /**< Movimento validado e aprovado pelo analisador. */
    REQUEST_DENIED,   /**< Movimento negado (colisão de destino ou obstáculo). */
} RequestStatus;

/**
 * @brief Estrutura que encapsula a intenção de movimento de um veículo.
 */
typedef struct {
    MapCoord from;           /**< Coordenada de origem (onde o veículo está). */
    MapCoord to;             /**< Coordenada de destino pretendida. */
    RequestStatus status; /**< Veredito atual desta requisição. */
} MovementRequest;

/**
 * @brief Tipo opaco que representa o árbitro central de movimentos.
 */
typedef struct Analyzer Analyzer;

/**
 * @brief Argumentos passados para a thread do analisador.
 */
typedef struct {
    Analyzer *analyzer; /**< Ponteiro para a instância do analisador. */
    Clock *clock;       /**< Ponteiro para o relógio global. */
    Map *map;           /**< Ponteiro para o mapa (para validação física). */
} AnalyzerDeps;

/** @} */

/**
 * @brief Cria e inicializa o analisador de tráfego.
 *
 * Configura os buffers duplos de requisições e inicializa as variáveis
 * de condição e mutexes granulares (um por veículo) e o global do analisador.
 *
 * @return Ponteiro para a nova instância, ou NULL em caso de falha.
 */
Analyzer *analyzer_create(void);

/**
 * @brief Destrói o analisador e libera seus recursos.
 *
 * @param analyzer Ponteiro para o analisador.
 */
void analyzer_destroy(Analyzer *analyzer);

/**
 * @brief Loop principal da thread do analisador.
 *
 * Aguarda até que todos os veículos submetam suas requisições no tick atual.
 * Em seguida, resolve conflitos de destino via matriz de ocupação e responde
 * individualmente a cada veículo.
 *
 * @param analyzer_args Ponteiro para AnalyzerArgs.
 * @return NULL.
 */
void *analyzer_routine(void *analyzer_args);

void analyzer_start(Analyzer *analyzer, AnalyzerDeps *deps);

void analyzer_join(Analyzer *analyzer);

/**
 * @brief Submete uma requisição de movimento e bloqueia o veículo até o veredito.
 *
 * @details
 * Função bloqueante. A thread do veículo que chamar esta função dormirá
 * em sua variável de condição individual (`slot_cond`) até que a thread
 * do analisador processe todos os pedidos do tick e emita o sinal de despertar.
 *
 * @param analyzer Ponteiro para o analisador.
 * @param id Identificador único do veículo (usado como índice).
 * @param request Dados do movimento pretendido.
 */
void analyzer_request(Analyzer *analyzer, int id, MovementRequest request);

/**
 * @brief Retorna o ponteiro para o buffer de requisições do tick ANTERIOR.
 *
 * Utilizado pelo módulo de Renderização (se aplicar redesenho seletivo) para
 * saber exatamente quais movimentos foram aprovados no último ciclo fechado.
 *
 * @param analyzer Ponteiro para o analisador.
 * @return Ponteiro para o array inativo de MovementRequest.
 */
MovementRequest *analyzer_get_previous_requests(Analyzer *analyzer);

/**
 * @brief Consulta o status final de uma requisição no tick atual.
 *
 * @param analyzer Ponteiro para o analisador.
 * @param id Identificador do veículo.
 * @return O status atualizado da requisição (Aprovado, Negado, etc).
 */
RequestStatus analyzer_get_status(Analyzer *analyzer, int id);

/**
 * @brief Alterna os buffers internos (Double Buffering).
 *
 * Chamada EXCLUSIVAMENTE pelo relógio (Clock) no momento de virada de tick,
 * garantindo que o buffer antigo fique disponível para leitura e o novo seja limpo.
 *
 * @param analyzer Ponteiro para o analisador.
 */
void analyzer_swap_buffers(Analyzer *analyzer);

#endif //URBAN_TRAFFIC_ANALYZER_H
