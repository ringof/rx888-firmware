# PLAN: TAPRX-888 board support (`feature/taprx888`)

**Status: DRAFT — awaiting approval. No implementation yet.**

Add support for the TAPR **TAPRX-888** (HF-only, 6-layer RX888 derivative:
LTC2208 + Si5351A + CYUSB3014 + MX25L3233F SPI boot flash, external
reference-clock input with auto-switching) to this firmware, alongside the
existing RX888mk2 support. Hardware facts below were extracted from the
TAPRX-888 KiCad schematic (`TAPR/TAPRx888`, FX3 pin→net trace of U11);
the project's PCB nets are not yet assigned, so the schematic is the source.

**Baseline:** branch from `main` (f97f213), not the `v0.1.0` tag — `main`
carries the Si5351 reserved-register fence (PR #164, `si5351_reg_writable`)
and the `SETARGFX3` gap-index fix (PR #168), both relevant here.
Build verified: `main` and `v0.1.0` compile with `arm-none-eabi-gcc` 13.2.1.

## Decisions already made (with the designer)

1. **Board identification:** read ID straps at boot — **ID0–ID2
   (GPIO33/36/45) as a 3-bit board code**, pull-ups enabled, read before any
   pin becomes an output. TAPRX-888 rev A = `0b001`. ID5–ID7
   (GPIO41/22/21) are LED-only, not identity. If the code reads floating
   (`0b000` equivalent), fall back to the existing R828D I2C probe so one
   image still boots an RX888mk2. New `enum RadioModel` entry `TAPRX888`
   (0x05) reported via `TESTFX3`/`GETSTATS`.
2. **Reference clock:** PLL reference defaults to **27 MHz** (on-board TCXO)
   and becomes **host-settable via a new `SETARGFX3` argument in kHz**
   (16-bit `wValue`; 27000 default, e.g. 10000 for a 10 MHz GPSDO).
   Changing it reprograms the Si5351 PLLs. `EXT_REF_ACTIVE` transitions
   while streaming change the effective sample clock — firmware records the
   edge and reports it via `GETSTATS`; hosts decide whether to restart.
3. **`DIS_5351` (GPIO34) = Si5351 power-cycle control.** Purpose: recovery
   from the Si5351/MS5351M reserved-register lockup (SDA latched low or
   I2C address shifted; only a cold power cycle recovers — see
   ringof.github.io notebook, 2026-07-12). Firmware: park "enabled" at
   boot; add a recovery path — on Si5351 I2C unresponsiveness, toggle
   `DIS_5351`, delay, full re-init (Skyworks Fig. 10 procedure), reprogram
   PLLs. Keep the PR #164 host-I2C fence. *Polarity and board pull still to
   be confirmed from the schematic (that area appears WIP).*
4. **Where the work lives:** this repo, branch `feature/taprx888`
   (no separate TAPR fork).

## Open questions (blocking the affected items only)

- **Q4 — RGB LED:** common rail (3V3 common-anode / GND common-cathode)
  unresolved in schematic trace; polarity and color semantics needed.
- **Q5 — PMODE strap default** fitted on rev A (USB boot vs SPI-with-USB-
  fallback) — determines bring-up procedure.
- **Q6 — Flash programming path:** in-firmware vendor commands wrapping
  `CyU3PSpi*`, or bootloader-only (USB fallback + external tool)?

## TAPRX-888 FX3 pin map vs current firmware

Same as RX888mk2 (no code change): D0–D15 (GPIO0–15), PCLK (16),
RAND (20), VGA data/clk/latch GPIO26/27/38 (AD8370, `rx888r2_SetGain`
bit-bang unchanged), SHDN (28), DITH (29), I2C GPIO58/59, 19.2 MHz CLKIN.

Different:

| GPIO | TAPRX-888 | RX888mk2 firmware today |
|---|---|---|
| 17 | `EXT_REF_ACTIVE` (input) | ATT_LE output — must not drive |
| 21 | ID7 / LED red | LED_BLUE |
| 22 | ID6 / LED blue | — |
| 24 | n/c (LTC2208 PGA strapped) | PGA_EN |
| 25 | `OVFL` (LTC2208 OF+, input) | — |
| 33/36/45 | ID0/ID1/ID2 straps | — (36 in R828D detect) |
| 34 | `DIS_5351` | — |
| 35 | `EXTCLKSEL_N` (manual clock sel) | VHF_EN |
| 37 | `AUTOCLK_N` (auto/manual sel) | — |
| 41 | ID5 / LED green | — |
| 53–56 | **SPI boot flash** | **UART debug (UART_ONLY LPP)** |

Absent on TAPRX-888: PE4304 step attenuator (`DAT31_ATT`), bias tees,
VHF path, R828D.

## Work items

1. **`radio/taprx888.c` + `radio.h` entries** — modeled on `rx888r2.c`:
   - `taprx888_GpioInitialize()`: outputs SHDN/DITH/RAND/VGA_*/DIS_5351/
     AUTOCLK_N/EXTCLKSEL_N/LED; inputs EXT_REF_ACTIVE, OVFL.
   - `taprx888_SetGain()`: same AD8370 bit-bang (same GPIOs).
   - `taprx888_SetAttenuator()`: no hardware → reject (`DAT31_ATT` n/a).
   - `taprx888_GpioSet()`: drop BIAS_*/VHF_EN/PGA bits; map LED + clock
     controls onto the freed `GPIOFX3` control-word bits (exact mapping in
     the implementation PR, kept backward-compatible).
2. **Board detection** (`RunApplication.c`): ID-strap read per Decision 1;
   dispatch `rx888r2_*`/`taprx888_*` by `glHWconfig` (today's handlers call
   `rx888r2_*` unconditionally — `USBHandler.c:201,321,326`).
3. **IO matrix / debug** (`StartUp.c`, `DebugConsole.c`): for TAPRX888,
   `useSpi=CyTrue`, `useUart=CyFalse`, default LPP mode — stock
   `UART_ONLY` + unconditional `CyU3PUartInit()` drives the flash pins
   (GPIO53–56). Debug stays on the USB `READINFODEBUG` channel
   (`_DEBUG_USB_`, already default). Note: IO matrix is set before board
   detection — resolution (e.g. detect earlier via straps, or build-time
   option) to be settled in implementation; constraint is "never drive
   GPIO53–56 as UART on a board with flash fitted."
4. **Clock controls**: `SETARGFX3` reference-frequency arg (Decision 2);
   args/commands for clock-source mode (auto via `AUTOCLK_N` / forced via
   `EXTCLKSEL_N`); `GETSTATS` append-only extensions: `EXT_REF_ACTIVE`
   state, ref-switch edge count, OVFL count, Si5351 power-cycle count.
5. **`DIS_5351` recovery level** (`health.c`): Decision 3.
6. **SPI flash support**: per Q6 outcome. The default `elf2img` output is
   already SPI-boot-compatible; this item is only about *programming* it.
7. **Tests**: extend `tests/fx3_cmd.c` scenarios (ref-freq set/get, clock
   source, OVFL readback, Si5351 power-cycle recovery soak); keep existing
   RX888mk2 scenarios green.
8. **Docs**: GPIO map + new commands on the Pages site (`docs/api.md`),
   compatibility note (ka9q-radio unaffected: VID/PID 0x04B4:0x00F1 and
   existing command semantics unchanged).

## Compatibility invariants

- No change to existing command codes, `GETSTATS` layout (append-only),
  VID/PID, or RX888mk2 behavior. ka9q-radio and rx888_tools must work
  unmodified against an RX888mk2 running this branch.

## Validation

- Build: `cd SDDC_FX3 && make clean && make all` (unchanged procedure).
- RX888mk2 regression: `tests/fw_test.sh --firmware ../SDDC_FX3/SDDC_FX3.img`
  + soak on bench hardware.
- TAPRX-888 bring-up (first boards): USB-boot the image via `rx888_stream`,
  verify `TESTFX3` reports TAPRX888, then clock/VGA/stream tests.
