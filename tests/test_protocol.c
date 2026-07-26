#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "protocol.h"


static const uint8_t KEY_UP_PACKET[] =
{
    0xFE,
    0xEF,
    0x22,
    0x00,
    0x04,
    0x40,
    0x00,
    0x00,
    0x00,
    0x00,
    0x40,
    0x0D,
    0x0A
};


static const uint8_t KEY_RIGHT_PACKET[] =
{
    0xFE,
    0xEF,
    0x22,
    0x00,
    0x04,
    0x40,
    0x03,
    0x00,
    0x00,
    0x00,
    0x43,
    0x0D,
    0x0A
};


static void test_checksum_calculation(void)
{
    const uint8_t data[] =
    {
        0x40,
        0x03,
        0x00,
        0x00
    };

    const uint16_t checksum =
        protocol_calculate_checksum(
            data,
            sizeof(data)
        );

    assert(checksum == 0x0043);

    printf(
        "[PASS] checksum calculation\n"
    );
}


static void test_serialize_key_up(void)
{
    protocol_packet_t packet;

    memset(
        &packet,
        0,
        sizeof(packet)
    );

    packet.command = 0x22;
    packet.data_length = 4;

    packet.data[0] = 0x40;
    packet.data[1] = 0x00;
    packet.data[2] = 0x00;
    packet.data[3] = 0x00;

    uint8_t output[32];

    const size_t output_length =
        protocol_serialize(
            &packet,
            output,
            sizeof(output)
        );

    assert(
        output_length ==
        sizeof(KEY_UP_PACKET)
    );

    assert(
        memcmp(
            output,
            KEY_UP_PACKET,
            sizeof(KEY_UP_PACKET)
        ) == 0
    );

    printf(
        "[PASS] serialize key Up\n"
    );
}


static void test_parse_valid_packet(void)
{
    protocol_parser_t parser;
    protocol_packet_t packet;

    protocol_parser_init(&parser);

    protocol_feed_result_t result =
        PROTOCOL_FEED_IN_PROGRESS;

    for (
        size_t index = 0;
        index < sizeof(KEY_UP_PACKET);
        index++
    )
    {
        result =
            protocol_parser_feed(
                &parser,
                KEY_UP_PACKET[index],
                &packet
            );

        if (
            index <
            sizeof(KEY_UP_PACKET) - 1
        )
        {
            assert(
                result ==
                PROTOCOL_FEED_IN_PROGRESS
            );
        }
    }

    assert(
        result ==
        PROTOCOL_FEED_PACKET_READY
    );

    assert(packet.command == 0x22);
    assert(packet.data_length == 4);

    assert(packet.data[0] == 0x40);
    assert(packet.data[1] == 0x00);
    assert(packet.data[2] == 0x00);
    assert(packet.data[3] == 0x00);

    printf(
        "[PASS] parse valid packet\n"
    );
}


static void test_garbage_before_packet(void)
{
    static const uint8_t garbage[] =
    {
        0x11,
        0x92,
        0xFF,
        0x00,
        0xFE,
        0x01,
        0xAB
    };

    protocol_parser_t parser;
    protocol_packet_t packet;

    protocol_parser_init(&parser);

    for (
        size_t index = 0;
        index < sizeof(garbage);
        index++
    )
    {
        const protocol_feed_result_t result =
            protocol_parser_feed(
                &parser,
                garbage[index],
                &packet
            );

        assert(
            result !=
            PROTOCOL_FEED_PACKET_READY
        );
    }

    protocol_feed_result_t result =
        PROTOCOL_FEED_IN_PROGRESS;

    for (
        size_t index = 0;
        index < sizeof(KEY_UP_PACKET);
        index++
    )
    {
        result =
            protocol_parser_feed(
                &parser,
                KEY_UP_PACKET[index],
                &packet
            );
    }

    assert(
        result ==
        PROTOCOL_FEED_PACKET_READY
    );

    assert(packet.data[1] == 0);

    printf(
        "[PASS] garbage before packet\n"
    );
}


static void test_invalid_checksum(void)
{
    uint8_t corrupted_packet[
        sizeof(KEY_UP_PACKET)
    ];

    memcpy(
        corrupted_packet,
        KEY_UP_PACKET,
        sizeof(KEY_UP_PACKET)
    );

    /*
     * Младший байт checksum расположен
     * перед двумя байтами Tail.
     */
    corrupted_packet[
        sizeof(corrupted_packet) - 3
    ] ^= 0x01;

    protocol_parser_t parser;
    protocol_packet_t packet;

    protocol_parser_init(&parser);

    protocol_feed_result_t result =
        PROTOCOL_FEED_IN_PROGRESS;

    for (
        size_t index = 0;
        index < sizeof(corrupted_packet);
        index++
    )
    {
        result =
            protocol_parser_feed(
                &parser,
                corrupted_packet[index],
                &packet
            );
    }

    assert(
        result ==
        PROTOCOL_FEED_ERROR
    );

    assert(
        parser.checksum_errors == 1
    );

    printf(
        "[PASS] invalid checksum rejected\n"
    );
}


static void test_invalid_length(void)
{
    /*
     * Data Length = 0x0101 = 257.
     *
     * В нашей реализации максимально
     * допустимый размер равен 256 байтам.
     */
    static const uint8_t invalid_header[] =
    {
        0xFE,
        0xEF,
        0x22,
        0x01,
        0x01
    };

    protocol_parser_t parser;
    protocol_packet_t packet;

    protocol_parser_init(&parser);

    protocol_feed_result_t result =
        PROTOCOL_FEED_IN_PROGRESS;

    for (
        size_t index = 0;
        index < sizeof(invalid_header);
        index++
    )
    {
        result =
            protocol_parser_feed(
                &parser,
                invalid_header[index],
                &packet
            );
    }

    assert(
        result ==
        PROTOCOL_FEED_ERROR
    );

    assert(
        parser.length_errors == 1
    );

    printf(
        "[PASS] oversized length rejected\n"
    );
}


static void test_reset_after_truncated_packet(void)
{
    protocol_parser_t parser;
    protocol_packet_t packet;

    protocol_parser_init(&parser);

    /*
     * Передаём только начало пакета.
     */
    for (size_t index = 0; index < 7; index++)
    {
        const protocol_feed_result_t result =
            protocol_parser_feed(
                &parser,
                KEY_UP_PACKET[index],
                &packet
            );

        assert(
            result ==
            PROTOCOL_FEED_IN_PROGRESS
        );
    }

    assert(
        parser.state !=
        PROTOCOL_STATE_WAIT_HEADER_FIRST
    );

    /*
     * Имитируем тайм-аут.
     */
    protocol_parser_reset(&parser);

    assert(
        parser.state ==
        PROTOCOL_STATE_WAIT_HEADER_FIRST
    );

    protocol_feed_result_t result =
        PROTOCOL_FEED_IN_PROGRESS;

    /*
     * После сброса передаём полноценный Right.
     */
    for (
        size_t index = 0;
        index < sizeof(KEY_RIGHT_PACKET);
        index++
    )
    {
        result =
            protocol_parser_feed(
                &parser,
                KEY_RIGHT_PACKET[index],
                &packet
            );
    }

    assert(
        result ==
        PROTOCOL_FEED_PACKET_READY
    );

    assert(packet.data[1] == 3);

    printf(
        "[PASS] reset after truncated packet\n"
    );
}


static void test_repeated_header_byte(void)
{
    /*
     * Проверяем поток:
     *
     * FE FE EF ...
     *
     * Второй FE должен стать началом
     * нового корректного заголовка.
     */
    protocol_parser_t parser;
    protocol_packet_t packet;

    protocol_parser_init(&parser);

    assert(
        protocol_parser_feed(
            &parser,
            0xFE,
            &packet
        ) == PROTOCOL_FEED_IN_PROGRESS
    );

    protocol_feed_result_t result =
        PROTOCOL_FEED_IN_PROGRESS;

    for (
        size_t index = 0;
        index < sizeof(KEY_UP_PACKET);
        index++
    )
    {
        result =
            protocol_parser_feed(
                &parser,
                KEY_UP_PACKET[index],
                &packet
            );
    }

    assert(
        result ==
        PROTOCOL_FEED_PACKET_READY
    );

    printf(
        "[PASS] repeated header byte\n"
    );
}


int main(void)
{
    printf(
        "Running protocol unit tests...\n\n"
    );

    test_checksum_calculation();
    test_serialize_key_up();
    test_parse_valid_packet();
    test_garbage_before_packet();
    test_invalid_checksum();
    test_invalid_length();
    test_reset_after_truncated_packet();
    test_repeated_header_byte();

    printf(
        "\nAll protocol tests passed.\n"
    );

    return 0;
}