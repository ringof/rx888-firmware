#pragma once

/* Board abstraction (PLAN_TAPRX888.md work item 1): one RadioOps
 * instance per supported board, selected once at boot in
 * RunApplication.c. glRadioOps is never NULL — it statically points at
 * noradio_ops (nothing driven, attenuator rejected) until a board is
 * selected, so no EP0 or teardown path can dereference NULL or drive a
 * pin that was never configured. */
struct RadioOps {
    /* Configure the board's GPIO directions and boot defaults. */
    void (*GpioInitialize)(void);
    /* Apply a GPIOFX3 control word (enum GPIOPin bit positions). */
    void (*GpioSet)(uint32_t mdata);
    /* Snapshot the current state of all user-visible steady-state
     * GPIOs, packed using the same bit positions as the GPIOFX3
     * control word (enum GPIOPin in protocol.h), inversions undone so
     * a host consumer can do `if (gpio_state & SHDWN)`. Exposed via
     * GETSTATS [26..29]. */
    uint32_t (*ReadGpioState)(void);
    /* AD8370 VGA — 128 step, 0.5 dB. */
    void (*SetGain)(uint8_t value);
    /* Step attenuator. Returns CyFalse if this board has no
     * attenuator — the SETARGFX3 handler then stalls EP0 so the host
     * sees the rejection. */
    CyBool_t (*SetAttenuator)(uint8_t value);
    /* standby=CyTrue parks the ADC in low-power standby via SHDN
     * (~330 mA + thermal saving, issue #131); CyFalse wakes it. */
    void (*AdcStandby)(CyBool_t standby);
};

extern const struct RadioOps *glRadioOps;

extern const struct RadioOps rx888r2_ops;
extern const struct RadioOps noradio_ops;
