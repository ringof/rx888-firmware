#include "Application.h"
#include "radio.h"

/* Safe default RadioOps: no pin is ever configured or driven, the
 * attenuator is rejected, and the GPIO snapshot reads as all-clear.
 * glRadioOps points here from load time until RunApplication.c selects
 * a board, and this is the ops set the planned safe diagnostic mode
 * keeps for the whole session on an unrecognized ID-strap code
 * (PLAN_TAPRX888.md decision 1): USB enumerates, nothing is driven. */

static void noradio_GpioInitialize(void)
{
}

static void noradio_GpioSet(uint32_t mdata)
{
    (void)mdata;
}

static uint32_t noradio_ReadGpioState(void)
{
    return 0;
}

static void noradio_SetGain(uint8_t value)
{
    (void)value;
}

static CyBool_t noradio_SetAttenuator(uint8_t value)
{
    (void)value;
    return CyFalse;
}

static void noradio_AdcStandby(CyBool_t standby)
{
    (void)standby;
}

const struct RadioOps noradio_ops = {
    .GpioInitialize = noradio_GpioInitialize,
    .GpioSet        = noradio_GpioSet,
    .ReadGpioState  = noradio_ReadGpioState,
    .SetGain        = noradio_SetGain,
    .SetAttenuator  = noradio_SetAttenuator,
    .AdcStandby     = noradio_AdcStandby,
};
