#ifndef TEXTURE_WOKWI_API_H
#define TEXTURE_WOKWI_API_H

#include <stdbool.h>
#include <stdint.h>

#if defined(__wasm__)
#define WOKWI_IMPORT(name) __attribute__((import_name(name)))
#define WOKWI_EXPORT(name) __attribute__((export_name(name)))

int __attribute__((export_name("__wokwi_api_version_1")))
    __attribute__((weak)) __wokwi_api_version_1(void)
{
    return 1;
}
#else
#define WOKWI_IMPORT(name)
#define WOKWI_EXPORT(name)
#endif

enum {
    LOW = 0,
    HIGH = 1,
    INPUT = 0,
    OUTPUT = 1,
    INPUT_PULLUP = 2,
    INPUT_PULLDOWN = 3,
    ANALOG = 4,
    OUTPUT_LOW = 16,
    OUTPUT_HIGH = 17,
    RISING = 1,
    FALLING = 2,
    BOTH = 3
};

typedef int32_t pin_t;
typedef uint32_t timer_t;
typedef uint32_t uart_dev_t;

typedef struct {
    void *user_data;
    uint32_t edge;
    void (*pin_change)(void *user_data, pin_t pin, uint32_t value);
} pin_watch_config_t;

typedef struct {
    void *user_data;
    void (*callback)(void *user_data);
    uint32_t reserved[8];
} timer_config_t;

typedef struct {
    void *user_data;
    pin_t rx;
    pin_t tx;
    uint32_t baud_rate;
    void (*rx_data)(void *user_data, uint8_t byte);
    void (*write_done)(void *user_data);
    uint32_t reserved[8];
} uart_config_t;

extern void chip_init(void) WOKWI_EXPORT("chipInit");

extern pin_t pin_init(const char *name, uint32_t mode)
    WOKWI_IMPORT("pinInit");
extern void pin_write(pin_t pin, uint32_t value) WOKWI_IMPORT("pinWrite");
extern uint32_t pin_read(pin_t pin) WOKWI_IMPORT("pinRead");
extern bool pin_watch(pin_t pin, const pin_watch_config_t *config)
    WOKWI_IMPORT("pinWatch");
extern float pin_adc_read(pin_t pin) WOKWI_IMPORT("pinADCRead");

extern uint32_t attr_init_float(const char *name, float default_value)
    WOKWI_IMPORT("attrInit");
extern float attr_read_float(uint32_t attr_id) WOKWI_IMPORT("attrReadFloat");

extern timer_t timer_init(const timer_config_t *config)
    WOKWI_IMPORT("timerInit");
extern void timer_start(timer_t timer, uint32_t micros, bool repeat)
    WOKWI_IMPORT("timerStart");
extern double get_sim_nanos_d(void) WOKWI_IMPORT("getSimNanos");

extern uart_dev_t uart_init(const uart_config_t *config)
    WOKWI_IMPORT("uartInit");
extern bool uart_write(uart_dev_t uart, uint8_t *buffer, uint32_t count)
    WOKWI_IMPORT("uartWrite");

#endif
