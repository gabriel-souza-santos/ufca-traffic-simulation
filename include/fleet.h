/**
 * @file fleet.h
 * @brief Frota de veículos da simulação.
 *
 * A Fleet é a dona de todos os veículos: cria, inicia as threads (uma por
 * veículo), aguarda o término e libera os recursos. Também mantém o estado
 * compartilhado (coordenada de prioridade da ambulância) e é o ponto único
 * de consulta para os demais módulos (semáforo, UI, analisador).
 *
 * Todo acesso ao estado dos veículos é protegido por um único mutex interno,
 * e as consultas retornam cópias por valor, portanto são thread-safe.
 *
 * @date 2026-12-18
 */
#ifndef URBAN_TRAFFIC_FLEET_H
#define URBAN_TRAFFIC_FLEET_H

#include <stdbool.h>
#include <stddef.h>

#include "clock.h"
#include "map.h"
#include "vehicle.h" /* também traz o forward declaration de TrafficLight */

#define MAX_VEHICLE_COUNT 20
#define MIN_VEHICLE_COUNT 10


/** @brief Quantidade de veículos rodando simultaneamente na simulação. */
#define VEHICLE_COUNT 10 // valores permitidos: [10-20]

/* Garante em tempo de compilação que a contagem respeite os limites do projeto */
#if VEHICLE_COUNT < MIN_VEHICLE_COUNT || VEHICLE_COUNT > MAX_VEHICLE_COUNT
#undef VEHICLE_COUNT
#define VEHICLE_COUNT MIN_VEHICLE_COUNT
#endif

/** @brief Frota de veículos (tipo opaco). */
typedef struct Fleet Fleet;

/** @brief Dependências compartilhadas por todos os veículos da frota. */
typedef struct {
    Analyser *analyser;
    Clock *clock;
    Map *map;
    TrafficLight *traffic_light;
} FleetDeps;

/**
 * @brief Cópia imutável do estado de um veículo num instante.
 *
 * Evita expor ponteiros para o interior da frota e é segura para ser usada
 * fora do lock.
 */
typedef struct {
    const int id;              /**< Identificador, ou -1 se o índice for inválido. */
    const Coord position;      /**< Posição na malha. */
    const Direction direction; /**< Direção de movimento. */
    const VehicleType type;    /**< Tipo do veículo. */
} VehicleSnapshot;

#define VEHICLE_SNAPSHOT_NULL           \
    ((VehicleSnapshot){                 \
        .id        = VEHICLE_NULL_ID,   \
        .position  = NULL_COORD,        \
        .direction = DIRECTION_NONE,    \
        .type      = NO_VEHICLE         \
    })

/*
 * ============================================================================
 * Ciclo de vida
 * ============================================================================
 */

/**
 * @brief Cria a frota e todos os seus veículos (as threads ainda não rodam).
 *
 * @param deps Dependências compartilhadas; todos os campos são obrigatórios.
 *             O conteúdo é copiado (os objetos apontados devem sobreviver
 *             à frota).
 * @param vehicle_count Quantidade de veículos (>= 1).
 * @return A frota, ou NULL se algum parâmetro for inválido, faltar memória
 *         ou algum veículo não puder ser criado.
 */
Fleet *fleet_new(const FleetDeps *deps, size_t vehicle_count);

/**
 * @brief Cria e inicia uma thread por veículo.
 * @return true se todas as threads foram iniciadas; false se a frota já
 *         estava em execução ou se a criação de alguma thread falhou (nesse
 *         caso nenhuma thread é iniciada).
 */
bool fleet_start(Fleet *fleet);

/**
 * @brief Aguarda o término de todas as threads dos veículos.
 *
 * Não faz nada se a frota não estiver em execução.
 */
void fleet_join(Fleet *fleet);

/**
 * @brief Destrói a frota, os veículos, as threads e o mutex.
 *
 * Se a frota ainda estiver em execução, chama @c fleet_join antes. Aceita
 * NULL e frotas parcialmente construídas.
 */
void fleet_destroy(Fleet *fleet);

/*
 * ============================================================================
 * Consultas (thread-safe)
 * ============================================================================
 */

/** @brief Quantidade de veículos na frota (0 se @p fleet for NULL). */
size_t fleet_count(const Fleet *fleet);

/**
 * @brief Retorna uma cópia consistente do estado do veículo @p index.
 *
 * Se @p fleet for NULL ou @p index for inválido, retorna um snapshot com
 * @c id = -1, @c NULL_COORD, @c DIRECTION_NONE e @c NO_VEHICLE.
 */
VehicleSnapshot fleet_get_snapshot(const Fleet *fleet, size_t index);

/** @brief Posição do veículo @p index (NULL_COORD se inválido). */
Coord fleet_get_position(const Fleet *fleet, size_t index);

/** @brief Tipo do veículo @p index (NO_VEHICLE se inválido). */
VehicleType fleet_get_type(const Fleet *fleet, size_t index);

/** @brief Direção do veículo @p index (DIRECTION_NONE se inválido). */
Direction fleet_get_direction(const Fleet *fleet, size_t index);

/**
 * @brief Retorna a coordenada de prioridade de passagem ativa.
 *
 * O estado é mantido pela Fleet e recalculado a cada movimento aprovado de
 * uma ambulância, considerando todas as ambulâncias da frota (vale a primeira
 * por id que tiver uma coordenada válida). O valor pode assumir três formas:
 *
 * - **Ambos os campos inválidos** (NULL_COORD): nenhuma prioridade ativa;
 *   os semáforos seguem a alternância normal.
 * - **Apenas @c x válido**: pontos de espera com o mesmo @c x recebem verde.
 * - **Apenas @c y válido**: pontos de espera com o mesmo @c y recebem verde.
 *
 * @return A coordenada de prioridade, ou NULL_COORD se não houver.
 */
Coord fleet_get_priority_coord(const Fleet *fleet);

#endif // URBAN_TRAFFIC_FLEET_H
