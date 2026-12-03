#include "wokwi-api.h"

#include <stdio.h>
#include <string.h>

#define UART_BAUD_RATE 115200u
#define TICK_PERIOD_US 10000u
#define SAMPLE_PERIOD_TICKS 25u
#define ULTRASONIC_PERIOD_TICKS 10u
#define LED_SETTLE_TICKS 500u
#define LED_SHUTDOWN_TICKS 200u
#define ADC_REFERENCE_VOLTS 1.024f
#define ADC_MAX_COUNTS 4095u
#define LCD_QUEUE_CAPACITY 128u

typedef enum {
    CAPTURE_IDLE,
    CAPTURE_ARMING,
    CAPTURE_ACTIVE,
    CAPTURE_STOPPING
} capture_state_t;

typedef enum {
    LCD_IDLE,
    LCD_ENABLE_HIGH,
    LCD_NEXT_NIBBLE,
    LCD_DELAY
} lcd_phase_t;

typedef struct {
    uint8_t value;
    uint8_t is_data;
    uint8_t is_raw_nibble;
    uint32_t delay_us;
} lcd_operation_t;

static pin_t photo1_pin;
static pin_t photo2_pin;
static pin_t trigger_pin;
static pin_t echo_pin;
static pin_t light_pin;
static pin_t lcd_data_pins[4];
static pin_t lcd_enable_pin;
static pin_t lcd_rs_pin;
static pin_t lcd_rw_pin;

static uart_dev_t psoc_uart;
static timer_t main_timer;
static timer_t trigger_timer;
static timer_t lcd_timer;
static uint32_t temperature_attr;

static capture_state_t capture_state = CAPTURE_IDLE;
static uint32_t sequence_number;
static uint32_t tick_count;
static uint32_t settle_ticks;
static uint32_t shutdown_ticks;
static uint32_t sample_ticks;
static uint32_t last_trigger_tick;

static uint16_t light1_value;
static uint16_t light2_value;
static int32_t distance_mm = -1;
static uint64_t echo_rising_ns;
static bool echo_active;
static bool echo_received;

static lcd_operation_t lcd_queue[LCD_QUEUE_CAPACITY];
static uint32_t lcd_queue_head;
static uint32_t lcd_queue_tail;
static uint32_t lcd_queue_count;
static lcd_operation_t lcd_active_operation;
static lcd_phase_t lcd_phase = LCD_IDLE;
static uint8_t lcd_half_byte;
static char lcd_lines[2][17];

static void lcd_timer_callback(void *user_data);
static void main_timer_callback(void *user_data);
static void trigger_timer_callback(void *user_data);

static void send_serial(const char *text)
{
    uint8_t *bytes = (uint8_t *)text;
    (void)uart_write(psoc_uart, bytes, (uint32_t)strlen(text));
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

static bool lcd_enqueue(uint8_t value, bool is_data, bool is_raw_nibble,
                        uint32_t delay_us)
{
    lcd_operation_t *operation;

    if (lcd_queue_count >= LCD_QUEUE_CAPACITY) {
        printf("PSoC simulation: LCD operation queue is full\n");
        return false;
    }

    operation = &lcd_queue[lcd_queue_tail];
    operation->value = value;
    operation->is_data = is_data ? 1u : 0u;
    operation->is_raw_nibble = is_raw_nibble ? 1u : 0u;
    operation->delay_us = delay_us;
    lcd_queue_tail = (lcd_queue_tail + 1u) % LCD_QUEUE_CAPACITY;
    lcd_queue_count++;
    return true;
}

static void lcd_write_nibble(uint8_t nibble)
{
    uint8_t index;

    for (index = 0u; index < 4u; index++) {
        pin_write(lcd_data_pins[index], (nibble >> index) & 1u);
    }

    pin_write(lcd_rs_pin, lcd_active_operation.is_data);
    pin_write(lcd_rw_pin, LOW);
    pin_write(lcd_enable_pin, HIGH);
    lcd_phase = LCD_ENABLE_HIGH;
    timer_start(lcd_timer, 1u, false);
}

static void lcd_start_next_operation(void)
{
    if (lcd_queue_count == 0u) {
        lcd_phase = LCD_IDLE;
        return;
    }

    lcd_active_operation = lcd_queue[lcd_queue_head];
    lcd_queue_head = (lcd_queue_head + 1u) % LCD_QUEUE_CAPACITY;
    lcd_queue_count--;
    lcd_half_byte = 0u;

    if (lcd_active_operation.is_raw_nibble != 0u) {
        lcd_write_nibble(lcd_active_operation.value & 0x0Fu);
    } else {
        lcd_write_nibble(lcd_active_operation.value >> 4);
    }
}

static void lcd_timer_callback(void *user_data)
{
    (void)user_data;

    if (lcd_phase == LCD_ENABLE_HIGH) {
        pin_write(lcd_enable_pin, LOW);

        if ((lcd_active_operation.is_raw_nibble == 0u) &&
            (lcd_half_byte == 0u)) {
            lcd_half_byte = 1u;
            lcd_phase = LCD_NEXT_NIBBLE;
            timer_start(lcd_timer, 1u, false);
        } else {
            lcd_phase = LCD_DELAY;
            timer_start(lcd_timer, lcd_active_operation.delay_us, false);
        }
    } else if (lcd_phase == LCD_NEXT_NIBBLE) {
        lcd_write_nibble(lcd_active_operation.value & 0x0Fu);
    } else if (lcd_phase == LCD_DELAY) {
        lcd_phase = LCD_IDLE;
        lcd_start_next_operation();
    }
}

static void lcd_set_line(uint8_t row, const char *text)
{
    char next_line[17];
    uint8_t index;

    if (row > 1u) {
        return;
    }

    (void)snprintf(next_line, sizeof(next_line), "%-16.16s", text);
    if (strcmp(lcd_lines[row], next_line) == 0) {
        return;
    }

    if (!lcd_enqueue((uint8_t)(row == 0u ? 0x80u : 0xC0u),
                     false, false, 50u)) {
        return;
    }

    for (index = 0u; index < 16u; index++) {
        if (!lcd_enqueue((uint8_t)next_line[index], true, false, 50u)) {
            return;
        }
    }

    (void)memcpy(lcd_lines[row], next_line, sizeof(next_line));
    if (lcd_phase == LCD_IDLE) {
        lcd_start_next_operation();
    }
}

static void lcd_initialize(void)
{
    static const uint8_t init_nibbles[] = { 0x03u, 0x03u, 0x03u, 0x02u };
    static const uint8_t init_commands[] = { 0x28u, 0x0Cu, 0x01u, 0x06u };
    uint8_t index;

    for (index = 0u; index < 4u; index++) {
        (void)lcd_enqueue(init_nibbles[index], false, true, 5000u);
    }

    for (index = 0u; index < 4u; index++) {
        uint32_t delay_us = (init_commands[index] == 0x01u) ? 2000u : 50u;
        (void)lcd_enqueue(init_commands[index], false, false, delay_us);
    }

    lcd_set_line(0u, "Texture Study");
    lcd_set_line(1u, "Waiting for Pi");
}

static void update_lcd(void)
{
    char line1[17];
    char line2[17];

    if (distance_mm < 0) {
        (void)snprintf(line1, sizeof(line1), "Dist: no echo");
    } else {
        (void)snprintf(line1, sizeof(line1), "Dist:%3ld.%1ld cm",
                       (long)(distance_mm / 10),
                       (long)(distance_mm % 10));
    }

    if (capture_state == CAPTURE_ARMING) {
        (void)snprintf(line2, sizeof(line2), "LED on: wait 5s");
    } else {
        (void)snprintf(line2, sizeof(line2), "L1:%4u L2:%4u",
                       (unsigned int)light1_value,
                       (unsigned int)light2_value);
    }

    lcd_set_line(0u, line1);
    lcd_set_line(1u, line2);
}

static void send_sensor_record(void)
{
    char line[80];
    float temperature_c = attr_read_float(temperature_attr);
    int32_t temperature_centi_c = (int32_t)(temperature_c * 100.0f);

    (void)snprintf(line, sizeof(line), "DATA,%lu,%u,%u,%ld,1\r\n",
                   (unsigned long)sequence_number,
                   (unsigned int)light1_value,
                   (unsigned int)light2_value,
                   (long)temperature_centi_c);
    send_serial(line);
}

static void sample_sensors(void)
{
    light1_value = read_light(photo1_pin);
    light2_value = read_light(photo2_pin);
    sequence_number++;
    update_lcd();
    send_sensor_record();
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

static void start_capture(void)
{
    if (capture_state != CAPTURE_IDLE) {
        send_status("BUSY");
        return;
    }

    pin_write(light_pin, HIGH);
    capture_state = CAPTURE_ARMING;
    settle_ticks = 0u;
    update_lcd();
    send_status("ARMING");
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

static void echo_pin_callback(void *user_data, pin_t pin, uint32_t value)
{
    uint64_t now_ns;
    uint64_t pulse_width_us;

    (void)user_data;
    (void)pin;
    now_ns = (uint64_t)get_sim_nanos_d();

    if (value != 0u) {
        echo_rising_ns = now_ns;
        echo_active = true;
        return;
    }

    if (echo_active && (now_ns >= echo_rising_ns)) {
        pulse_width_us = (now_ns - echo_rising_ns) / 1000u;
        distance_mm = (int32_t)((pulse_width_us * 10u) / 58u);
        echo_active = false;
        echo_received = true;
    }
}

static void trigger_timer_callback(void *user_data)
{
    (void)user_data;
    pin_write(trigger_pin, LOW);
}

static void main_timer_callback(void *user_data)
{
    uint64_t now_ns;

    (void)user_data;
    tick_count++;
    now_ns = (uint64_t)get_sim_nanos_d();

    if ((tick_count - last_trigger_tick) >= ULTRASONIC_PERIOD_TICKS) {
        last_trigger_tick = tick_count;
        echo_received = false;
        pin_write(trigger_pin, HIGH);
        timer_start(trigger_timer, 10u, false);
    }

    if (!echo_active && !echo_received &&
        ((now_ns / 1000u) - (uint64_t)(last_trigger_tick * TICK_PERIOD_US) >
         30000u)) {
        distance_mm = -1;
    }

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
            update_lcd();
            send_status("DONE");
        }
    }

    if ((tick_count % ULTRASONIC_PERIOD_TICKS) == 0u) {
        update_lcd();
    }
}

void chip_init(void)
{
    static const char *const lcd_data_names[] = {
        "P3[0]", "P3[1]", "P3[2]", "P3[3]"
    };
    static const timer_config_t main_timer_config = {
        .user_data = NULL,
        .callback = main_timer_callback
    };
    static const timer_config_t trigger_timer_config = {
        .user_data = NULL,
        .callback = trigger_timer_callback
    };
    static const timer_config_t lcd_timer_config = {
        .user_data = NULL,
        .callback = lcd_timer_callback
    };
    const uart_config_t uart_config = {
        .user_data = NULL,
        .rx = pin_init("P12[6]", INPUT),
        .tx = pin_init("P12[7]", OUTPUT),
        .baud_rate = UART_BAUD_RATE,
        .rx_data = uart_rx_callback,
        .write_done = NULL
    };
    const pin_watch_config_t echo_watch = {
        .user_data = NULL,
        .edge = BOTH,
        .pin_change = echo_pin_callback
    };
    uint8_t index;

    photo1_pin = pin_init("P3[7]", ANALOG);
    photo2_pin = pin_init("P0[7]", ANALOG);
    trigger_pin = pin_init("P2[3]", OUTPUT_LOW);
    echo_pin = pin_init("P2[4]", INPUT);
    light_pin = pin_init("P2[5]", OUTPUT_LOW);

    for (index = 0u; index < 4u; index++) {
        lcd_data_pins[index] = pin_init(lcd_data_names[index], OUTPUT_LOW);
    }

    lcd_enable_pin = pin_init("P3[4]", OUTPUT_LOW);
    lcd_rs_pin = pin_init("P3[5]", OUTPUT_LOW);
    lcd_rw_pin = pin_init("P3[6]", OUTPUT_LOW);

    psoc_uart = uart_init(&uart_config);
    if (!pin_watch(echo_pin, &echo_watch)) {
        printf("PSoC simulation: unable to monitor ultrasonic Echo\n");
    }

    temperature_attr = attr_init_float("objectTempC", 25.0f);
    main_timer = timer_init(&main_timer_config);
    trigger_timer = timer_init(&trigger_timer_config);
    lcd_timer = timer_init(&lcd_timer_config);

    lcd_initialize();
    send_status("READY");
    timer_start(main_timer, TICK_PERIOD_US, true);
}
