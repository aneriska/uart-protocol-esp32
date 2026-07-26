#include "protocol.h"

#include <string.h>

/*
 * Сбрасывает сборку текущего пакета,
 * но сохраняет накопленные счётчики ошибок.
 */
static void protocol_reset_frame(protocol_parser_t *parser)
{
    parser->state = PROTOCOL_STATE_WAIT_HEADER_FIRST;

    parser->data_index = 0;

    parser->calculated_checksum = 0;
    parser->received_checksum = 0;

    parser->packet.command = 0;
    parser->packet.data_length = 0;
}

/*
 * После ошибки проверяем текущий байт.
 *
 * Если он равен 0xFE, возможно, это начало следующего пакета.
 * Поэтому сразу переходим в ожидание второго байта заголовка.
 */
static void protocol_resynchronize(
    protocol_parser_t *parser,
    uint8_t current_byte
)
{
    protocol_reset_frame(parser);

    if (current_byte == PROTOCOL_HEADER_FIRST)
    {
        parser->state = PROTOCOL_STATE_WAIT_HEADER_SECOND;
    }
}

void protocol_parser_init(protocol_parser_t *parser)
{
    if (parser == NULL)
    {
        return;
    }

    memset(parser, 0, sizeof(*parser));

    parser->state = PROTOCOL_STATE_WAIT_HEADER_FIRST;
}

void protocol_parser_reset(protocol_parser_t *parser)
{
    if (parser == NULL)
    {
        return;
    }

    protocol_reset_frame(parser);
}

uint16_t protocol_calculate_checksum(
    const uint8_t *data,
    uint16_t data_length
)
{
    if (data == NULL && data_length > 0)
    {
        return 0;
    }

    uint16_t checksum = 0;

    for (uint16_t index = 0; index < data_length; index++)
    {
        checksum = (uint16_t)(checksum + data[index]);
    }

    return checksum;
}

size_t protocol_serialize(
    const protocol_packet_t *packet,
    uint8_t *output,
    size_t output_capacity
)
{
    if (packet == NULL || output == NULL)
    {
        return 0;
    }

    if (packet->data_length > PROTOCOL_MAX_DATA_SIZE)
    {
        return 0;
    }

    const size_t packet_size =
        PROTOCOL_OVERHEAD_SIZE + packet->data_length;

    if (output_capacity < packet_size)
    {
        return 0;
    }

    size_t position = 0;

    /*
     * Header.
     */
    output[position++] = PROTOCOL_HEADER_FIRST;
    output[position++] = PROTOCOL_HEADER_SECOND;

    /*
     * Command.
     */
    output[position++] = packet->command;

    /*
     * Data Length, big-endian:
     * сначала старший байт, затем младший.
     */
    output[position++] =
        (uint8_t)(packet->data_length >> 8);

    output[position++] =
        (uint8_t)(packet->data_length & 0xFF);

    /*
     * Data Content.
     */
    for (uint16_t index = 0;
         index < packet->data_length;
         index++)
    {
        output[position++] = packet->data[index];
    }

    /*
     * Checksum.
     */
    const uint16_t checksum =
        protocol_calculate_checksum(
            packet->data,
            packet->data_length
        );

    output[position++] = (uint8_t)(checksum >> 8);
    output[position++] = (uint8_t)(checksum & 0xFF);

    /*
     * Tail.
     */
    output[position++] = PROTOCOL_TAIL_FIRST;
    output[position++] = PROTOCOL_TAIL_SECOND;

    return position;
}

protocol_feed_result_t protocol_parser_feed(
    protocol_parser_t *parser,
    uint8_t byte,
    protocol_packet_t *out_packet
)
{
    if (parser == NULL)
    {
        return PROTOCOL_FEED_ERROR;
    }

    switch (parser->state)
    {
        case PROTOCOL_STATE_WAIT_HEADER_FIRST:
        {
            if (byte == PROTOCOL_HEADER_FIRST)
            {
                parser->state =
                    PROTOCOL_STATE_WAIT_HEADER_SECOND;
            }

            break;
        }

        case PROTOCOL_STATE_WAIT_HEADER_SECOND:
        {
            if (byte == PROTOCOL_HEADER_SECOND)
            {
                parser->state = PROTOCOL_STATE_COMMAND;
            }
            else if (byte == PROTOCOL_HEADER_FIRST)
            {
                /*
                 * Последовательность FE FE EF.
                 *
                 * Второй FE рассматриваем как возможное
                 * начало нового заголовка.
                 */
                parser->state =
                    PROTOCOL_STATE_WAIT_HEADER_SECOND;
            }
            else
            {
                parser->state =
                    PROTOCOL_STATE_WAIT_HEADER_FIRST;
            }

            break;
        }

        case PROTOCOL_STATE_COMMAND:
        {
            parser->packet.command = byte;

            parser->state =
                PROTOCOL_STATE_LENGTH_HIGH;

            break;
        }

        case PROTOCOL_STATE_LENGTH_HIGH:
        {
            parser->packet.data_length =
                (uint16_t)byte << 8;

            parser->state =
                PROTOCOL_STATE_LENGTH_LOW;

            break;
        }

        case PROTOCOL_STATE_LENGTH_LOW:
        {
            parser->packet.data_length |= byte;

            if (parser->packet.data_length >
                PROTOCOL_MAX_DATA_SIZE)
            {
                parser->length_errors++;

                protocol_resynchronize(parser, byte);

                return PROTOCOL_FEED_ERROR;
            }

            parser->data_index = 0;
            parser->calculated_checksum = 0;

            if (parser->packet.data_length == 0)
            {
                parser->state =
                    PROTOCOL_STATE_CHECKSUM_HIGH;
            }
            else
            {
                parser->state =
                    PROTOCOL_STATE_DATA;
            }

            break;
        }

        case PROTOCOL_STATE_DATA:
        {
            parser->packet.data[parser->data_index] = byte;

            parser->calculated_checksum =
                (uint16_t)(
                    parser->calculated_checksum + byte
                );

            parser->data_index++;

            if (parser->data_index >=
                parser->packet.data_length)
            {
                parser->state =
                    PROTOCOL_STATE_CHECKSUM_HIGH;
            }

            break;
        }

        case PROTOCOL_STATE_CHECKSUM_HIGH:
        {
            parser->received_checksum =
                (uint16_t)byte << 8;

            parser->state =
                PROTOCOL_STATE_CHECKSUM_LOW;

            break;
        }

        case PROTOCOL_STATE_CHECKSUM_LOW:
        {
            parser->received_checksum |= byte;

            parser->state =
                PROTOCOL_STATE_TAIL_FIRST;

            break;
        }

        case PROTOCOL_STATE_TAIL_FIRST:
        {
            if (byte != PROTOCOL_TAIL_FIRST)
            {
                parser->tail_errors++;

                protocol_resynchronize(parser, byte);

                return PROTOCOL_FEED_ERROR;
            }

            parser->state =
                PROTOCOL_STATE_TAIL_SECOND;

            break;
        }

        case PROTOCOL_STATE_TAIL_SECOND:
        {
            if (byte != PROTOCOL_TAIL_SECOND)
            {
                parser->tail_errors++;

                protocol_resynchronize(parser, byte);

                return PROTOCOL_FEED_ERROR;
            }

            if (parser->calculated_checksum !=
                parser->received_checksum)
            {
                parser->checksum_errors++;

                protocol_reset_frame(parser);

                return PROTOCOL_FEED_ERROR;
            }

            if (out_packet != NULL)
            {
                *out_packet = parser->packet;
            }

            protocol_reset_frame(parser);

            return PROTOCOL_FEED_PACKET_READY;
        }

        default:
        {
            protocol_reset_frame(parser);

            return PROTOCOL_FEED_ERROR;
        }
    }

    return PROTOCOL_FEED_IN_PROGRESS;
}