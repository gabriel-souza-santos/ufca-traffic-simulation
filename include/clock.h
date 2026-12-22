/**
 * @file clock.h
 * @brief Gerenciamento do relógio para a simulação de tráfego.
 *
 * Este módulo define a estrutura e as operações do relógio que coordena
 * a passagem do tempo na simulação em "ticks". Ele é responsável por
 * garantir a sincronização entre a thread do tempo, as threads dos veículos e auxiliares,
 * evitando espera ocupada (busy waiting) através de mecanismos de concorrência.
 *
 * @date 2026-06-11
 */
#ifndef URBAN_TRAFFIC_CLOCK_H
#define URBAN_TRAFFIC_CLOCK_H

#include <stddef.h>
#include "analyzer.h"
#include "nullability.h"
ASSUME_NONNULL_BEGIN

/** @name Estruturas de dados */
/** @{ */

// Forward declaration
typedef struct Signals Signals;


/**
 * @brief Tipo opaco que representa o relógio global e os seus mecanismos de sincronização.
 *
 * Deve ser instanciado sempre por meio de um ponteiro:
 * @code
 * Clock *clock;
 * @endcode
 */
typedef struct Clock Clock;

typedef size_t ClockTick;

/**
 * @brief Argumentos passados para a função que executa a thread do relógio.
 */
typedef struct {
    Analyzer *analyzer;           /**< Ponteiro para o analisador de requisições. */
    Signals *signals;             /**< Ponteiro para o controlador de semáforos. */
} ClockDeps;

/** @} */

/**
 * @brief Cria e inicializa uma nova instância do relógio.
 *
 * Aloca dinamicamente a estrutura do relógio e inicializa os seus recursos
 * internos de sincronização (mutexes e variáveis de condição), definindo
 * o tick inicial como zero.
 *
 * @param total_workers Número de threads trabalhadoras que o relógio tem que esperar.
 * @param total_ticks   Número de ticks totais da simulação.
 *
 * @return Um ponteiro para a estrutura recém-criada.
 */
Clock *NULLABLE clock_create(size_t total_workers, ClockTick total_ticks);


/**
 * @brief Limpa os recursos alocados para o relógio.
 *
 * Destrói os mutexes e variáveis de condição internos de forma segura
 * e libera a memória alocada para a estrutura do relógio. Deve ser
 * chamada ao final da simulação para evitar vazamento de memória.
 * * @param clock Ponteiro para o relógio que será destruído.
 */
void clock_destroy(Clock *NULLABLE clock);

void *NULLABLE clock_routine(void *args);

void clock_start(Clock *clock, ClockDeps *deps);

void clock_join(Clock *clock);

/**
 * @brief Sinaliza ao relógio a conclusão do trabalho no tick atual e aguarda o próximo.
 *
 * Chamada pelas threads trabalhadoras. Esta função bloqueia a thread
 * chamadora (sem consumir CPU) até que o `clock_update` avance o tempo para um
 * tick maior que o tick informado.
 *
 * * Exemplo de uso:
 * @code{.c}
 * Clock *clock = clock_create();
 *
 * // ... dentro da thread  ...
 * clock_signal(clock, clock_get_tick(clock)); // Dorme até o tick mudar
 * @endcode
 *
 * @param clock Ponteiro para o relógio do sistema.
 * @param tick O valor do tick no qual a thread acabou de finalizar o seu processamento.
 */
void clock_signal(Clock *clock, ClockTick tick);


/**
 * @brief Retorna o valor do tick atual da simulação.
 *
 * @param clock Ponteiro para o relógio do sistema
 *
 * @return O número exato do tick atual da simulação.
 */
ClockTick clock_get_tick(const Clock *clock);

/**
 * @brief Retorna o número ticks total da simulação, passado na inicialização do clock.
 *
 * @param clock Ponteiro para o relógio do sistema
 *
 * @return O número de ticks totais da simulação.
 */
ClockTick clock_get_total_ticks(const Clock *clock);

ASSUME_NONNULL_END
#endif //URBAN_TRAFFIC_CLOCK_H
