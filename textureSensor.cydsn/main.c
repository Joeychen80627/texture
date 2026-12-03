#include "project.h"
#include <stdio.h>
#include <stdint.h>

/* =========================================================
 * Configuration
 * ========================================================= */

#define MLX90614_ADDRESS       (0x5Au)
#define MLX90614_OBJECT_TEMP   (0x07u)

#define ULTRASONIC_TIMEOUT_US  (30000u)
#define SAMPLE_INTERVAL_MS     (250u)
#define LED_SETTLE_TIME_MS     (5000u)
#define LED_SHUTDOWN_DELAY_MS  (2000u)
#define COMMAND_POLL_MS        (10u)

#define COMMAND_START          ((uint8)'S')
#define COMMAND_STOP           ((uint8)'X')
#define COMMAND_STATUS         ((uint8)'?')

/* =========================================================
 * Function declarations
 * ========================================================= */

static uint16 ReadLightSensor1(void);
static uint16 ReadLightSensor2(void);

static int32 ReadUltrasonicDistanceMM(void);

static uint8 ReadMLX90614ObjectTemp(int32 *temperature_centi_c);

static void UpdateLCD(
    int32 distance_mm,
    uint16 light1,
    uint16 light2
);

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

/* =========================================================
 * Ultrasonic distance measurement
 *
 * Distance (mm) = echo pulse width (us) * 10 / 58
 *
 * This is a software-polling measurement. Its timing is
 * approximate because the CPU also executes GPIO reads
 * and loop instructions.
 * ========================================================= */

static int32 ReadUltrasonicDistanceMM(void)
{
    uint32 timeout;
    uint32 pulse_width_us;

    /* Ensure trigger is low */
    Trig_Write(0u);
    CyDelayUs(2u);

    /* Generate a 10 us trigger pulse */
    Trig_Write(1u);
    CyDelayUs(10u);
    Trig_Write(0u);

    /* Wait for Echo to become HIGH */
    timeout = 0u;

    while (Echo_Read() == 0u)
    {
        CyDelayUs(1u);
        timeout++;

        if (timeout >= ULTRASONIC_TIMEOUT_US)
        {
            return -1;
        }
    }

    /* Measure Echo HIGH pulse */
    pulse_width_us = 0u;

    while (Echo_Read() != 0u)
    {
        CyDelayUs(1u);
        pulse_width_us++;

        if (pulse_width_us >= ULTRASONIC_TIMEOUT_US)
        {
            return -1;
        }
    }

    /* Convert pulse width to millimeters */
    return (int32)((pulse_width_us * 10u) / 58u);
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
 * PEC is read but not validated in this version.
 * ========================================================= */

static uint8 ReadMLX90614ObjectTemp(int32 *temperature_centi_c)
{
    uint32 status;
    uint8 low_byte;
    uint8 high_byte;
    uint8 pec_byte;
    uint16 raw_temperature;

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

    /* Convert to centi-degrees Celsius */
    *temperature_centi_c =
        ((int32)raw_temperature * 2) - 27315;

    return 1u;
}

/* =========================================================
 * LCD display
 *
 * Line 1: Distance
 * Line 2: Light sensor values
 * ========================================================= */

static void UpdateLCD(
    int32 distance_mm,
    uint16 light1,
    uint16 light2
)
{
    char line1[17];
    char line2[17];

    if (distance_mm < 0)
    {
        sprintf(line1, "Dist: no echo");
    }
    else
    {
        sprintf(
            line1,
            "Dist:%3ld.%1ld cm",
            (long)(distance_mm / 10),
            (long)(distance_mm % 10)
        );
    }

    sprintf(
        line2,
        "L1:%4u L2:%4u",
        (unsigned int)light1,
        (unsigned int)light2
    );

    LCD_Char_Position(0u, 0u);
    LCD_Char_PrintString("                ");

    LCD_Char_Position(0u, 0u);
    LCD_Char_PrintString(line1);

    LCD_Char_Position(1u, 0u);
    LCD_Char_PrintString("                ");

    LCD_Char_Position(1u, 0u);
    LCD_Char_PrintString(line2);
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
    int32 distance_mm;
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

    LCD_Char_Start();

    /* Initial GPIO state */
    Trig_Write(0u);
    RGB_SIG_Write(0u);

    /* Initial LCD message */
    LCD_Char_ClearDisplay();

    LCD_Char_Position(0u, 0u);
    LCD_Char_PrintString("Texture Study");

    LCD_Char_Position(1u, 0u);
    LCD_Char_PrintString("Waiting for Pi");

    light1 = 0u;
    light2 = 0u;

    SendStatus("READY");

    for (;;)
    {
        command = ReadCommand();

        if (command == 0u)
        {
            distance_mm = ReadUltrasonicDistanceMM();
            UpdateLCD(distance_mm, light1, light2);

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
            SendStatus("CAPTURE_START");

            while (capture_active != 0u)
            {
                /* Read the sensors only while a capture is active. */
                light1 = ReadLightSensor1();
                light2 = ReadLightSensor2();
                distance_mm = ReadUltrasonicDistanceMM();

                temperature_valid =
                    ReadMLX90614ObjectTemp(&temperature_centi_c);

                if (temperature_valid == 0u)
                {
                    temperature_centi_c = -99999;
                }

                UpdateLCD(distance_mm, light1, light2);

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