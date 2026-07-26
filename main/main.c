#include <stdio.h>
#include <stdint.h>
#include <string.h>

#include "driver/uart.h"

#include "esp_err.h"
#include "esp_log.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "protocol.h"

/*
 * UART0 занят выводом логов и USB-подключением к компьютеру.
 *
 * UART1 изображает Host.
 * UART2 изображает SoC.
 */
#define HOST_UART UART_NUM_1
#define SOC_UART  UART_NUM_2

/*
 * Контакты остаются такими же, как в Arduino IDE.
 */
#define HOST_RX_PIN 16
#define HOST_TX_PIN 17

#define SOC_RX_PIN 25
#define SOC_TX_PIN 26

#define UART_BAUD_RATE 115200
#define UART_BUFFER_SIZE 1024

static const char *TAG = "UART_PROTOCOL";

/*
 * Настройка одного аппаратного UART.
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
 * Вывод бинарного пакета в шестнадцатеричном виде.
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
 * Возвращает название клавиши.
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
 * Обработка полностью принятого пакета на стороне SoC.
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
     * Команда клавиш:
     *
     * Command = 0x22
     * Data Length = 4
     * cmd_type = 0x40
     */
    if (
        packet->command == 0x22 &&
        packet->data_length == 4 &&
        packet->data[0] == 0x40
    )
    {
        const uint8_t key_num = packet->data[1];
        const uint8_t press_type = packet->data[2];

        ESP_LOGI(
            TAG,
            "[SOC] Key number: %u",
            key_num
        );

        ESP_LOGI(
            TAG,
            "[SOC] Press type: %u",
            press_type
        );

        ESP_LOGI(
            TAG,
            "[SOC] Key command: %s",
            get_key_name(key_num, press_type)
        );

        return;
    }

    ESP_LOGW(
        TAG,
        "[SOC] Unknown packet"
    );
}

/*
 * Задача приёма данных частью SoC.
 */
static void soc_receive_task(void *parameter)
{
    (void)parameter;

    protocol_parser_t parser;
    protocol_packet_t received_packet;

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
            continue;
        }

        for (int index = 0;
             index < received_length;
             index++)
        {
            const protocol_feed_result_t result =
                protocol_parser_feed(
                    &parser,
                    receive_buffer[index],
                    &received_packet
                );

            if (result == PROTOCOL_FEED_PACKET_READY)
            {
                process_soc_packet(&received_packet);
            }
            else if (result == PROTOCOL_FEED_ERROR)
            {
                ESP_LOGW(
                    TAG,
                    "[SOC] Packet rejected. "
                    "Checksum errors=%lu, "
                    "length errors=%lu, "
                    "tail errors=%lu",
                    (unsigned long)parser.checksum_errors,
                    (unsigned long)parser.length_errors,
                    (unsigned long)parser.tail_errors
                );
            }
        }
    }
}

/*
 * Host формирует и отправляет команду клавиши Up.
 */
static void host_send_key_up(void)
{
    protocol_packet_t packet =
    {
        .command = 0x22,
        .data_length = 4,
        .data =
        {
            0x40, /* cmd_type */
            0x00, /* key_num = Up */
            0x00, /* press_type */
            0x00  /* reserved */
        }
    };

    uint8_t serialized_packet[
        PROTOCOL_MAX_DATA_SIZE +
        PROTOCOL_OVERHEAD_SIZE
    ];

    const size_t packet_size =
        protocol_serialize(
            &packet,
            serialized_packet,
            sizeof(serialized_packet)
        );

    if (packet_size == 0)
    {
        ESP_LOGE(
            TAG,
            "[HOST] Failed to serialize packet"
        );

        return;
    }

    print_hex_packet(
        "[HOST] TX:",
        serialized_packet,
        packet_size
    );

    const int written =
        uart_write_bytes(
            HOST_UART,
            serialized_packet,
            packet_size
        );

    if (written != (int)packet_size)
    {
        ESP_LOGE(
            TAG,
            "[HOST] Only %d of %u bytes sent",
            written,
            (unsigned int)packet_size
        );
    }
}

void app_main(void)
{
    ESP_LOGI(
        TAG,
        "Starting Host <-> SoC demonstration"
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

    /*
     * Отдельная FreeRTOS-задача постоянно обслуживает SoC UART.
     */
    xTaskCreate(
        soc_receive_task,
        "soc_receive_task",
        4096,
        NULL,
        5,
        NULL
    );

    /*
     * Даём задаче приёма время запуститься.
     */
    vTaskDelay(pdMS_TO_TICKS(1000));

    while (1)
    {
        host_send_key_up();

        vTaskDelay(pdMS_TO_TICKS(3000));
    }
}