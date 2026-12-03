#include "wokwi-api.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#define UART_BAUD_RATE 115200u
#define LINE_CAPACITY 128u
#define BUTTON_DEBOUNCE_NS 200000000u

static uart_dev_t pi_uart;
static pin_t camera_pin;
static timer_t status_timer;
static char received_line[LINE_CAPACITY];
static uint32_t received_length;
static uint64_t last_start_ns;
static uint64_t last_stop_ns;
static bool has_started_before;
static bool has_stopped_before;

typedef struct {
    bool is_start_button;
} button_context_t;

static button_context_t start_button_context = { true };
static button_context_t stop_button_context = { false };

static void send_command(uint8_t command)
{
    (void)uart_write(pi_uart, &command, 1u);
}

static void handle_line(void)
{
    if (strcmp(received_line, "READY") == 0) {
        printf("Pi mock: PSoC ready\n");
    } else if (strcmp(received_line, "IDLE") == 0) {
        printf("Pi mock: PSoC idle\n");
    } else if (strcmp(received_line, "ARMING") == 0) {
        printf("Pi mock: illumination on; waiting 5 seconds\n");
    } else if (strcmp(received_line, "CAPTURE_START") == 0) {
        pin_write(camera_pin, HIGH);
        printf("Pi mock: camera recording started\n");
    } else if (strcmp(received_line, "CAPTURE_STOP") == 0) {
        pin_write(camera_pin, LOW);
        printf("Pi mock: camera stopped; illumination remains on for 2 seconds\n");
    } else if (strcmp(received_line, "DONE") == 0) {
        printf("Pi mock: capture complete; illumination off\n");
    } else if (strcmp(received_line, "BUSY") == 0) {
        printf("Pi mock: PSoC is busy\n");
    } else if (strncmp(received_line, "DATA,", 5u) == 0) {
        printf("Pi mock: %s\n", received_line);
    }

    received_length = 0u;
    received_line[0] = '\0';
}

static void uart_rx_callback(void *user_data, uint8_t byte)
{
    (void)user_data;

    if (byte == (uint8_t)'\r') {
        return;
    }

    if (byte == (uint8_t)'\n') {
        handle_line();
        return;
    }

    if (received_length >= (LINE_CAPACITY - 1u)) {
        received_length = 0u;
        received_line[0] = '\0';
        printf("Pi mock: discarded oversized UART line\n");
        return;
    }

    received_line[received_length] = (char)byte;
    received_length++;
    received_line[received_length] = '\0';
}

static void button_pin_callback(void *user_data, pin_t pin, uint32_t value)
{
    const button_context_t *context = (const button_context_t *)user_data;
    uint64_t now_ns = (uint64_t)get_sim_nanos_d();

    (void)pin;
    if (value != 0u) {
        return;
    }

    if (context->is_start_button) {
        if (!has_started_before ||
            (now_ns - last_start_ns) >= BUTTON_DEBOUNCE_NS) {
            last_start_ns = now_ns;
            has_started_before = true;
            send_command((uint8_t)'S');
            printf("Pi mock: sent START\n");
        }
    } else if (!has_stopped_before ||
               (now_ns - last_stop_ns) >= BUTTON_DEBOUNCE_NS) {
        last_stop_ns = now_ns;
        has_stopped_before = true;
        send_command((uint8_t)'X');
        printf("Pi mock: sent STOP\n");
    }
}

static void status_timer_callback(void *user_data)
{
    uint8_t command = (uint8_t)'?';

    (void)user_data;
    (void)uart_write(pi_uart, &command, 1u);
}

void chip_init(void)
{
    const uart_config_t uart_config = {
        .user_data = NULL,
        .rx = pin_init("RX", INPUT),
        .tx = pin_init("TX", OUTPUT),
        .baud_rate = UART_BAUD_RATE,
        .rx_data = uart_rx_callback,
        .write_done = NULL
    };
    const pin_watch_config_t start_watch = {
        .user_data = &start_button_context,
        .edge = FALLING,
        .pin_change = button_pin_callback
    };
    const pin_watch_config_t stop_watch = {
        .user_data = &stop_button_context,
        .edge = FALLING,
        .pin_change = button_pin_callback
    };
    const timer_config_t status_timer_config = {
        .user_data = NULL,
        .callback = status_timer_callback
    };
    pin_t start_pin = pin_init("START", INPUT_PULLUP);
    pin_t stop_pin = pin_init("STOP", INPUT_PULLUP);
    pin_t logic_3v3_pin = pin_init("3V3", OUTPUT_HIGH);
    pin_t supply_5v_pin = pin_init("5V", INPUT);
    pin_t ground_pin = pin_init("GND", INPUT);

    camera_pin = pin_init("CAMERA", OUTPUT_LOW);
    pin_write(logic_3v3_pin, HIGH);
    (void)supply_5v_pin;
    (void)ground_pin;
    pi_uart = uart_init(&uart_config);

    if (!pin_watch(start_pin, &start_watch)) {
        printf("Pi mock: unable to monitor START button\n");
    }
    if (!pin_watch(stop_pin, &stop_watch)) {
        printf("Pi mock: unable to monitor STOP button\n");
    }

    status_timer = timer_init(&status_timer_config);
    timer_start(status_timer, 100000u, false);
    printf("Pi mock initialized at %u baud\n", UART_BAUD_RATE);
}
