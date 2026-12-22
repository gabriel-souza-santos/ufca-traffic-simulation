/**
 * @file vehicle.h
 * @brief Definições e regras de comportamento de um único veículo.
 *
 * Este módulo modela apenas a entidade @c Vehicle: o seu estado e as regras
 * de deslocamento. Ele NÃO possui threads, mutexes nem estado global.
 * Quem cria, agrupa, sincroniza e consulta os veículos é o módulo
 * @c fleet.h.
 *
 * @note As funções deste header são destinadas ao uso do módulo Fleet.
 *       Como @c Vehicle é um tipo opaco e a Fleet não expõe ponteiros para
 *       os seus veículos, os demais módulos só acessam veículos através da
 *       API da Fleet.
 *
 * @date 2026-06-10
 */
#ifndef URBAN_TRAFFIC_VEHICLE_H
#define URBAN_TRAFFIC_VEHICLE_H

#include <stdint.h>
#include "clock.h"
#include "map.h"

#include "nullability.h"
ASSUME_NONNULL_BEGIN

/** @name Estruturas de dados */
/** @{ */

// Forward declaration
typedef struct Signals Signals;

/**
 * @brief Classifica o papel e a velocidade de cada veículo na simulação.
 *
 * O tipo do veículo afeta a frequência com que ele se movimenta
 * em relação aos ticks do relógio global.
 */
typedef enum {
    NO_VEHICLE, /**< Valor auxiliar indicando ausência de veículo associado. */
    AMBULANCE,  /**< Veículo de emergência. Deve ter prioridade em cruzamentos. */
    CAR_FAST,   /**< Carro rápido. Move-se a cada 1 tick do relógio. */
    CAR_MEDIUM, /**< Carro médio. Move-se a cada 2 ticks do relógio. */
    CAR_SLOW,   /**< Carro lento. Move-se a cada 4 ticks do relógio. */
} VehicleType;

constexpr size_t VEHICLE_TYPE_COUNT = 5;

/**
 * @brief Indica o sentido atual de movimento do veículo no mapa.
 */
typedef enum {
    DIRECTION_NONE,  /**< Veículo parado ou sem direção definida. */
    DIRECTION_UP,    /**< Movimento para o Norte (Y decrescente na matriz). */
    DIRECTION_DOWN,  /**< Movimento para o Sul (Y crescente na matriz). */
    DIRECTION_LEFT,  /**< Movimento para o Oeste (X decrescente na matriz). */
    DIRECTION_RIGHT, /**< Movimento para o Leste (X crescente na matriz). */
} Direction;

constexpr size_t DIRECTION_COUNT = 5;

constexpr int VEHICLE_NULL_ID = -1;

/**
 * @brief Tipo opaco que representa um veículo e o seu contexto interno.
 *
 * Deve ser instanciado sempre por meio de um ponteiro:
 * @code
 * Vehicle *vehicle;
 * @endcode
 */
typedef struct Vehicle Vehicle;

/** @} */

/**
 * @brief Aloca e inicializa um novo veículo.
 *
 * @param map Mapa onde o veículo será inserido; usado para reservar um
 *            ponto de spawn livre.
 * @param id Identificador único do veículo. O id 0 é sempre uma ambulância;
 *           os demais alternam entre carro rápido, médio e lento. Com
 *           ao menos 4 veículos, há ao menos uma ambulância e um carro de
 *           cada velocidade.
 * @return Um ponteiro para a nova instância de Vehicle, ou `NULL` se não
 *         houver spawn point livre no mapa ou se a direção inicial
 *         derivada do tile reservado for inválida.
 *
 * @note Não é thread-safe em relação ao mapa: chame de forma sequencial
 *       (a Fleet já faz isso).
 */
Vehicle *NULLABLE vehicle_create(const Map *map, int id);

/**
 * @brief Destrói um veículo e libera seus recursos.
 * @param vehicle Ponteiro para o veículo a ser destruído.
 */
void vehicle_destroy(Vehicle *NULLABLE vehicle);

/**
 * @brief Decide a intenção de movimento do veículo no tick atual.
 *
 * Aplica, em ordem: regra de velocidade (@c should_move_now), limites do
 * mapa, adjacência ortogonal, ultrapassagem proibida e semáforo. Se qualquer
 * uma impedir o movimento, o destino da requisição é a própria posição atual.
 *
 * Não altera o veículo. Deve ser chamada pela thread dona do veículo
 * (única que escreve no seu estado), portanto não exige lock.
 *
 * @param vehicle Veículo que deseja se mover.
 * @param map Mapa da simulação.
 * @param clock Relógio global, usado para consultar o tick atual.
 * @param signals Controlador de semáforos.
 * @return Requisição com status @c REQUEST_PENDING pronta para o Analisador.
 */
MovementRequest vehicle_plan_move(const Vehicle *vehicle, const Map *map,
                                  const Clock *clock, const Signals *signals);

/**
 * @brief Aplica um movimento já aprovado pelo Analisador.
 *
 * Atualiza a posição e, se o novo tile definir um sentido, a direção.
 * Não valida o destino: assume que @p target foi aprovado.
 *
 * @warning Quem chama deve proteger a chamada com o mutex da Fleet, pois
 *          outras threads podem ler o estado do veículo.
 *
 * @param vehicle Veículo a ser movido.
 * @param map Mapa usado para derivar a nova direção.
 * @param target Nova posição.
 */
void vehicle_move_to(Vehicle *vehicle, const Map *map, MapCoord target);

/**
 * @brief Deriva a coordenada de prioridade de passagem a partir do estado
 *        do veículo.
 *
 * - Veículo que não é ambulância, ou ambulância sem direção: ambos os
 *   campos inválidos (NULL_COORD).
 * - Ambulância horizontal (LEFT/RIGHT): apenas @c y válido.
 * - Ambulância vertical (UP/DOWN): apenas @c x válido.
 *
 * Função pura: não usa globais e não faz lock.
 *
 * @param vehicle Ponteiro para o veículo.
 * @return Coordenada (possivelmente parcial) de prioridade.
 */
MapCoord vehicle_priority_coord(const Vehicle *vehicle);

/** @brief Retorna o identificador do veículo, ou -1 se @p vehicle for NULL. */
int vehicle_get_id(const Vehicle *vehicle);

/** @brief Retorna a posição atual do veículo, ou NULL_COORD se NULL. */
MapCoord vehicle_get_position(const Vehicle *vehicle);

/** @brief Retorna o tipo do veículo, ou NO_VEHICLE se NULL. */
VehicleType vehicle_get_type(const Vehicle *vehicle);

/** @brief Retorna a direção atual do veículo, ou DIRECTION_NONE se NULL. */
Direction vehicle_get_direction(const Vehicle *vehicle);

ASSUME_NONNULL_END
#endif // URBAN_TRAFFIC_VEHICLE_H
