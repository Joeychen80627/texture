#include "project.h"
#include <stdio.h>
#include <stdint.h>

/* =========================================================
 * Configuration
 * ========================================================= */

#define MLX90614_ADDRESS       (0x5Au)
#define MLX90614_OBJECT_TEMP   (0x07u)

#define SAMPLE_INTERVAL_MS     (250u)
#define LED_SETTLE_TIME_MS     (5000u)
#define LED_SHUTDOWN_DELAY_MS  (2000u)
#define COMMAND_POLL_MS        (10u)
#define STATUS_LED_MASK        (0x02u) /* CY8CKIT-059 User LED on P2[1] */
#define STATUS_LED_HALF_PERIOD_MS (500u)

#define COMMAND_START          ((uint8)'S')
#define COMMAND_STOP           ((uint8)'X')
#define COMMAND_STATUS         ((uint8)'?')

/* =========================================================
 * Function declarations
 * ========================================================= */

static uint16 ReadLightSensor1(void);
static uint16 ReadLightSensor2(void);

static uint8 CalculateSMBusPEC(const uint8 *data, uint8 length);
static uint8 ReadMLX90614ObjectTemp(int32 *temperature_centi_c);

static void SendDataToRaspberryPi(
    uint32 sequence,
    uint16 light1,
    uint16 light2,
    int32 temperature_centi_c,
    uint8 temperature_valid
);

static void SendStatus(const char *status);
static uint8 ReadCommand(void);
static uint8 WaitForStop(uint32 duration_ms);
static uint8 WaitForIdleStart(void);
static void WaitForShutdownDelay(void);
static void FinishCapture(void);
static void ConfigureStatusLED(void);
static void SetStatusLED(uint8 on);
static void UpdateStatusLED(void);

static uint8 status_led_blinking = 0u;
static uint8 status_led_state = 0u;
static uint32 status_led_elapsed_ms = 0u;

static void ConfigureStatusLED(void)
{
    /* Strong-drive GPIO output; the CY8CKIT-059 LED already has a resistor. */
    CY_SET_REG8(CYREG_PRT2_DR,
        (uint8)(CY_GET_REG8(CYREG_PRT2_DR) & (uint8)~STATUS_LED_MASK));
    CY_SET_REG8(CYREG_PRT2_DM0,
        (uint8)(CY_GET_REG8(CYREG_PRT2_DM0) & (uint8)~STATUS_LED_MASK));
    CY_SET_REG8(CYREG_PRT2_DM1,
        (uint8)(CY_GET_REG8(CYREG_PRT2_DM1) | STATUS_LED_MASK));
    CY_SET_REG8(CYREG_PRT2_DM2,
        (uint8)(CY_GET_REG8(CYREG_PRT2_DM2) | STATUS_LED_MASK));
}

static void SetStatusLED(uint8 on)
{
    uint8 port_value;

    port_value = CY_GET_REG8(CYREG_PRT2_DR);
    if (on != 0u)
    {
        port_value |= STATUS_LED_MASK;
        status_led_state = 1u;
    }
    else
    {
        port_value &= (uint8)~STATUS_LED_MASK;
        status_led_state = 0u;
    }
    CY_SET_REG8(CYREG_PRT2_DR, port_value);
}

static void UpdateStatusLED(void)
{
    if (status_led_blinking == 0u)
    {
        return;
    }

    status_led_elapsed_ms += COMMAND_POLL_MS;
    if (status_led_elapsed_ms >= STATUS_LED_HALF_PERIOD_MS)
    {
        status_led_elapsed_ms -= STATUS_LED_HALF_PERIOD_MS;
        SetStatusLED((uint8)(status_led_state == 0u));
    }
}

/* =========================================================
 * ADC functions
 * ========================================================= */

static uint16 ReadLightSensor1(void)
{
    int16 result;

    while (ADC_SAR_1_IsEndConversion(
        ADC_SAR_1_RETURN_STATUS) == 0u)
    {
        /* Wait for conversion */
    }

    result = ADC_SAR_1_GetResult16();

    return (uint16)result;
}


static uint16 ReadLightSensor2(void)
{
    int16 result;

    while (ADC_SAR_2_IsEndConversion(
        ADC_SAR_2_RETURN_STATUS) == 0u)
    {
        /* Wait for conversion */
    }

    result = ADC_SAR_2_GetResult16();

    return (uint16)result;
}


static uint8 CalculateSMBusPEC(const uint8 *data, uint8 length)
{
    uint8 crc;
    uint8 byte_index;
    uint8 bit_index;

    crc = 0u;

    for (byte_index = 0u; byte_index < length; byte_index++)
    {
        crc ^= data[byte_index];

        for (bit_index = 0u; bit_index < 8u; bit_index++)
        {
            if ((crc & 0x80u) != 0u)
            {
                crc = (uint8)((crc << 1) ^ 0x07u);
            }
            else
            {
                crc <<= 1;
            }
        }
    }

    return crc;
}

/* =========================================================
 * MLX90614 object temperature
 *
 * SMBus Read Word:
 * 1. Send device address + Write
 * 2. Send register address
 * 3. Repeated Start + Read
 * 4. Read Low byte, High byte, PEC
 *
 * Temperature (C) = raw * 0.02 - 273.15
 *
 * temperature_centi_c stores temperature * 100.
 * PEC is checked so corrupted I2C transfers are marked invalid.
 * ========================================================= */

static uint8 ReadMLX90614ObjectTemp(int32 *temperature_centi_c)
{
    uint32 status;
    uint8 low_byte;
    uint8 high_byte;
    uint8 pec_byte;
    uint16 raw_temperature;
    uint8 pec_data[5];

    /* Start I2C write */
    status = I2C_1_MasterSendStart(
        MLX90614_ADDRESS,
        I2C_1_WRITE_XFER_MODE
    );

    if (status != I2C_1_MSTR_NO_ERROR)
    {
        I2C_1_MasterSendStop();
        return 0u;
    }

    /* Select object temperature register */
    status = I2C_1_MasterWriteByte(MLX90614_OBJECT_TEMP);

    if (status != I2C_1_MSTR_NO_ERROR)
    {
        I2C_1_MasterSendStop();
        return 0u;
    }

    /* Repeated Start: switch to read */
    status = I2C_1_MasterSendRestart(
        MLX90614_ADDRESS,
        I2C_1_READ_XFER_MODE
    );

    if (status != I2C_1_MSTR_NO_ERROR)
    {
        I2C_1_MasterSendStop();
        return 0u;
    }

    /* Read temperature word */
    low_byte = I2C_1_MasterReadByte(I2C_1_ACK_DATA);
    high_byte = I2C_1_MasterReadByte(I2C_1_ACK_DATA);

    /* Read PEC byte and finish transfer */
    pec_byte = I2C_1_MasterReadByte(I2C_1_NAK_DATA);

    (void)pec_byte;

    I2C_1_MasterSendStop();

    raw_temperature =
        ((uint16)high_byte << 8) | low_byte;

    /* SMBus PEC covers address-write, command, address-read, and data. */
    pec_data[0] = (uint8)(MLX90614_ADDRESS << 1);
    pec_data[1] = MLX90614_OBJECT_TEMP;
    pec_data[2] = (uint8)((MLX90614_ADDRESS << 1) | 1u);
    pec_data[3] = low_byte;
    pec_data[4] = high_byte;

    if (((raw_temperature & 0x8000u) != 0u) ||
        (CalculateSMBusPEC(pec_data, 5u) != pec_byte))
    {
        return 0u;
    }

    /* Convert to centi-degrees Celsius */
    *temperature_centi_c =
        ((int32)raw_temperature * 2) - 27315;

    return 1u;
}

/* =========================================================
 * UART data transmission
 *
 * Serial format:
 * DATA,sequence,light1,light2,temperature_centiC,temp_valid
 * ========================================================= */

static void SendDataToRaspberryPi(
    uint32 sequence,
    uint16 light1,
    uint16 light2,
    int32 temperature_centi_c,
    uint8 temperature_valid
)
{
    char tx_buffer[100];

    sprintf(
        tx_buffer,
        "DATA,%lu,%u,%u,%ld,%u\r\n",
        (unsigned long)sequence,
        (unsigned int)light1,
        (unsigned int)light2,
        (long)temperature_centi_c,
        (unsigned int)temperature_valid
    );

    UART_1_PutString(tx_buffer);
}

static void SendStatus(const char *status)
{
    UART_1_PutString(status);
    UART_1_PutString("\r\n");
}


static uint8 ReadCommand(void)
{
    if (UART_1_GetRxBufferSize() != 0u)
    {
        return (uint8)UART_1_GetChar();
    }

    return 0u;
}


static uint8 WaitForStop(uint32 duration_ms)
{
    uint32 elapsed_ms;
    uint8 command;

    elapsed_ms = 0u;

    while (elapsed_ms < duration_ms)
    {
        command = ReadCommand();

        if (command == COMMAND_STOP)
        {
            return 1u;
        }

        if ((command == COMMAND_START) ||
            (command == COMMAND_STATUS))
        {
            SendStatus("BUSY");
        }

        CyDelay(COMMAND_POLL_MS);
        UpdateStatusLED();
        elapsed_ms += COMMAND_POLL_MS;
    }

    return 0u;
}


static uint8 WaitForIdleStart(void)
{
    uint32 elapsed_ms;
    uint8 command;

    elapsed_ms = 0u;

    while (elapsed_ms < SAMPLE_INTERVAL_MS)
    {
        command = ReadCommand();

        if (command == COMMAND_START)
        {
            return 1u;
        }

        if (command == COMMAND_STATUS)
        {
            SendStatus("IDLE");
        }

        CyDelay(COMMAND_POLL_MS);
        elapsed_ms += COMMAND_POLL_MS;
    }

    return 0u;
}


static void WaitForShutdownDelay(void)
{
    uint32 elapsed_ms;
    uint8 command;

    elapsed_ms = 0u;

    while (elapsed_ms < LED_SHUTDOWN_DELAY_MS)
    {
        command = ReadCommand();

        if ((command == COMMAND_START) ||
            (command == COMMAND_STATUS))
        {
            SendStatus("BUSY");
        }

        CyDelay(COMMAND_POLL_MS);
        elapsed_ms += COMMAND_POLL_MS;
    }
}


static void FinishCapture(void)
{
    status_led_blinking = 0u;
    status_led_elapsed_ms = 0u;
    SetStatusLED(0u);
    SendStatus("CAPTURE_STOP");
    WaitForShutdownDelay();
    RGB_SIG_Write(0u);
    SendStatus("DONE");
}

/* =========================================================
 * Main
 * ========================================================= */

int main(void)
{
    uint32 sequence;
    uint16 light1;
    uint16 light2;
    int32 temperature_centi_c;
    uint8 temperature_valid;
    uint8 command;
    uint8 capture_active;

    CyGlobalIntEnable;

    /* Start peripherals */
    UART_1_Start();
    I2C_1_Start();

    ADC_SAR_1_Start();
    ADC_SAR_2_Start();

    ADC_SAR_1_StartConvert();
    ADC_SAR_2_StartConvert();

    ConfigureStatusLED();
    SetStatusLED(0u);

    /* Initial illumination state */
    RGB_SIG_Write(0u);

    light1 = 0u;
    light2 = 0u;

    SendStatus("READY");

    for (;;)
    {
        command = ReadCommand();

        if (command == 0u)
        {
            if (WaitForIdleStart() != 0u)
            {
                command = COMMAND_START;
            }
        }

        if (command == COMMAND_STATUS)
        {
            SendStatus("IDLE");
        }
        else if (command == COMMAND_START)
        {
            RGB_SIG_Write(1u);
            SendStatus("ARMING");

            if (WaitForStop(LED_SETTLE_TIME_MS) != 0u)
            {
                FinishCapture();
                continue;
            }

            sequence = 0u;
            capture_active = 1u;
            status_led_elapsed_ms = 0u;
            status_led_blinking = 1u;
            SetStatusLED(1u);
            SendStatus("CAPTURE_START");

            while (capture_active != 0u)
            {
                /* Read the sensors only while a capture is active. */
                light1 = ReadLightSensor1();
                light2 = ReadLightSensor2();

                temperature_valid =
                    ReadMLX90614ObjectTemp(&temperature_centi_c);

                if (temperature_valid == 0u)
                {
                    temperature_centi_c = -99999;
                }

                sequence++;
                SendDataToRaspberryPi(
                    sequence,
                    light1,
                    light2,
                    temperature_centi_c,
                    temperature_valid
                );

                if (WaitForStop(SAMPLE_INTERVAL_MS) != 0u)
                {
                    FinishCapture();
                    capture_active = 0u;
                }
            }
        }
        else if (command != 0u)
        {
            CyDelay(COMMAND_POLL_MS);
        }
    }
}
