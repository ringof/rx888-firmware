# PLAN: TAPRX-888 board support (`feature/taprx888`)

**Status: all design questions resolved — awaiting implementation approval.**

Add support for the TAPR **TAPRX-888** (HF-only, 6-layer RX888 derivative:
LTC2208 + Si5351A + CYUSB3014 + MX25L3233F SPI boot flash, external
reference-clock input with auto-switching) to this firmware, alongside the
existing RX888mk2 support. Hardware facts below were extracted from the
TAPRX-888 KiCad schematic (`TAPR/TAPRx888`, FX3 pin→net trace of U11);
the project's PCB nets are not yet assigned, so the schematic is the source.

**Baseline:** branch from `main` (f97f213), not the `v0.1.0` tag. Since
v0.1.0 (fw 2.3), `main` (fw **2.6**) has gained, all relevant here:
the Si5351 reserved-register fence (PR #164, `si5351_reg_writable`); the
full Fig. 10 power-up/recovery programming in `Si5351Init()` (#163, runs
at boot and on every firmware reload); removal of the R828D I2C
autodetect (#158, `glHWconfig` hardcoded); `rx888r2_ReadGpioState()` and
`rx888r2_AdcStandby()`; the 30-byte `GETSTATS` payload with compile-time
assert; cold-start reset escalation + `WDG_RESET_ESCALATE` arg 15 and
`HANGCOLDSTART` (#137); and the `SETARGFX3` gap-index fix (PR #168).
Build verified: `main` and `v0.1.0` compile with `arm-none-eabi-gcc` 13.2.1.

## Decisions already made (with the designer)

1. **Board identification: ID straps only — never I2C.** `main` removed
   the R828D I2C autodetect because a disturbed I2C bus could brick the
   device into a non-streaming state (issue #158,
   `RunApplication.c` comment above `glHWconfig = RX888r2`); detection
   must not reintroduce that dependency. Read ID0–ID2 (GPIO33/36/45)
   with pull-ups at boot, before any pin becomes an output. Logical code
   = **inverted raw level** (strap-to-GND = 1):

   | Raw GPIO2..0 | Logical code | Meaning |
   |---|---|---|
   | `111` (unstrapped) | `000` | RX888mk2 — today's hardcoded default, behavior unchanged |
   | `110` | `001` | TAPRX-888 rev A |
   | other | — | unknown/future revision: **safe diagnostic mode** (below) |

   **Safe diagnostic mode** (unknown ID code): no board `RadioOps` is
   selected — every ambiguous GPIO stays an input, nothing is driven
   (in particular not GPIO17, avoiding contention with the TAPRX-888
   reference detector on an unrecognized board). USB still enumerates;
   `TESTFX3`/`GETSTATS` report model `NORADIO` (0x00) and the raw strap
   code is exposed via `READINFODEBUG`, so the board is identifiable
   and reflashable over USB without ever mis-driving a pin.

   *To verify on the schematic before implementation: the straps pull to
   GND (R15's far rail is unconfirmed in the pin trace), and both boards
   read as the table expects — misidentification would drive GPIO17
   against the TAPRX-888 reference detector (electrical contention).*
   ID5–ID7 (GPIO41/22/21) are LED-only, not identity. New
   `enum RadioModel` entry `TAPRX888` (0x05) reported via
   `TESTFX3`/`GETSTATS`. Si5351 init failure must not block USB
   enumeration (preserve #158 semantics).
2. **Reference clock:** PLL reference defaults to **27 MHz** (on-board TCXO)
   and becomes **host-settable via a new `SETARGFX3` argument in kHz**
   (16-bit `wValue`; 27000 default, e.g. 10000 for a 10 MHz GPSDO).
   Changing it reprograms the Si5351 PLLs. Firmware keeps separate state
   for: internal (TCXO) reference frequency, configured external
   reference frequency, selected clock source (auto/forced), live
   `EXT_REF_ACTIVE` level, requested sample rate, and PLL lock
   (`si5351_pll_locked()` exists). On a source transition the firmware
   reprograms the PLL for the now-active reference, verifies lock, and
   reports the transition via `GETSTATS`; hosts decide whether to
   restart streaming. The `SETARGFX3` handler validates the requested
   reference against the Si5351's supported input/PLL range before
   accepting it. **Transition failure:** if PLL reprogramming fails or
   lock is not established within a bounded wait, firmware stops
   streaming (the Level-1 watchdog would catch the dead sample clock
   anyway, but the stop is explicit), latches a clock-fault flag +
   failure cause in `GETSTATS`, keeps EP0 fully responsive, and
   recovers without a device power cycle: the host retries via
   `STARTADC`/`SETARGFX3` (source or reference change), escalating to
   the `DIS_5351` power-cycle path if the chip has stopped answering.
3. **`DIS_5351` (GPIO34) = Si5351 power-cycle control.** Purpose: recovery
   from the Si5351/MS5351M reserved-register lockup (SDA latched low or
   I2C address shifted; only a cold power cycle recovers — see
   ringof.github.io notebook, 2026-07-12). Firmware: park "enabled" at
   boot; add a recovery path — on Si5351 I2C unresponsiveness, toggle
   `DIS_5351`, delay, then call the existing `Si5351Init()` (which since
   #163 already performs the full Skyworks Fig. 10 power-up/recovery
   sequence) and reprogram PLLs. Complementary to #163: the fence +
   full-init reload recovers a chip that still answers I2C; `DIS_5351`
   covers the case it can't — SDA latched low or I2C address shifted.
   Keep the PR #164 host-I2C fence. *Polarity and board pull still to
   be confirmed from the schematic (that area appears WIP).*
4. **Where the work lives:** this repo, branch `feature/taprx888`
   (no separate TAPR fork).
5. **RGB LED:** common anode to 3V3 — **active-low** drive (all pins high
   = off, which also keeps the boot-time ID-strap read clean). Color
   semantics: **green = streaming, blue = USB3 enumerated/idle,
   red = recovery/fault** (red replaces the upstream LED_BLUE heartbeat
   role during recovery).
6. **Boot straps:** rev A ships strapped for **USB boot** — bring-up is
   identical to upstream (`rx888_stream` RAM upload); the move to
   SPI-boot-with-USB-fallback happens later by restrapping.
7. **Flash programming: bootloader-only.** Firmware stays flash-agnostic —
   no flash vendor commands. The MX25L3233F is programmed through the
   Cypress USB bootloader with external tooling (`RESETFX3` returns the
   FX3 to the bootloader). The IO-matrix change below still applies:
   firmware must never drive GPIO53–56 (UART) on this board even though
   it does not use SPI itself.

## Remaining schematic TODO (not blocking firmware structure)

- `DIS_5351` polarity and board pull (the gate circuit around Q1/Si2343
  appears unfinished in the schematic); firmware parks the pin "enabled"
  at boot and the recovery toggle gets its polarity from the final circuit.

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
| 33/36/45 | ID0/ID1/ID2 straps | — (36's R828D-detect use was removed in #158) |
| 34 | `DIS_5351` | — |
| 35 | `EXTCLKSEL_N` (manual clock sel) | VHF_EN |
| 37 | `AUTOCLK_N` (auto/manual sel) | — |
| 41 | ID5 / LED green | — |
| 53–56 | **SPI boot flash** | **UART debug (UART_ONLY LPP)** |

Absent on TAPRX-888: PE4304 step attenuator (`DAT31_ATT`), bias tees,
VHF path, R828D.

## Work items

1. **Board abstraction (`RadioOps`)** — a small ops struct instead of
   model checks scattered through `USBHandler.c` (which today calls
   `rx888r2_*` unconditionally — `USBHandler.c:201,321,326,375`):
   `GpioInitialize`, `GpioSet`, `ReadGpioState`, `SetGain`,
   `SetAttenuator`, `AdcStandby` (added on `main` post-v0.1.0). One
   instance per board; shared AD8370 bit-bang in a common module (both
   boards use GPIO26/27/38). Introduced first, with RX888mk2 behavior
   bit-for-bit unchanged.
2. **`radio/taprx888.c`** — the TAPRX-888 `RadioOps` implementation:
   - `GpioInitialize`: outputs SHDN/DITH/RAND/VGA_*/DIS_5351/
     AUTOCLK_N/EXTCLKSEL_N/LED (active-low); inputs EXT_REF_ACTIVE, OVFL.
   - `SetGain`: shared AD8370 bit-bang.
   - `SetAttenuator`: no hardware → reject (`DAT31_ATT` n/a).
   - `GpioSet`: drop BIAS_*/VHF_EN/PGA bits; map LED + clock controls
     onto the freed `GPIOFX3` control-word bits (exact mapping in the
     implementation PR, kept backward-compatible).
   - `ReadGpioState`: TAPRX-888 pin set for `GETSTATS` [26..29] —
     without it, `GETSTATS` would report clock-selection signals as
     RX888mk2 VHF controls.
   Board selection per Decision 1 (strap read, no I2C).
3. **IO matrix / debug** (`StartUp.c`, `DebugConsole.c`): for TAPRX888,
   `useUart=CyFalse` (firmware does not use SPI itself — Decision 7 —
   but must stop UART from driving the flash pins GPIO53–56; stock
   `UART_ONLY` + unconditional `CyU3PUartInit()` does exactly that).
   Debug stays on the USB `READINFODEBUG` channel (`_DEBUG_USB_`,
   already default). The IO matrix is configured in `StartUp.c` before
   the application thread runs, so for bring-up use **separate build
   configurations** (`make BOARD=RX888R2` — the default — and
   `make BOARD=TAPRX888`), eliminating any chance of the wrong IO
   matrix on either board. The images get **distinct filenames** so
   they cannot be cross-loaded by accident: `SDDC_FX3_RX888R2.img` and
   `SDDC_FX3_TAPRX888.img` (CI workflow and `tests/fw_test.sh`
   invocations updated to match). Once both are validated, a universal
   image may follow (safe initial IO matrix + early strap read);
   constraint either way: never drive GPIO53–56 on a board with flash
   fitted.
4. **Clock controls**: `SETARGFX3` reference-frequency arg (Decision 2);
   args/commands for clock-source mode (auto via `AUTOCLK_N` / forced via
   `EXTCLKSEL_N`). New argument indices start at **16** — index 15 is
   already `WDG_RESET_ESCALATE` on `main` (#137); bump
   `SETARGFX3_LIST_COUNT` accordingly. `GETSTATS` append-only
   extensions: `EXT_REF_ACTIVE` state, ref-switch edge count, OVFL
   count, Si5351 power-cycle count.
5. **`DIS_5351` recovery level** (`health.c`): Decision 3.
6. **Flash / LED / boot docs**: document the bootloader-based flash
   programming procedure (Decision 7; the default `elf2img` output is
   already SPI-boot-compatible), the active-low RGB LED semantics
   (Decision 5), and the PMODE strap configurations (Decision 6).
7. **Tests**: extend `tests/fx3_cmd.c` scenarios (ref-freq set/get, clock
   source, OVFL readback, Si5351 power-cycle recovery soak); `GETSTATS`
   length compatibility (explicitly test legacy `wLength` 24/26/30 and
   extended requests — responses limited to the host-requested length);
   keep existing RX888mk2 scenarios green. Full audit-derived change
   list: `PLAN_TESTS_TAPRX888.md`.
8. **Docs**: GPIO map + new commands on the Pages site (`docs/api.md`),
   compatibility note (ka9q-radio unaffected: VID/PID 0x04B4:0x00F1 and
   existing command semantics unchanged).

## Implementation order (phased)

1. Confirm strap encoding/rails, GPIO polarity, flash strap config on the
   schematic (Decision 1 table).
2. `RadioOps` board abstraction — RX888mk2 behavior unchanged (regression
   point).
3. TAPRX-888 startup + GPIO configuration (`BOARD=TAPRX888` build),
   safe IO matrix.
4. USB enumeration + basic ADC streaming on TAPRX-888 hardware.
5. External reference selection + PLL management (Decision 2 state
   machine).
6. `DIS_5351` Si5351 power-cycle recovery level.
7. Telemetry (`GETSTATS` extensions) + regression tests.
8. Flash: documentation only (bootloader tooling — Decision 7).

## Compatibility invariants

- No change to existing command codes, `GETSTATS` layout (append-only;
  responses clamped to host-requested `wLength`), VID/PID, or RX888mk2
  behavior. ka9q-radio and rx888_tools must work unmodified against an
  RX888mk2 running this branch.

## Validation

- Build: `cd SDDC_FX3 && make clean && make all` (unchanged procedure).
- RX888mk2 regression: `tests/fw_test.sh --firmware ../SDDC_FX3/SDDC_FX3.img`
  + soak on bench hardware.
- TAPRX-888 bring-up (first boards): USB-boot the image via `rx888_stream`,
  verify `TESTFX3` reports TAPRX888, then clock/VGA/stream tests.
