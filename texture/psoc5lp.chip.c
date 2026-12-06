#include "wokwi-api.h"

#include <stdio.h>
#include <string.h>

#define UART_BAUD_RATE 115200u
#define TICK_PERIOD_US 10000u
#define SAMPLE_PERIOD_TICKS 25u
#define LED_SETTLE_TICKS 500u
#define LED_SHUTDOWN_TICKS 200u
#define ADC_REFERENCE_VOLTS 1.024f
#define ADC_MAX_COUNTS 4095u

typedef enum {
    CAPTURE_IDLE,
    CAPTURE_ARMING,
    CAPTURE_ACTIVE,
    CAPTURE_STOPPING
} capture_state_t;

static pin_t photo1_pin;
static pin_t photo2_pin;
static pin_t light_pin;
static uart_dev_t psoc_uart;
static timer_t main_timer;
static uint32_t temperature_attr;

static capture_state_t capture_state = CAPTURE_IDLE;
static uint32_t sequence_number;
static uint32_t settle_ticks;
static uint32_t shutdown_ticks;
static uint32_t sample_ticks;

static void send_serial(const char *text)
{
    (void)uart_write(psoc_uart, (uint8_t *)text, (uint32_t)strlen(text));
}

static void send_status(const char *status)
{
    char line[40];

    (void)snprintf(line, sizeof(line), "%s\r\n", status);
    send_serial(line);
}

static uint16_t read_light(pin_t pin)
{
    float voltage = pin_adc_read(pin);
    float counts;

    if (voltage < 0.0f) {
        voltage = 0.0f;
    } else if (voltage > ADC_REFERENCE_VOLTS) {
        voltage = ADC_REFERENCE_VOLTS;
    }

    counts = voltage * (float)ADC_MAX_COUNTS / ADC_REFERENCE_VOLTS;
    return (uint16_t)(counts + 0.5f);
}

static void sample_sensors(void)
{
    char line[80];
    float temperature_c = attr_read_float(temperature_attr);
    int32_t temperature_centi_c = (int32_t)(temperature_c * 100.0f);

    sequence_number++;
    (void)snprintf(line, sizeof(line), "DATA,%lu,%u,%u,%ld,1\r\n",
                   (unsigned long)sequence_number,
                   (unsigned int)read_light(photo1_pin),
                   (unsigned int)read_light(photo2_pin),
                   (long)temperature_centi_c);
    send_serial(line);
}

static void start_capture(void)
{
    if (capture_state != CAPTURE_IDLE) {
        send_status("BUSY");
        return;
    }

    pin_write(light_pin, HIGH);
    capture_state = CAPTURE_ARMING;
    settle_ticks = 0u;
    send_status("ARMING");
}

static void stop_capture(void)
{
    if ((capture_state == CAPTURE_IDLE) ||
        (capture_state == CAPTURE_STOPPING)) {
        return;
    }

    send_status("CAPTURE_STOP");
    capture_state = CAPTURE_STOPPING;
    shutdown_ticks = 0u;
}

static void uart_rx_callback(void *user_data, uint8_t byte)
{
    (void)user_data;

    if (byte == (uint8_t)'?') {
        send_status(capture_state == CAPTURE_IDLE ? "IDLE" : "BUSY");
    } else if (byte == (uint8_t)'S') {
        start_capture();
    } else if (byte == (uint8_t)'X') {
        stop_capture();
    }
}

static void main_timer_callback(void *user_data)
{
    (void)user_data;

    if (capture_state == CAPTURE_ARMING) {
        settle_ticks++;
        if (settle_ticks >= LED_SETTLE_TICKS) {
            capture_state = CAPTURE_ACTIVE;
            sequence_number = 0u;
            sample_ticks = 0u;
            send_status("CAPTURE_START");
            sample_sensors();
        }
    } else if (capture_state == CAPTURE_ACTIVE) {
        sample_ticks++;
        if (sample_ticks >= SAMPLE_PERIOD_TICKS) {
            sample_ticks = 0u;
            sample_sensors();
        }
    } else if (capture_state == CAPTURE_STOPPING) {
        shutdown_ticks++;
        if (shutdown_ticks >= LED_SHUTDOWN_TICKS) {
            pin_write(light_pin, LOW);
            capture_state = CAPTURE_IDLE;
            send_status("DONE");
        }
    }
}

void chip_init(void)
{
    static const timer_config_t main_timer_config = {
        .user_data = NULL,
        .callback = main_timer_callback
    };
    const uart_config_t uart_config = {
        .user_data = NULL,
        .rx = pin_init("P12[6]", INPUT),
        .tx = pin_init("P12[7]", OUTPUT),
        .baud_rate = UART_BAUD_RATE,
        .rx_data = uart_rx_callback,
        .write_done = NULL
    };

    photo1_pin = pin_init("P3[7]", ANALOG);
    photo2_pin = pin_init("P0[7]", ANALOG);
    light_pin = pin_init("P2[5]", OUTPUT_LOW);
    psoc_uart = uart_init(&uart_config);
    temperature_attr = attr_init_float("objectTempC", 25.0f);
    main_timer = timer_init(&main_timer_config);

    send_status("READY");
    timer_start(main_timer, TICK_PERIOD_US, true);
}
