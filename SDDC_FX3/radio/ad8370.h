#pragma once

/* Shift-register bit-bang shared across boards. RX888mk2 and TAPRX-888
 * wire the AD8370 VGA to the same FX3 pins (schematic trace in
 * TAPRX888_HW_REVIEW.md): DATA=GPIO26, CLK=GPIO27, LE=GPIO38. The
 * RX888mk2 PE4304 attenuator shares DATA/CLK with its own latch, so
 * the generic shift-out is exported for that board's attenuator path. */
#define GPIO_SHIFT_DATA 26
#define GPIO_SHIFT_CLK  27
#define GPIO_VGA_LE     38

void GpioShiftOut(uint8_t latch_pin, uint8_t value, uint8_t bits);
void ad8370_SetGain(uint8_t value);
