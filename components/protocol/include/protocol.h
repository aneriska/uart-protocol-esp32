#ifndef PROTOCOL_H
#define PROTOCOL_H

#include <stddef.h>
#include <stdint.h>

/*
 * Максимальный размер поля данных, который хранится в памяти.
 *
 * В протоколе длина передаётся двумя байтами и теоретически
 * может достигать 65535, но используемые в задании команды
 * содержат только 4 или 8 байтов данных.
 */
#define PROTOCOL_MAX_DATA_SIZE 256U

/*
 * Размер всех служебных полей:
 *
 * Header      2
 * Command     1
 * Data Length 2
 * Checksum    2
 * Tail        2
 *
 * Итого: 9 байтов без учёта данных.
 */
#define PROTOCOL_OVERHEAD_SIZE 9U

#define PROTOCOL_HEADER_FIRST  0xFE
#define PROTOCOL_HEADER_SECOND 0xEF

#define PROTOCOL_TAIL_FIRST    0x0D
#define PROTOCOL_TAIL_SECOND   0x0A

/*
 * Уже разобранный пакет.
 */
typedef struct
{
    uint8_t command;

    uint16_t data_length;

    uint8_t data[PROTOCOL_MAX_DATA_SIZE];
} protocol_packet_t;

/*
 * Состояния конечного автомата.
 *
 * Парсер не ждёт сразу целый пакет.
 * Каждый новый байт переводит его в следующее состояние.
 */
typedef enum
{
    PROTOCOL_STATE_WAIT_HEADER_FIRST = 0,
    PROTOCOL_STATE_WAIT_HEADER_SECOND,
    PROTOCOL_STATE_COMMAND,
    PROTOCOL_STATE_LENGTH_HIGH,
    PROTOCOL_STATE_LENGTH_LOW,
    PROTOCOL_STATE_DATA,
    PROTOCOL_STATE_CHECKSUM_HIGH,
    PROTOCOL_STATE_CHECKSUM_LOW,
    PROTOCOL_STATE_TAIL_FIRST,
    PROTOCOL_STATE_TAIL_SECOND
} protocol_parser_state_t;

/*
 * Результат приёма одного байта.
 */
typedef enum
{
    PROTOCOL_FEED_IN_PROGRESS = 0,
    PROTOCOL_FEED_PACKET_READY,
    PROTOCOL_FEED_ERROR
} protocol_feed_result_t;

/*
 * Состояние парсера и счётчики ошибок.
 */
typedef struct
{
    protocol_parser_state_t state;

    protocol_packet_t packet;

    size_t data_index;

    uint16_t calculated_checksum;
    uint16_t received_checksum;

    uint32_t checksum_errors;
    uint32_t length_errors;
    uint32_t tail_errors;
} protocol_parser_t;

/*
 * Инициализация парсера.
 */
void protocol_parser_init(protocol_parser_t *parser);
void protocol_parser_reset(protocol_parser_t *parser);

/*
 * Передача одного принятого байта конечному автомату.
 *
 * Если пакет полностью принят, функция возвращает
 * PROTOCOL_FEED_PACKET_READY и копирует пакет в out_packet.
 */
protocol_feed_result_t protocol_parser_feed(
    protocol_parser_t *parser,
    uint8_t byte,
    protocol_packet_t *out_packet
);

/*
 * Сумма байтов поля Data Content.
 */
uint16_t protocol_calculate_checksum(
    const uint8_t *data,
    uint16_t data_length
);

/*
 * Преобразование структуры пакета в последовательность байтов.
 *
 * Возвращает размер сформированного пакета.
 * При ошибке возвращает 0.
 */
size_t protocol_serialize(
    const protocol_packet_t *packet,
    uint8_t *output,
    size_t output_capacity
);

#endif