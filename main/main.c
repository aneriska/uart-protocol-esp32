#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <ctype.h>
#include <string.h>

#include "driver/uart.h"

#include "esp_err.h"
#include "esp_log.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "protocol.h"


#define HOST_UART UART_NUM_1
#define SOC_UART  UART_NUM_2

#define HOST_RX_PIN 16
#define HOST_TX_PIN 17

#define SOC_RX_PIN 25
#define SOC_TX_PIN 26

#define UART_BAUD_RATE 115200
#define UART_BUFFER_SIZE 1024


/*
 * Коды поля Command.
 *
 * В примерах технического задания:
 * 0x22 используется для клавиш и установки частоты;
 * 0xA2 используется для запроса и ответа.
 */
#define COMMAND_HOST_TO_SOC 0x22
#define COMMAND_SOC_TO_HOST 0xA2


/*
 * Первый байт поля Data Content.
 */
#define CMD_TYPE_KEY        0x40
#define CMD_TYPE_FREQ_SET   0x50
#define CMD_TYPE_FREQ_GET   0x51
#define CMD_TYPE_STATUS     0x52


static const char *TAG = "UART_PROTOCOL";


typedef struct
{
    uint8_t band;
    uint8_t channel;
    uint8_t hop;
} radio_state_t;


/*
 * Текущее состояние радиопараметров SoC.
 */
static radio_state_t g_radio_state =
{
    .band = 0,
    .channel = 0,
    .hop = 0
};


/*
 * Настройка аппаратного UART.
 */
static void configure_uart(
    uart_port_t uart_port,
    int tx_pin,
    int rx_pin
)
{
    const uart_config_t uart_config =
    {
        .baud_rate = UART_BAUD_RATE,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT
    };

    ESP_ERROR_CHECK(
        uart_param_config(
            uart_port,
            &uart_config
        )
    );

    ESP_ERROR_CHECK(
        uart_set_pin(
            uart_port,
            tx_pin,
            rx_pin,
            UART_PIN_NO_CHANGE,
            UART_PIN_NO_CHANGE
        )
    );

    ESP_ERROR_CHECK(
        uart_driver_install(
            uart_port,
            UART_BUFFER_SIZE,
            UART_BUFFER_SIZE,
            0,
            NULL,
            0
        )
    );
}


/*
 * Печать массива байтов в HEX.
 */
static void print_hex_packet(
    const char *prefix,
    const uint8_t *data,
    size_t length
)
{
    printf("%s", prefix);

    for (size_t index = 0; index < length; index++)
    {
        printf(" %02X", data[index]);
    }

    printf("\n");
}


/*
 * Сериализация и отправка нормального пакета.
 */
static bool send_packet(
    uart_port_t uart_port,
    const char *prefix,
    const protocol_packet_t *packet
)
{
    uint8_t output[
        PROTOCOL_MAX_DATA_SIZE +
        PROTOCOL_OVERHEAD_SIZE
    ];

    const size_t output_length =
        protocol_serialize(
            packet,
            output,
            sizeof(output)
        );

    if (output_length == 0)
    {
        ESP_LOGE(
            TAG,
            "%s serialization failed",
            prefix
        );

        return false;
    }

    print_hex_packet(
        prefix,
        output,
        output_length
    );

    const int written =
        uart_write_bytes(
            uart_port,
            output,
            output_length
        );

    if (written != (int)output_length)
    {
        ESP_LOGE(
            TAG,
            "%s only %d of %u bytes sent",
            prefix,
            written,
            (unsigned int)output_length
        );

        return false;
    }

    return true;
}


/*
 * Отправка заранее подготовленного массива байтов.
 * Используется для проверки повреждённых пакетов.
 */
static bool send_raw_bytes(
    uart_port_t uart_port,
    const char *prefix,
    const uint8_t *data,
    size_t length
)
{
    if (data == NULL || length == 0)
    {
        return false;
    }

    print_hex_packet(
        prefix,
        data,
        length
    );

    const int written =
        uart_write_bytes(
            uart_port,
            data,
            length
        );

    if (written != (int)length)
    {
        ESP_LOGE(
            TAG,
            "%s only %d of %u bytes sent",
            prefix,
            written,
            (unsigned int)length
        );

        return false;
    }

    return true;
}

static const char *get_band_name(uint8_t band)
{
    switch (band)
    {
        case 0:
            return "A";

        case 1:
            return "B";

        case 2:
            return "C";

        default:
            return "UNKNOWN";
    }
}


/*
 * Название клавиши.
 */
static const char *get_key_name(
    uint8_t key_num,
    uint8_t press_type
)
{
    if (key_num == 5 && press_type == 1)
    {
        return "Upgrade";
    }

    if (key_num == 7 && press_type == 1)
    {
        return "Force 720p60";
    }

    if (press_type != 0)
    {
        return "Unknown";
    }

    switch (key_num)
    {
        case 0:
            return "Up";

        case 1:
            return "Down";

        case 2:
            return "Left";

        case 3:
            return "Right";

        case 4:
            return "Confirm";

        case 5:
            return "Pairing";

        case 6:
            return "Recording";

        case 7:
            return "Back";

        case 9:
            return "Debug3 Mode";

        default:
            return "Unknown";
    }
}


/*
 * SoC отправляет текущее состояние частоты.
 */
static void soc_send_frequency_response(void)
{
    protocol_packet_t response =
    {
        .command = COMMAND_SOC_TO_HOST,
        .data_length = 8,
        .data =
        {
            CMD_TYPE_FREQ_GET,
            g_radio_state.band,
            g_radio_state.channel,
            g_radio_state.hop,
            0,
            0,
            0,
            0
        }
    };

    send_packet(
        SOC_UART,
        "[SOC] TX:",
        &response
    );
}


/*
 * SoC отправляет тестовое состояние радиотракта.
 *
 * Принятое допущение:
 * rssi1 и rssi2 передаются как положительная
 * величина модуля отрицательного значения в dBm.
 *
 * Например 70 означает -70 dBm.
 */
static void soc_send_status_response(void)
{
    protocol_packet_t response =
    {
        .command = COMMAND_SOC_TO_HOST,
        .data_length = 8,
        .data =
        {
            CMD_TYPE_STATUS,

            70, /* value[0]: RSSI1 = -70 dBm */
            68, /* value[1]: RSSI2 = -68 dBm */
            0,  /* value[2]: reserved */

            12, /* value[3]: speed = 12 Mbit/s */
            5,  /* value[4]: latency = 5 ms */
            1,  /* value[5]: bb connect = true */
            0   /* value[6]: reserved */
        }
    };

    send_packet(
        SOC_UART,
        "[SOC] TX:",
        &response
    );
}


/*
 * Обработка пакета на стороне SoC.
 */
static void process_soc_packet(
    const protocol_packet_t *packet
)
{
    if (packet == NULL)
    {
        return;
    }

    ESP_LOGI(
        TAG,
        "[SOC] Packet accepted: command=0x%02X, length=%u",
        packet->command,
        packet->data_length
    );

    /*
     * Команда клавиши.
     */
    if (
        packet->command == COMMAND_HOST_TO_SOC &&
        packet->data_length == 4 &&
        packet->data[0] == CMD_TYPE_KEY
    )
    {
        const uint8_t key_num =
            packet->data[1];

        const uint8_t press_type =
            packet->data[2];

        const char *key_name =
            get_key_name(
                key_num,
                press_type
            );

        if (key_name[0] == 'U' &&
            key_name[1] == 'n')
        {
            ESP_LOGW(
                TAG,
                "[SOC] Invalid key: key_num=%u, press_type=%u",
                key_num,
                press_type
            );

            return;
        }

        ESP_LOGI(
            TAG,
            "[SOC] Key command: %s",
            key_name
        );

        return;
    }

    /*
     * Радиокоманды имеют длину данных 8 байтов.
     */
    if (packet->data_length == 8)
    {
        const uint8_t cmd_type =
            packet->data[0];

        /*
         * Установка частоты.
         */
        if (
            packet->command == COMMAND_HOST_TO_SOC &&
            cmd_type == CMD_TYPE_FREQ_SET
        )
        {
            const uint8_t band =
                packet->data[1];

            const uint8_t channel =
                packet->data[2];

            const uint8_t hop =
                packet->data[3];

            /*
             * band: 0...2
             * channel: 0...16
             * hop: 0 или 1
             */
            if (
                band > 2 ||
                channel > 16 ||
                hop > 1
            )
            {
                ESP_LOGW(
                    TAG,
                    "[SOC] Invalid frequency values: "
                    "band=%u, channel=%u, hop=%u",
                    band,
                    channel,
                    hop
                );

                return;
            }

            g_radio_state.band = band;
            g_radio_state.channel = channel;
            g_radio_state.hop = hop;

            ESP_LOGI(
                TAG,
                "[SOC] Frequency updated: "
                "band=%s, channel=%u, mode=%s",
                get_band_name(g_radio_state.band),
                g_radio_state.channel,
                g_radio_state.hop
                    ? "hop"
                    : "fixed"
            );

            return;
        }

        /*
         * Запрос текущей частоты.
         */
        if (
            packet->command == COMMAND_SOC_TO_HOST &&
            cmd_type == CMD_TYPE_FREQ_GET
        )
        {
            ESP_LOGI(
                TAG,
                "[SOC] Frequency state requested"
            );

            soc_send_frequency_response();

            return;
        }

        /*
         * Запрос статуса.
         */
        if (
            packet->command == COMMAND_SOC_TO_HOST &&
            cmd_type == CMD_TYPE_STATUS
        )
        {
            ESP_LOGI(
                TAG,
                "[SOC] Radio status requested"
            );

            soc_send_status_response();

            return;
        }
    }

    ESP_LOGW(
        TAG,
        "[SOC] Unknown or unsupported packet"
    );
}


/*
 * Обработка ответа на стороне Host.
 */
static void process_host_packet(
    const protocol_packet_t *packet
)
{
    if (packet == NULL)
    {
        return;
    }

    ESP_LOGI(
        TAG,
        "[HOST] Packet accepted: command=0x%02X, length=%u",
        packet->command,
        packet->data_length
    );

    if (
        packet->command != COMMAND_SOC_TO_HOST ||
        packet->data_length != 8
    )
    {
        ESP_LOGW(
            TAG,
            "[HOST] Unexpected response format"
        );

        return;
    }

    const uint8_t cmd_type =
        packet->data[0];

    /*
     * Ответ с текущей частотой.
     */
    if (cmd_type == CMD_TYPE_FREQ_GET)
    {
        const uint8_t band =
            packet->data[1];

        const uint8_t channel =
            packet->data[2];

        const uint8_t hop =
            packet->data[3];

        ESP_LOGI(
            TAG,
            "[HOST] Current frequency: "
            "band=%s, channel=%u, mode=%s",
            get_band_name(band),
            channel,
            hop ? "hop" : "fixed"
        );

        return;
    }

    /*
     * Ответ со статусом радиотракта.
     */
    if (cmd_type == CMD_TYPE_STATUS)
    {
        const int rssi1 =
            -(int)packet->data[1];

        const int rssi2 =
            -(int)packet->data[2];

        const uint8_t speed =
            packet->data[4];

        const uint8_t latency =
            packet->data[5];

        const uint8_t connected =
            packet->data[6];

        ESP_LOGI(
            TAG,
            "[HOST] Radio status: "
            "RSSI1=%d dBm, RSSI2=%d dBm, "
            "speed=%u Mbit/s, latency=%u ms, "
            "connected=%s",
            rssi1,
            rssi2,
            speed,
            latency,
            connected ? "yes" : "no"
        );

        return;
    }

    ESP_LOGW(
        TAG,
        "[HOST] Unknown response cmd_type=0x%02X",
        cmd_type
    );
}


/*
 * Задача приёма на стороне SoC.
 */
static void soc_receive_task(void *parameter)
{
    (void)parameter;

    protocol_parser_t parser;
    protocol_packet_t packet;

    protocol_parser_init(&parser);

    uint8_t receive_buffer[64];

    while (1)
    {
        const int received_length =
            uart_read_bytes(
                SOC_UART,
                receive_buffer,
                sizeof(receive_buffer),
                pdMS_TO_TICKS(100)
            );

if (received_length <= 0)
{
    /*
     * Если приём уже начался, но продолжение пакета
     * не пришло за время ожидания, пакет считается оборванным.
     */
    if (
        parser.state !=
        PROTOCOL_STATE_WAIT_HEADER_FIRST
    )
    {
        ESP_LOGW(
            TAG,
            "[SOC] Incomplete packet timed out. "
            "Parser reset."
        );

        protocol_parser_reset(&parser);
    }

    continue;
}

        for (
            int index = 0;
            index < received_length;
            index++
        )
        {
            const protocol_feed_result_t result =
                protocol_parser_feed(
                    &parser,
                    receive_buffer[index],
                    &packet
                );

            if (result == PROTOCOL_FEED_PACKET_READY)
            {
                process_soc_packet(&packet);
            }
            else if (result == PROTOCOL_FEED_ERROR)
            {
                ESP_LOGW(
                    TAG,
                    "[SOC] Packet rejected: "
                    "checksum=%lu, length=%lu, tail=%lu",
                    (unsigned long)parser.checksum_errors,
                    (unsigned long)parser.length_errors,
                    (unsigned long)parser.tail_errors
                );
            }
        }
    }
}


/*
 * Задача приёма ответов на стороне Host.
 */
static void host_receive_task(void *parameter)
{
    (void)parameter;

    protocol_parser_t parser;
    protocol_packet_t packet;

    protocol_parser_init(&parser);

    uint8_t receive_buffer[64];

    while (1)
    {
        const int received_length =
            uart_read_bytes(
                HOST_UART,
                receive_buffer,
                sizeof(receive_buffer),
                pdMS_TO_TICKS(100)
            );

if (received_length <= 0)
{
    if (
        parser.state !=
        PROTOCOL_STATE_WAIT_HEADER_FIRST
    )
    {
        ESP_LOGW(
            TAG,
            "[HOST] Incomplete response timed out. "
            "Parser reset."
        );

        protocol_parser_reset(&parser);
    }

    continue;
}

        for (
            int index = 0;
            index < received_length;
            index++
        )
        {
            const protocol_feed_result_t result =
                protocol_parser_feed(
                    &parser,
                    receive_buffer[index],
                    &packet
                );

            if (result == PROTOCOL_FEED_PACKET_READY)
            {
                process_host_packet(&packet);
            }
            else if (result == PROTOCOL_FEED_ERROR)
            {
                ESP_LOGW(
                    TAG,
                    "[HOST] Response rejected: "
                    "checksum=%lu, length=%lu, tail=%lu",
                    (unsigned long)parser.checksum_errors,
                    (unsigned long)parser.length_errors,
                    (unsigned long)parser.tail_errors
                );
            }
        }
    }
}


/*
 * Host отправляет команду клавиши.
 */
static void host_send_key(
    uint8_t key_num,
    uint8_t press_type
)
{
    protocol_packet_t packet =
    {
        .command = COMMAND_HOST_TO_SOC,
        .data_length = 4,
        .data =
        {
            CMD_TYPE_KEY,
            key_num,
            press_type,
            0
        }
    };

    send_packet(
        HOST_UART,
        "[HOST] TX:",
        &packet
    );
}


/*
 * Host устанавливает частоту.
 */
static void host_send_frequency_set(
    uint8_t band,
    uint8_t channel,
    uint8_t hop
)
{
    protocol_packet_t packet =
    {
        .command = COMMAND_HOST_TO_SOC,
        .data_length = 8,
        .data =
        {
            CMD_TYPE_FREQ_SET,
            band,
            channel,
            hop,
            0,
            0,
            0,
            0
        }
    };

    send_packet(
        HOST_UART,
        "[HOST] TX:",
        &packet
    );
}


/*
 * Host запрашивает текущее состояние частоты.
 */
static void host_send_frequency_get(void)
{
    protocol_packet_t packet =
    {
        .command = COMMAND_SOC_TO_HOST,
        .data_length = 8,
        .data =
        {
            CMD_TYPE_FREQ_GET,
            0,
            0,
            0,
            0,
            0,
            0,
            0
        }
    };

    send_packet(
        HOST_UART,
        "[HOST] TX:",
        &packet
    );
}


/*
 * Host запрашивает статус радиотракта.
 */
static void host_send_status_request(void)
{
    protocol_packet_t packet =
    {
        .command = COMMAND_SOC_TO_HOST,
        .data_length = 8,
        .data =
        {
            CMD_TYPE_STATUS,
            0,
            0,
            0,
            0,
            0,
            0,
            0
        }
    };

    send_packet(
        HOST_UART,
        "[HOST] TX:",
        &packet
    );
}

/*
 * Отправка корректного пакета Up,
 * в котором намеренно повреждена checksum.
 */
static void host_test_bad_checksum(void)
{
    protocol_packet_t packet =
    {
        .command = COMMAND_HOST_TO_SOC,
        .data_length = 4,
        .data =
        {
            CMD_TYPE_KEY,
            0,
            0,
            0
        }
    };

    uint8_t raw_packet[
        PROTOCOL_MAX_DATA_SIZE +
        PROTOCOL_OVERHEAD_SIZE
    ];

    const size_t length =
        protocol_serialize(
            &packet,
            raw_packet,
            sizeof(raw_packet)
        );

    if (length < 4)
    {
        ESP_LOGE(
            TAG,
            "[TEST] Failed to create checksum test"
        );

        return;
    }

    /*
     * Последние два байта — Tail.
     * Перед ними находятся два байта checksum.
     * length - 3 — младший байт checksum.
     */
    raw_packet[length - 3] ^= 0x01;

    send_raw_bytes(
        HOST_UART,
        "[TEST bad checksum] TX:",
        raw_packet,
        length
    );
}

/*
 * Отправляет только начало пакета,
 * ждёт срабатывания тайм-аута,
 * затем отправляет полноценную команду Right.
 */
static void host_test_truncated_packet(void)
{
    static const uint8_t incomplete_packet[] =
    {
        0xFE,
        0xEF,
        0x22,
        0x00,
        0x04,
        0x40,
        0x00
    };

    send_raw_bytes(
        HOST_UART,
        "[TEST truncated] TX:",
        incomplete_packet,
        sizeof(incomplete_packet)
    );

    /*
     * uart_read_bytes ожидает 100 мс.
     * Здесь намеренно ждём дольше.
     */
    vTaskDelay(pdMS_TO_TICKS(250));

    /*
     * После сброса парсер должен принять новый пакет.
     */
    host_send_key(
        3,
        0
    );
}

/*
 * Отправка мусорных байтов,
 * после которых идёт корректная команда Down.
 */
static void host_test_garbage(void)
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

    send_raw_bytes(
        HOST_UART,
        "[TEST garbage] TX:",
        garbage,
        sizeof(garbage)
    );

    vTaskDelay(pdMS_TO_TICKS(50));

    /*
     * После мусора парсер должен найти новый FE EF
     * и принять нормальный пакет Down.
     */
    host_send_key(1, 0);
}


/*
 * Пакет имеет правильную структуру,
 * но содержит несуществующий key_num.
 */
static void host_test_invalid_key(void)
{
    host_send_key(
        99,
        0
    );
}


/*
 * Пакет имеет правильную структуру,
 * но значения радиопараметров недопустимы.
 */
static void host_test_invalid_frequency(void)
{
    host_send_frequency_set(
        3,  /* допустимы только 0, 1, 2 */
        17, /* допустимы только 0...16 */
        2   /* допустимы только 0 или 1 */
    );
}

/*
 * Преобразование строки в нижний регистр.
 */
static void string_to_lower(char *text)
{
    if (text == NULL)
    {
        return;
    }

    for (size_t index = 0; text[index] != '\0'; index++)
    {
        text[index] = (char)tolower(
            (unsigned char)text[index]
        );
    }
}


/*
 * Преобразование названия клавиши
 * в key_num и press_type.
 */
static bool parse_key_name(
    const char *name,
    uint8_t *key_num,
    uint8_t *press_type
)
{
    if (
        name == NULL ||
        key_num == NULL ||
        press_type == NULL
    )
    {
        return false;
    }

    *press_type = 0;

    if (strcmp(name, "up") == 0)
    {
        *key_num = 0;
    }
    else if (strcmp(name, "down") == 0)
    {
        *key_num = 1;
    }
    else if (strcmp(name, "left") == 0)
    {
        *key_num = 2;
    }
    else if (strcmp(name, "right") == 0)
    {
        *key_num = 3;
    }
    else if (strcmp(name, "confirm") == 0)
    {
        *key_num = 4;
    }
    else if (strcmp(name, "pairing") == 0)
    {
        *key_num = 5;
    }
    else if (strcmp(name, "upgrade") == 0)
    {
        *key_num = 5;
        *press_type = 1;
    }
    else if (strcmp(name, "recording") == 0)
    {
        *key_num = 6;
    }
    else if (strcmp(name, "back") == 0)
    {
        *key_num = 7;
    }
    else if (
        strcmp(name, "force720p60") == 0 ||
        strcmp(name, "force_720p60") == 0
    )
    {
        *key_num = 7;
        *press_type = 1;
    }
    else if (
        strcmp(name, "debug3") == 0 ||
        strcmp(name, "debug3_mode") == 0
    )
    {
        *key_num = 9;
    }
    else
    {
        return false;
    }

    return true;
}


/*
 * Преобразование A/B/C в 0/1/2.
 */
static bool parse_band(
    const char *text,
    uint8_t *band
)
{
    if (text == NULL || band == NULL)
    {
        return false;
    }

    if (strcmp(text, "a") == 0)
    {
        *band = 0;
    }
    else if (strcmp(text, "b") == 0)
    {
        *band = 1;
    }
    else if (strcmp(text, "c") == 0)
    {
        *band = 2;
    }
    else
    {
        return false;
    }

    return true;
}


/*
 * Вывод доступных команд.
 */
static void print_console_help(void)
{
    printf("\nAvailable commands:\n");

    printf(
        "  key up\n"
        "  key down\n"
        "  key left\n"
        "  key right\n"
        "  key confirm\n"
        "  key pairing\n"
        "  key upgrade\n"
        "  key recording\n"
        "  key back\n"
        "  key force720p60\n"
        "  key debug3\n"
    );

    printf(
        "  freq set A 3 hop\n"
        "  freq set C 16 fixed\n"
        "  freq get\n"
        "  status\n"
        "  help\n\n"
    );

        printf(
        "  test checksum\n"
        "  test garbage\n"
        "  test invalid_key\n"
        "  test invalid_freq\n"
    );

    printf(
    "  test truncated\n"
    );
}


/*
 * Задача текстовой USB-UART консоли.
 *
 * UART0 используется монитором ESP-IDF.
 * UART1 и UART2 остаются заняты обменом Host <-> SoC.
 */
static void console_task(void *parameter)
{
    (void)parameter;

    char line[128];
    size_t line_length = 0;

    print_console_help();

    while (1)
    {
        /*
         * USB-UART может отдавать по одному символу.
         * Поэтому собираем строку вручную до Enter.
         */
        const int received_char = getchar();

        if (received_char == EOF)
        {
            clearerr(stdin);

            vTaskDelay(pdMS_TO_TICKS(20));

            continue;
        }

        /*
         * Enter может приходить как \r, \n
         * или последовательность \r\n.
         */
        if (
            received_char == '\r' ||
            received_char == '\n'
        )
        {
            printf("\r\n");
            fflush(stdout);
            /*
             * Игнорируем пустое нажатие Enter.
             */
            if (line_length == 0)
            {
                continue;
            }

            line[line_length] = '\0';
            line_length = 0;

            string_to_lower(line);

            /*
             * help
             */
            if (strcmp(line, "help") == 0)
            {
                print_console_help();

                continue;
            }

            /*
             * status
             */
            if (strcmp(line, "status") == 0)
            {
                host_send_status_request();

                continue;
            }

            /*
             * freq get
             */
            if (strcmp(line, "freq get") == 0)
            {
                host_send_frequency_get();

                continue;
            }

            if (strcmp(line, "test checksum") == 0)
        {
            host_test_bad_checksum();

            continue;
        }

        if (strcmp(line, "test garbage") == 0)
        {
            host_test_garbage();

            continue;
        }

        if (strcmp(line, "test invalid_key") == 0)
        {
            host_test_invalid_key();

            continue;
        }

        if (strcmp(line, "test invalid_freq") == 0)
        {
            host_test_invalid_frequency();

            continue;
        }

            /*
             * key <name>
             */
            char key_name[32];

            if (
                sscanf(
                    line,
                    "key %31s",
                    key_name
                ) == 1
            )
            {
                uint8_t key_num = 0;
                uint8_t press_type = 0;

                if (
                    parse_key_name(
                        key_name,
                        &key_num,
                        &press_type
                    )
                )
                {
                    host_send_key(
                        key_num,
                        press_type
                    );
                }
                else
                {
                    printf(
                        "Unknown key: %s\n",
                        key_name
                    );
                }

                continue;
            }

            /*
             * freq set A 3 hop
             */
            char band_text[8];
            char mode_text[16];
            int channel = 0;

            if (
                sscanf(
                    line,
                    "freq set %7s %d %15s",
                    band_text,
                    &channel,
                    mode_text
                ) == 3
            )
            {
                uint8_t band = 0;
                uint8_t hop = 0;

                if (!parse_band(band_text, &band))
                {
                    printf(
                        "Invalid band. Use A, B or C.\n"
                    );

                    continue;
                }

                if (channel < 0 || channel > 16)
                {
                    printf(
                        "Invalid channel. "
                        "Use a value from 0 to 16.\n"
                    );

                    continue;
                }

                if (strcmp(mode_text, "hop") == 0)
                {
                    hop = 1;
                }
                else if (
                    strcmp(mode_text, "fixed") == 0
                )
                {
                    hop = 0;
                }
                else
                {
                    printf(
                        "Invalid mode. "
                        "Use hop or fixed.\n"
                    );

                    continue;
                }

                host_send_frequency_set(
                    band,
                    (uint8_t)channel,
                    hop
                );

                continue;
            }

        if (strcmp(line, "test truncated") == 0)
            {
                host_test_truncated_packet();

                continue;
            }

            printf(
                "Unknown command: %s\n"
                "Enter help to see available commands.\n",
                line
            );

            continue;
        }

        /*
         * Backspace.
         */
        if (
            received_char == '\b' ||
            received_char == 127
        )
        {
            if (line_length > 0)
            {
                line_length--;
                printf("\b \b");
                fflush(stdout);
            }

            continue;
        }

        /*
         * Сохраняем печатный ASCII-символ.
         * Команды вводятся только в английской раскладке.
         */
        if (
            received_char >= 32 &&
            received_char <= 126
        )
        {
            if (line_length < sizeof(line) - 1)
            {
                line[line_length++] =
                    (char)received_char;
                    putchar(received_char);
                    fflush(stdout);
            }
            else
            {
                printf(
                    "Command is too long. "
                    "Input buffer cleared.\n"
                );

                line_length = 0;
            }
        }
    }
}

void app_main(void)
{
    ESP_LOGI(
        TAG,
        "Starting bidirectional Host <-> SoC demonstration"
    );

    configure_uart(
        HOST_UART,
        HOST_TX_PIN,
        HOST_RX_PIN
    );

    configure_uart(
        SOC_UART,
        SOC_TX_PIN,
        SOC_RX_PIN
    );

    xTaskCreate(
        soc_receive_task,
        "soc_receive_task",
        4096,
        NULL,
        5,
        NULL
    );

    xTaskCreate(
        host_receive_task,
        "host_receive_task",
        4096,
        NULL,
        5,
        NULL
    );

    vTaskDelay(pdMS_TO_TICKS(1000));

    xTaskCreate(
        console_task,
        "console_task",
        4096,
        NULL,
        4,
        NULL
    );

ESP_LOGI(
    TAG,
    "Console is ready. Enter help."
);
}