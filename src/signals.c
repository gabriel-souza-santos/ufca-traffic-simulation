/**
 * @file signals.c
 * @brief Implementação do controlador global de semáforos.
 *
 * Este módulo gerencia todas as interseções da malha viária,
 * sincronizando a troca de luzes com o relógio global da simulação.
 *
 * A máquina de estados utilizada é:
 *
 * GREEN -> YELLOW -> RED -> YELLOW -> GREEN
 *
 * Não são permitidas transições diretas entre GREEN e RED.
 *
 * @date 2026-07-04
 * @author José Dhonatan
 */
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include "fleet.h"
#include "thread.h"
#include "signals.h"
#include "clock.h"
#include "map.h"
#include "vehicle.h"
#include "debug.h"

/**
 * @brief Tempo (em ticks) que um eixo permanece aberto.
 */
#define GREEN_TIME 10

/**
 * @brief Tempo (em ticks) da fase para limpar a faixa de transição.
 */
#define YELLOW_TIME 4

/**
 * @bried Tempo (em ticks) da fase que os carros ficaram parados.
 */
#define RED_TIME 10 // Não necessario, colocado para melhorar compreensão

/**
 * @internal
 * @brief Representa uma única luz de trânsito.
 *
 * Cada WaitPoint existente na malha possui exatamente uma luz.
 */
typedef struct {
    WaitPoint wait_point;
    TrafficLightColor current;
    TrafficLightColor target;
} SignalsState;

/**
 * @internal
 * @brief Fases da máquina de estados.
 */
typedef enum {
    PHASE_GREEN,
    PHASE_YELLOW
} SignalsPhase;


/**
 * @internal
 * @brief Tipo auxiliar para representar um Eixo
 */
typedef enum {
    AXIS_HORIZONTAL,
    AXIS_VERTICAL
} Axis;


/**
 * @internal
 * @brief Implementação concreta do controlador global.
 */
struct Signals {
    Intersection *intersections;    /**< Todas as interseções cadastradas. */
    int intersection_count;         /**< Quantidade de interseções.*/

    SignalsState *lights;           /**< Vetor contendo todas as luzes. */
    int light_count;                /**< Número total de luzes. */
    Thread *thread;                 /**< Thread do controlador de semáforos. */
    Mutex *mutex;                   /**< Exclusão mútua para acesso às luzes.*/

    SignalsPhase phase;             /**< Fase atual da máquina de estados. */
    int phase_ticks;                /**< Contador regressivo da fase atual. */
    size_t last_tick;               /**< Último tick processado.*/
    Axis current_axis;              /**< Eixo atualmente liberado.*/

    SignalsBuffer buffers[2];       /**< buffers[0] e buffers[1]: um ativo (escrita), um inativo (leitura). */
    int active_buffer;              /**< ID do buffer ativo */
};

static bool is_horizontal(Direction direction);

static void update_targets(const Signals *signals, MapCoord priority);

static void transition_light(SignalsState *light_state);

static void update_cycle(Signals *signals);

static int find_light(const Signals *signals, MapCoord position);

static void publish_state(const Signals *signals);

/**
 * @brief Cria e inicializa uma nova instância do controlador de semáforos.
 *
 * @details
 * A inicialização do controlador consiste em:
 * - validar os parâmetros recebidos;
 * - alocar a estrutura principal do módulo;
 * - inicializar os mecanismos de sincronização;
 * - registrar todas as interseções da malha viária;
 * - criar uma estrutura de controle para cada WaitPoint existente;
 * - configurar o estado inicial da máquina de estados.

 * Inicialmente, o eixo horizontal permanece aberto, permitindo o fluxo
 * dos veículos nas direções EAST e WEST. Consequentemente, as direções
 * NORTH e SOUTH iniciam fechadas.

 * @param map Mapa da simulação
 * @param num Quantidade de interseções existentes.
 * @param intersections Vetor contendo todas as interseções da malha.

 * @retval NULL Falha na validação dos parâmetros.
 * @retval NULL Falha na alocação de memória.
 * @retval Signals* Ponteiro para o controlador inicializado.
 */
Signals *signals_create(const Map *map, const int num, Intersection *intersections) {
    if (!intersections) {
        LOG("Error: parameter 'intersections' cannot be NULL.");
        return NULL;
    }

    if (num <= 0) {
        LOG("Error: the number of intersections must be grater than zero.");
        return NULL;
    }

    /*
     * Esta estrutura armazenará todas as informações necessárias para o
     * gerenciamento dos semáforos durante toda a execução da simulação.
     */
    Signals *signals = malloc(sizeof(Signals));

    if (signals == NULL) {
        LOG("Error: failed to allocate memory for 'signals'.");
        return NULL;
    }

    /*
     * Todos os bytes são preenchidos com zero para garantir que ponteiros,
     * contadores e demais atributos iniciem em um estado conhecido antes
     * de serem configurados individualmente.
     */
    memset(signals, 0, sizeof(Signals));

    for (int i = 0; i < num; i++) {
        for (int j = 0; j < intersections[i].count; j++) {
            const MapCoord tile_position = intersections[i].wait_points[j].position;
            const TileType tile_type = map_get_tile_type(map, tile_position);
            if (tile_type != TILE_WAIT) {
                LOG("Error: wait points must be 'TILE_WAIT'.'");
                free(signals);
                return NULL;
            }

        }
    }
    signals->intersections = intersections;
    signals->intersection_count = num;

    /*
     * O controlador poderá ser acessado simultaneamente pela thread dos
     * semáforos e pelas threads dos veículos. O mutex garante exclusão
     * mútua durante essas operações.
     */
    signals->mutex = mutex_create();
    if (!signals->mutex) {
        free(signals);
        return NULL;
    }


    /*
     * Cada WaitPoint corresponde exatamente a um semáforo. Portanto,
     * basta somar a quantidade de WaitPoints existentes em todas as
     * interseções cadastradas.
     */
    signals->light_count = 0;

    for (int i = 0; i < num; i++) {
        signals->light_count += intersections[i].count;
    }

    signals->lights = malloc(signals->light_count * sizeof(SignalsState));

    if (signals->lights == NULL) {
        LOG("Error: failed to allocate memory fo 'signals->lights'.");
        mutex_destroy(signals->mutex);
        free(signals);
        return NULL;
    }

    /*
     * Inicializa individualmente todas as luzes da simulação.
     *
     * Cada WaitPoint origina exatamente uma estrutura
     * SignalsState. O estado inicial depende do eixo ao qual a
     * direção pertence.
     *
     * - Horizontal → GREEN
     * - Vertical → RED
     */
    int index = 0;

    for (int i = 0; i < num; i++) {
        for (int j = 0; j < intersections[i].count; j++) {
            const WaitPoint wait_point = intersections[i].wait_points[j];
            signals->lights[index].wait_point = wait_point;

            if (is_horizontal(wait_point.direction)) {
                signals->lights[index].current = TRAFFIC_LIGHT_GREEN;
                signals->lights[index].target  = TRAFFIC_LIGHT_GREEN;
            } else {
                signals->lights[index].current = TRAFFIC_LIGHT_RED;
                signals->lights[index].target  = TRAFFIC_LIGHT_RED;
            }

            index++;
        }
    }

    /*
     * Inicializa a máquina de estados.
     *
     * A simulação inicia com o eixo horizontal liberado. O contador de
     * ticks é configurado para determinar quanto tempo essa fase deverá
     * permanecer ativa antes da primeira transição.
     */
    signals->phase = PHASE_GREEN;
    signals->phase_ticks = GREEN_TIME;
    signals->current_axis = AXIS_HORIZONTAL;
    signals->last_tick = 0;


    /* Inicializa o double buffer de renderização.
     *
     * Ambos os buffers recebem a posição de cada WaitPoint (que é fixa
     * durante toda a simulação) e a cor inicial correspondente. O buffer
     * ativo (índice 0) será o primeiro a ser sobrescrito; o buffer
     * inativo (índice 1) já nasce com um estado válido para o caso de a
     * renderização ocorrer antes do primeiro swap. */
    for (int b = 0; b < 2; b++) {
        signals->buffers[b].lights =
            malloc(signals->light_count * sizeof(SignalsSnapshot));

        if (signals->buffers[b].lights == NULL) {
            LOG("Error: failed to allocate memory for render buffer.");
            for (int k = 0; k < b; k++) {
                free(signals->buffers[k].lights);
            }
            free(signals->lights);
            mutex_destroy(signals->mutex);
            free(signals);
            return NULL;
        }

        signals->buffers[b].light_count = signals->light_count;

        for (int i = 0; i < signals->light_count; i++) {
            signals->buffers[b].lights[i].position =
                signals->lights[i].wait_point.position;
            signals->buffers[b].lights[i].color =
                signals->lights[i].current;
        }
    }

    signals->thread = thread_create();
    if (!signals->thread) {
        LOG("Error: failed to create thread for signals.");
        free(signals->buffers[0].lights);
        free(signals->buffers[1].lights);
        free(signals->lights);
        mutex_destroy(signals->mutex);
        free(signals);
        return NULL;
    }

    return signals;
}


/**
 * @brief Libera todos os recursos associados ao controlador de semáforos.
 *
 * @details
 * Esta função é responsável por realizar a destruição segura da instância
 * do controlador, liberando todos os recursos adquiridos durante sua
 * criação.
 *
 * A ordem de liberação é importante para evitar vazamentos de memória e
 * garantir que nenhum recurso do sistema permaneça alocado após o término
 * da simulação.
 *
 * Os seguintes recursos são liberados:
 * - vetor contendo o estado de todas as luzes;
 * - mutex utilizado para sincronização entre threads;
 * - estrutura principal do controlador.
 *
 * Caso o ponteiro recebido seja NULL, nenhuma operação é realizada.
 *
 * @param signals Ponteiro para o controlador a ser destruído.
 */
void signals_destroy(Signals *signals) {
    if (!signals) {
        LOG("Error: parameter 'signals' cannot be NULL");
        return;
    }

    free(signals->buffers[0].lights);
    free(signals->buffers[1].lights);
    free(signals->lights);
    thread_destroy(signals->thread);
    mutex_destroy(signals->mutex);
    free(signals);
}

/**
 * @brief Thread principal responsável pelo gerenciamento dos semáforos.
 *
 * @details
 * Esta função permanece executando durante toda a simulação,
 * sincronizando o controlador de semáforos com o relógio global.
 *
 * Ao final do processamento de cada tick, a thread sinaliza ao módulo
 * Clock que concluiu seu trabalho através de clock_signal(). Dessa forma,
 * o controlador participa da barreira de sincronização juntamente com
 * as demais threads da simulação.
 *
 * Para cada tick são executadas as seguintes etapas:
 * - aguardar o próximo tick;
 * - proteger o controlador por meio do mutex;
 * - verificar prioridade de ambulância;
 * - calcular o estado alvo das luzes;
 * - atualizar a máquina de estados;
 * - liberar o mutex;
 * - informar ao relógio que terminou o processamento daquele tick.
 *
 * @param args Ponteiro para SignalsArgs.
 *
 * @return NULL.
 */
void *signals_routine(void *args) {
    if (!args) {
        LOG("Error: parameter 'signals_args' cannot be NULL.");
        return NULL;
    }
    const SignalsDeps *deps = (SignalsDeps *)args;

    if (!deps->signals) {
        LOG("Error: thread argument 'signals' cannot be NULL.");
        return NULL;
    }

    if (!deps->clock) {
        LOG("Error: thread argument 'clock' cannot be NULL.");
        return NULL;
    }

    if (!deps->fleet) {
        LOG("Error: thread argument 'fleet' cannot be NULL.");
        return NULL;
    }


    Signals *signals = deps->signals;
    Clock *clock = deps->clock;
    Fleet *fleet = deps->fleet;

    const size_t total_ticks = clock_get_total_ticks(clock);
    for (size_t t = 0; t < total_ticks; t++) {
        const size_t current_tick = clock_get_tick(clock);

        LOCK (signals->mutex) {
            // Captura a coordenada de prioridade ativa da ambulância
            const MapCoord priority = fleet_get_priority_coord(fleet);

            // Passa a coordenada capturada para a atualização de alvos
            update_targets(signals, priority);

            // Executa uma etapa da máquina de estados.
            update_cycle(signals);

            // Registra o último tick processado.
            signals->last_tick = current_tick;
        }

        publish_state(signals);
        clock_signal(clock, current_tick);
    }

    return NULL;
}

void signals_start(Signals *signals, SignalsDeps *args) {
    if (!signals || !args) return;

    thread_start(signals->thread, signals_routine, args);
}

void signals_join(Signals *signals) {
    if (!signals || !signals->thread) return;

    thread_join(signals->thread, NULL);
}

/**
 * @brief Retorna a cor atualmente exibida por um semáforo.
 *
 * @details
 * Esta função localiza a luz associada ao WaitPoint informado e retorna
 * sua cor atual. O estado retornado corresponde exatamente à cor visível
 * para os veículos naquele instante da simulação.
 *
 * Como o estado das luzes pode ser alterado concorrentemente pela thread
 * responsável pelo controlador de semáforos, o acesso ao vetor de luzes
 * deve ocorrer sob proteção do mutex interno da estrutura.
 *
 * Caso a posição informada não corresponda a nenhum WaitPoint cadastrado,
 * a função retorna TRAFFIC_LIGHT_NONE.
 *
 * @param signals Ponteiro para o controlador global de semáforos.
 * @param position Coordenada da célula WAIT cuja luz será consultada.
 *
 * @return A cor atualmente exibida pelo semáforo.
 */

TrafficLightColor signals_get_color(Signals *signals, const MapCoord position) {
    if (signals == NULL) {
        LOG("Error: parameter 'signals' cannot be NULL.");
        return TRAFFIC_LIGHT_NONE;
    }

    /* A thread responsável pelos semáforos pode alterar o estado das
     * luzes simultaneamente. O mutex garante que a leitura seja realizada
     * de forma consistente. */
    TrafficLightColor color;
    LOCK (signals->mutex) {
        /* Procura a luz correspondente à posição informada.
         * A busca percorre o vetor de SignalsState até encontrar o
         * WaitPoint associado à coordenada recebida. */
        const int index = find_light(signals, position);

        if (index == -1) {
            mutex_unlock(signals->mutex);
            return TRAFFIC_LIGHT_NONE;
        }

        /* Obtém a cor atualmente exibida pela luz encontrada.
         * O campo current representa exatamente a cor observada pelos
         * veículos durante o tick atual da simulação. */
        color = signals->lights[index].current;
    }

    return color;
}

/**
 * @brief Troca o buffer ativo de renderização.
 *
 * @details
 * Esta função deve ser chamada exclusivamente pelo módulo Clock, no
 * ponto de barreira em que todas as threads da simulação (incluindo a
 * de renderização) já estão sincronizadas. Como não há concorrência
 * possível nesse instante, a troca é feita sem qualquer mecanismo de
 * exclusão mútua: apenas o índice do buffer ativo é invertido.
 *
 * Após esta chamada, o buffer que acabou de receber a escrita do tick
 * atual passa a ser o buffer inativo (disponível para leitura pelo
 * renderizador), e o antigo buffer inativo passa a ser o novo buffer
 * ativo, pronto para receber a escrita do próximo tick.
 *
 * @param signals Ponteiro para o controlador global de semáforos.
 */
void signals_swap_buffers(Signals *signals) {
    if (!signals) {
        LOG("Error: parameter 'signals' cannot be NULL.");
        return;
    }

    signals->active_buffer = 1 - signals->active_buffer;
}

/**
 * @brief Retorna o último estado validado das luzes (buffer inativo),
 *        para uso exclusivo da thread de renderização.
 *
 * @details
 * O buffer retornado corresponde ao estado publicado no tick anterior,
 * já "congelado" — nenhuma thread está escrevendo nele no momento em
 * que esta função é chamada, pois essa leitura ocorre na mesma janela
 * de barreira sincronizada pelo clock em que o swap acontece. Por isso
 * não é necessário nenhum lock para acessá-lo.
 *
 * @param signals Ponteiro para o controlador global de semáforos.
 * @return Ponteiro constante para o buffer inativo, ou NULL em caso de
 *         erro.
 */
const SignalsBuffer *signals_get_last_state(Signals *signals) {
    if (!signals) {
        LOG("Error: parameter 'signals' cannot be NULL.");
        return NULL;
    }

    return &signals->buffers[1 - signals->active_buffer];
}

/**
 * @internal
 * @brief Determina se uma direção pertence ao eixo horizontal.
 */
/**
 * @brief Determina se uma direção pertence ao eixo horizontal.
 *
 * @details
 * O controlador de semáforos trabalha alternando a abertura entre dois
 * eixos da via:
 *
 * - Horizontal: EAST e WEST;
 * - Vertical: NORTH e SOUTH.
 *
 * Esta função é utilizada para identificar rapidamente a qual eixo uma
 * determinada direção pertence, permitindo definir quais luzes deverão
 * permanecer verdes ou vermelhas durante cada fase da máquina de estados.
 *
 * @param direction Direção do fluxo de veículos.
 *
 * @retval true A direção pertence ao eixo horizontal (EAST ou WEST).
 * @retval false A direção pertence ao eixo vertical ou é inválida.
 */
static bool is_horizontal(const Direction direction) {
    switch (direction) {
        case DIRECTION_LEFT:
        case DIRECTION_RIGHT:
            return true;

        case DIRECTION_UP:
        case DIRECTION_DOWN:
        case DIRECTION_NONE:
        default:
            return false;
    }
}

/**
 * @internal
 * @brief Atualiza o estado alvo de todas as luzes da simulação.
 *
 * @details
 * Esta função percorre todas as luzes cadastradas no controlador e
 * determina qual deverá ser sua cor final (target) de acordo com o eixo
 * atualmente liberado.
 *
 * Nenhuma alteração é realizada sobre a cor atualmente exibida
 * (current). Apenas o estado desejado é atualizado. A transição entre
 * as cores será executada posteriormente pela máquina de estados,
 * garantindo que nenhuma mudança direta entre GREEN e RED ocorra.
 *
 * Caso exista prioridade para uma ambulância(TODO), esta lógica poderá ser
 * substituída temporariamente para liberar o eixo correspondente.
 *
 * @param signals Ponteiro para o controlador de semáforos.
 * @param priority Coodenada de prioridade
 */
static void update_targets(const Signals *signals, const MapCoord priority) {
    // Define os alvos padrão baseados no ciclo normal da máquina de estados
    for (int i = 0; i < signals->light_count; i++) {
        SignalsState *light = &signals->lights[i];

        if (is_horizontal(light->wait_point.direction) ==
            (signals->current_axis == AXIS_HORIZONTAL)) {
            light->target = TRAFFIC_LIGHT_GREEN;
            } else {
                light->target = TRAFFIC_LIGHT_RED;
            }
    }

    /* Sobreposição de Prioridade (Ambulância)
     * Verifica se existe uma coordenada de prioridade válida emitida pela ambulância.
     * Assume-se que valores válidos são diferentes de NULL_COORD.x / NULL_COORD.y. */
    const bool has_priority_x = priority.x != NULL_COORD.x;
    const bool has_priority_y = priority.y != NULL_COORD.y;

    if (has_priority_x || has_priority_y) {
        for (int i = 0; i < signals->light_count; i++) {
            SignalsState *light = &signals->lights[i];

            /* Se a ambulância está travada/avançando em um X fixo (via vertical)
             * ou em um Y fixo (via horizontal), força a abertura de todas as luzes
             * daquela reta correspondente */
            const bool intercepts_ambulance = (
                (has_priority_x && light->wait_point.position.x == priority.x) ||
                (has_priority_y && light->wait_point.position.y == priority.y)
            );

            if (intercepts_ambulance) {
                light->target = TRAFFIC_LIGHT_GREEN;
            }
        }
    }
}

/**
 * @internal
 * @brief Executa uma única etapa da máquina de estados de uma luz.
 *
 * @details
 * Esta função atualiza a cor atualmente exibida pelo semáforo
 * (current) aproximando-a da cor desejada (target).
 *
 * A transição sempre respeita a seguinte máquina de estados:
 *
 * GREEN  → YELLOW → RED
 *
 * RED    → YELLOW → GREEN
 *
 * Dessa forma nunca ocorre uma mudança direta entre GREEN e RED,
 * garantindo que todos os veículos tenham um intervalo de segurança
 * representado pela luz amarela.
 *
 * @param light_state Ponteiro para o estado da luz que será atualizado.
 */
static void transition_light(SignalsState *light_state) {
    if (!light_state) {
        LOG("Error: parameter 'light_state' cannot be NULL.");
        return;
    }

    /* Verifica se a luz já atingiu o estado desejado.
     * Quando a cor atual coincide com a cor alvo, nenhuma transição é
     * necessária durante este tick. */
    if (light_state->current == light_state->target) {
        return;
    }

    switch (light_state->current) {
        /* Antes de fechar/abrir completamente uma via, a luz obrigatoriamente
         * passa pelo estado YELLOW. */
        case TRAFFIC_LIGHT_GREEN:
        case TRAFFIC_LIGHT_RED:
            light_state->current = TRAFFIC_LIGHT_YELLOW;
            break;

        /* Quando a luz já está amarela, o próximo estado depende da cor
         * alvo definida pela máquina de estados. */
        case TRAFFIC_LIGHT_YELLOW:

            if (light_state->target == TRAFFIC_LIGHT_GREEN) {
                light_state->current = TRAFFIC_LIGHT_GREEN;
            } else {
                light_state->current = TRAFFIC_LIGHT_RED;
            }

            break;

        default:
            break;
    }
}

/**
 * @internal
 * @brief Atualiza a máquina temporal dos semáforos.
 *
 * @details
 * Esta função controla o tempo de permanência de cada fase do semáforo.
 * Ela deve ser executada exatamente uma vez a cada tick da simulação.
 *
 * Enquanto ainda houver tempo restante na fase atual, apenas decrementa
 * o contador e mantém o estado atual.
 *
 * Quando o contador chega a zero, ocorre a transição para a próxima fase
 * da máquina de estados:
 *
 * GREEN → YELLOW → GREEN (eixo oposto)
 *
 * Após definir a nova fase, uma etapa da máquina de estados é aplicada a
 * todas as luzes da simulação por meio de transition_light().
 *
 * @param signals Controlador global dos semáforos.
 */
static void update_cycle(Signals *signals) {
    /* Consome um tick da fase atual.
     * Cada fase (GREEN ou YELLOW) permanece ativa durante um número
     * determinado de ticks. A cada chamada desta função, um tick é
     * consumido. */
    signals->phase_ticks--;

    /*  Caso ainda exista tempo restante, nenhuma alteração na máquina de
     * estados é realizada durante este tick. */
    if (signals->phase_ticks > 0) {
        return;
    }

    switch (signals->phase) {
        /* Final do período verde.
         * O eixo atualmente aberto permanecerá amarelo durante alguns
         * ticks antes de ser completamente fechado. */
        case PHASE_GREEN:
            signals->phase = PHASE_YELLOW;
            signals->phase_ticks = YELLOW_TIME;
            break;

        /* Final do período amarelo.
         * Após o tempo de segurança da luz amarela:
         * - o eixo ativo é invertido;
         * - os estados alvo das luzes são recalculados;
         * - inicia-se um novo período verde. */
        case PHASE_YELLOW:

            if (signals->current_axis == AXIS_HORIZONTAL) {
                signals->current_axis = AXIS_VERTICAL;
            } else {
                signals->current_axis = AXIS_HORIZONTAL;
            }

            signals->phase = PHASE_GREEN;
            signals->phase_ticks = GREEN_TIME;

            break;
    }

    /* Atualiza todas as luzes da simulação.
     * Cada luz executa exatamente uma etapa da máquina de estados,
     * aproximando a sua cor atual da cor alvo calculada anteriormente.
     */
    for (int i = 0; i < signals->light_count; i++) {
        transition_light(&signals->lights[i]);
    }
}


/**
 * @internal
 * @brief Localiza uma luz de trânsito a partir da coordenada de um WaitPoint.
 *
 * @details
 * Percorre o vetor contendo todas as luzes cadastradas no controlador e
 * procura aquela associada à coordenada informada.
 *
 * Como cada WaitPoint da malha viária possui exatamente um semáforo
 * correspondente, a busca é encerrada assim que uma correspondência é
 * encontrada.
 *
 * Esta função é utilizada internamente pelo módulo para converter uma
 * coordenada do mapa no índice da estrutura SignalsState
 * correspondente.
 *
 * @param signals Ponteiro para o controlador global de semáforos.
 * @param position Coordenada da célula WAIT a ser localizada.
 *
 * @retval >= 0 Índice da luz encontrada no vetor de luzes.
 * @retval -1 Não existe nenhuma luz associada à coordenada informada.
 */
static int find_light(const Signals *signals, MapCoord position) {
    if (signals == NULL) {
        return -1;
    }

    /* Percorre todas as luzes cadastradas.
     * O controlador mantém um vetor linear contendo o estado de todos os
     * semáforos da simulação. Cada elemento corresponde a um único
     * WaitPoint existente na malha viária. */
    for (int i = 0; i < signals->light_count; i++) {
        /* Verifica se a posição da luz coincide com a coordenada
         * procurada. A comparação é realizada utilizando as componentes X e Y da
         * coordenada. Havendo igualdade em ambas, a luz correspondente foi
         * encontrada.
         */
        if (signals->lights[i].wait_point.position.x == position.x &&
            signals->lights[i].wait_point.position.y == position.y) {
            /* O índice retornado poderá ser utilizado para acessar
             * diretamente a estrutura SignalsState correspondente.
             */
            return i;
        }
    }

    return -1;
}

/**
 * @internal
 * @brief Publica o estado atual das luzes no buffer ativo.
 *
 * @details
 * Copia a posição e a cor atual de cada luz para o buffer que está
 * marcado como ativo (buffers[active_index]). Deve ser chamada dentro
 * da região protegida pelo mutex principal, após update_cycle, para
 * garantir que a cópia reflita um estado consistente de lights[].
 *
 * Esta função apenas escreve no buffer; a troca de qual buffer está
 * ativo é feita separadamente por signals_swap_buffers, chamada
 * pelo clock no ponto de barreira da simulação.
 *
 * @param signals Ponteiro para o controlador global de semáforos.
 */
static void publish_state(const Signals *signals) {
    const SignalsBuffer *active = &signals->buffers[signals->active_buffer];

    for (int i = 0; i < signals->light_count; i++) {
        active->lights[i].position = signals->lights[i].wait_point.position;
        active->lights[i].color = signals->lights[i].current;
    }
}
