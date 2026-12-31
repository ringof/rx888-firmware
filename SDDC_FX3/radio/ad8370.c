#include "Application.h"
#include "ad8370.h"

/*
 * Bit-bang SPI shift-out: clock `bits` MSB-first from `value` on
 * GPIO_SHIFT_DATA / GPIO_SHIFT_CLK, then pulse `latch_pin` high.
 */
void GpioShiftOut(uint8_t latch_pin, uint8_t value, uint8_t bits)
{
	uint8_t mask = 1 << (bits - 1);
	uint8_t i, b;

	CyU3PGpioSetValue (latch_pin, 0);
	CyU3PGpioSetValue (GPIO_SHIFT_CLK, 0);
	for (i = bits; i > 0; i--)
	{
		b = (value & mask) != 0;
		CyU3PGpioSetValue (GPIO_SHIFT_DATA, b);
		CyU3PGpioSetValue (GPIO_SHIFT_CLK, 1);
		value = value << 1;
		CyU3PGpioSetValue (GPIO_SHIFT_CLK, 0);
	}
	CyU3PGpioSetValue (latch_pin, 1);
}

/* AD8370 — 128 step, 0.5 dB */
void ad8370_SetGain(uint8_t value)
{
	GpioShiftOut(GPIO_VGA_LE, value, 8);
	CyU3PGpioSetValue (GPIO_SHIFT_DATA, 0);
}
