#include "wokwi-api.h"

#include <stdio.h>

typedef struct {
    pin_t output_pin;
} channel_t;

static channel_t pi_to_psoc;
static channel_t psoc_to_pi;

static void forward_level(void *user_data, pin_t pin, uint32_t value)
{
    const channel_t *channel = (const channel_t *)user_data;

    (void)pin;
    pin_write(channel->output_pin, value);
}

void chip_init(void)
{
    pin_t pi_tx_pin = pin_init("PI_TX", INPUT);
    pin_t psoc_tx_pin = pin_init("PSOC_TX", INPUT);
    pin_t lv_pin = pin_init("LV", INPUT);
    pin_t hv_pin = pin_init("HV", INPUT);
    pin_t ground_pin = pin_init("GND", INPUT);
    const pin_watch_config_t pi_to_psoc_watch = {
        .user_data = &pi_to_psoc,
        .edge = BOTH,
        .pin_change = forward_level
    };
    const pin_watch_config_t psoc_to_pi_watch = {
        .user_data = &psoc_to_pi,
        .edge = BOTH,
        .pin_change = forward_level
    };

    pi_to_psoc.output_pin = pin_init("PSOC_RX", OUTPUT_LOW);
    psoc_to_pi.output_pin = pin_init("PI_RX", OUTPUT_LOW);
    (void)lv_pin;
    (void)hv_pin;
    (void)ground_pin;

    if (!pin_watch(pi_tx_pin, &pi_to_psoc_watch)) {
        printf("UART level shifter: unable to monitor Pi TX\n");
    }
    if (!pin_watch(psoc_tx_pin, &psoc_to_pi_watch)) {
        printf("UART level shifter: unable to monitor PSoC TX\n");
    }
}
