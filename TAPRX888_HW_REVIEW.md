<!--
Imported hardware review for the TAPRX-888 board-support work on
feature/taprx888.  Decisions made since this review (ID-strap scheme,
settable reference clock, DIS_5351 recovery, work hosted in this repo
on feature/taprx888 rather than a fork) are tracked in PLAN_TAPRX888.md,
which supersedes §4–§7 below where they differ.  In particular, §4.1's
R828D-probe fallback is WITHDRAWN: main removed that probe (issue #158)
because an I2C failure could block enumeration — detection is strap-only.
-->

# rx888-firmware v0.1.0 → TAPRX-888: port review & preparation

**Status:** review / preparation only — nothing committed, no firmware fork created yet.
**Firmware reviewed:** [`ringof/rx888-firmware`](https://github.com/ringof/rx888-firmware)
tag **`v0.1.0`** (commit `3f6a6bf`, 2026-05-14), firmware-reported version **2.3**
(`FIRMWARE_VER_MAJOR=2`, `FIRMWARE_VER_MINOR=3` in `SDDC_FX3/protocol.h`).
**Hardware reviewed:** TAPRX-888 schematic at current `claude/fervent-johnson-w3z76v`
HEAD (root sheet + `refclk.kicad_sch` + `Front_End.kicad_sch`). FX3 pin→net mapping was
extracted from the schematic by geometric trace (the PCB's U11 footprint has **no nets
assigned yet**, so the `.kicad_pcb` could not be used as the source).

---

## 1. What the release is

- Open-source Cypress **EZ-USB FX3** firmware for the RX888 mk2 direct-sampling SDR:
  USB vendor-command protocol, GPIF II → DMA → USB3 streaming pipeline for the
  **LTC2208**, **Si5351** clock driver over I2C, and a 5-level streaming/EP0/main-thread
  recovery cascade backed by the FX3 hardware watchdog.
- **License: MIT** (Oscar Steila 2017–2020, David Goncalves 2024–2026). The Cypress
  FX3 SDK v1.3.4 is vendored in `SDK/` under Cypress's own license. The GPL R82xx
  tuner driver was removed upstream, so there is no copyleft entanglement — a TAPR
  fork with modifications is clean, provided the MIT notice is retained.
- **HF path only** — exactly matching TAPRX-888's HF-only scope. The R828D VHF tuner
  is *detected* but not driven (and TAPRX-888 has no R828D at all — see §4.1).
- Host compatibility: **ka9q-radio** (validated upstream via Docker container, no
  host patches needed as of v0.1.0) and **rx888_tools** (the firmware uploader /
  stream tool, also the test harness, vendored as a git submodule under `tests/`).
- Docs: USB API reference, GPIO map, architecture notes at
  [ringof.github.io/rx888-firmware](https://ringof.github.io/rx888-firmware/).

### Build verification (done in this session)

`arm-none-eabi-gcc` 13.2.1 (the upstream-tested version) + `make all` in `SDDC_FX3/`
builds **`SDDC_FX3.img` (128,744 bytes) with no errors** from the v0.1.0 tag.
The toolchain is plain Debian/Ubuntu `gcc-arm-none-eabi`; upstream also has a GitHub
Actions build workflow (`.github/workflows/build.yml`) that can be adapted for a
TAPR fork.

---

## 2. What ports over unchanged (the bulk of the firmware)

| Subsystem | Files | Notes |
|---|---|---|
| USB vendor protocol (STARTFX3, STOPFX3, TESTFX3, GPIOFX3, I2C passthrough, STARTADC, GETSTATS, SETARGFX3, …) | `protocol.h`, `USBHandler.c` | Keep byte-for-byte for ka9q-radio / rx888_tools compatibility |
| GPIF II state machine + DMA streaming (16-bit bus, PCLK on GPIO16) | `SDDC_GPIF/`, `StartStopApplication.c` | TAPRX-888 uses the identical D0–D15 + PCLK wiring |
| Si5351 driver | `driver/Si5351.c/.h` | `SI5351_FREQ = 27000000` matches the TAPRX-888 27 MHz TCXO; I2C addr 0x60; CLK0 = ADC clock via `si5351aSetFrequencyA()` — same role here (CLK0 → SN65LVDS1 → LTC2208 ENC±, nets `SAMPLE_CLK_P/N`) |
| I2C module | `i2cmodule.c/.h` | Same bus (FX3 D9/D10 → SCL/SDA → Si5351) |
| Health / recovery cascade + HW watchdog | `health.c/.h` | Board-independent |
| USB descriptors, VID/PID 0x04B4:0x00F1 | `USBDescriptor.c` | Keep VID/PID initially — ka9q-radio and rx888_tools match on it. Product string says "RX888mk2"; changing the *string* is safe, changing VID/PID breaks hosts |
| AD8370 VGA control | `rx888r2_SetGain()` in `radio/rx888r2.c` | **Works as-is**: TAPRX-888 wires AD8370 D/CLK/LE to GPIO26/27/38 — the same three GPIOs the RX888mk2 code uses (there they are shared attenuator/VGA lines; here they are dedicated) |
| FX3 clock init | `StartUp.c` (`setSysClk400`, no 32 kHz standby clock) | TAPRX-888 also feeds a 19.2 MHz XO into FX3 CLKIN (net `CLKIN`), same as RX888mk2 |
| Test harness + soak scenarios | `tests/fx3_cmd.c`, `tests/fw_test.sh`, rx888_tools submodule | Reusable for TAPRX-888 bring-up on real hardware |

---

## 3. TAPRX-888 FX3 pin map (extracted from schematic) vs firmware assumptions

Pin→net trace of U11 (CYUSB3014-BZXCT), root sheet. Firmware columns from
`radio/rx888r2.c` (`GPIO_*` defines) and `protocol.h`.

| FX3 GPIO | Ball | TAPRX-888 net | RX888mk2 firmware | Verdict |
|---|---|---|---|---|
| 0–15 | F10… | `D0`–`D15` (LTC2208 data) | GPIF data | ✅ same |
| 16 | J6 | `PCLK` | GPIF clock | ✅ same |
| 17 | K8 | `EXT_REF_ACTIVE` (**input** from TLV3501 detector via 74LVC2G14) | `GPIO_ATT_LE` (**output**) | ⚠️ repurposed — stock code drives against comparator |
| 18 | K7 | testpoint TP11 | — | spare |
| 19 | J7 | testpoint TP12 | — | spare |
| 20 | H7 | `RAND` (LTC2208 pin 63) | RAND | ✅ same |
| 21 | G7 | `ID7` + LED **red** (via R27) | `LED_BLUE` (`Application.h:80`) | ⚠️ changed |
| 22 | G6 | `ID6` + LED **blue** (via R25) | — | new |
| 23 | K6 | n/c | — | — |
| 24 | H8 | n/c | `GPIO_PGA` | gone — LTC2208 PGA (pin 64) is hardware-strapped |
| 25 | G5 | `OVFL` (LTC2208 OF+) | — | new input (overflow flag) |
| 26 | H6 | `VGA_D` (AD8370 pin 14) | `GPIO_ATT_DATA` (shared att/VGA data) | ✅ same pin, VGA-only |
| 27 | K5 | `VGA_CLK` (AD8370 pin 13) | `GPIO_ATT_CLK` | ✅ same pin, VGA-only |
| 28 | J5 | `SHDN` (LTC2208 pin 19) | SHDWN | ✅ same |
| 29 | H5 | `DITH` (LTC2208 pin 20) | DITH | ✅ same |
| 30–32 | G4/H4/L4 | `PMODE0/1/2` (0 Ω strap options R18–R21) | — | FX3 boot-mode straps (USB / SPI / SPI-with-USB-fallback) |
| 33 | K2 | `ID0` (1 kΩ strap R15) | — | new ID strap |
| 34 | J4 | `DIS_5351` → refclk sheet `DISABLE_5351` | — | new (Si5351 disable; exact circuit action TBC — see §5) |
| 35 | K1 | `EXTCLKSEL_N` → refclk mux U21 IN1 | `GPIO_VHF_EN` | ⚠️ repurposed |
| 36 | J2 | `ID1` | read during R828D detection (`RunApplication.c:176`) | ⚠️ interacts with stock detect |
| 37 | J3 | `AUTOCLK_N` → refclk mux U21 SEL (via R41) | — | new |
| 38 | J1 | `VGA_LE` (AD8370 pin 12) | `GPIO_VGA_LE` | ✅ same |
| 41 | F4 | `ID5` + LED **green** (via R26) | — | new |
| 45 | F2 | `ID2` | — | new ID strap |
| 39/40/42/43/44/46–52/57 | — | n/c | (42–52 unused upstream too) | spare |
| 53 | D4 | `SPI_SCK` (MX25L3233F) | — (UART region) | ⚠️ see §4.2 |
| 54 | C1 | `SPI_SSN` | — | ⚠️ |
| 55 | C2 | `SPI_MISO` | — | ⚠️ |
| 56 | D5 | `SPI_MOSI` | — | ⚠️ |
| 58/59 | D9/D10 | `SCL`/`SDA` (Si5351) | I2C | ✅ same |
| CLKIN | D7 | `CLKIN` (19.2 MHz XO U10) | same | ✅ |

Also gone vs RX888mk2: `BIAS_HF` (GPIO19 upstream), `BIAS_VHF` (GPIO18), `VHF_EN`
(GPIO35) — no bias tees / VHF path on TAPRX-888. The PE4304 step attenuator does not
exist on this board (`SETARGFX3` arg `DAT31_ATT` must become a no-op or an error).

### Reference-clock auto-switch (refclk sheet) — firmware-visible behavior

- U18 (NC7SV157) selects the Si5351 **XA** source: IN0 = 27 MHz TCXO (X1), IN1 =
  external reference squared by TLV3501 (U16).
- U18's select is driven by U21 (NC7SV157): IN0 = `EXT_REF_ACTIVE` (hardware
  presence detector: BAV99 envelope → MMBT3904 → 74LVC2G14), IN1 = `EXTCLKSEL_N`
  (FX3 GPIO35), SEL = `AUTOCLK_N` (FX3 GPIO37).
- So the FX3 can: let the switch follow detection automatically (`AUTOCLK_N` one way),
  or force the source manually via `EXTCLKSEL_N`; and it can *read* `EXT_REF_ACTIVE`
  on GPIO17 to report clock status to the host.
- **Firmware implication:** the Si5351 driver's PLL math assumes a 27 MHz reference
  (`SI5351_FREQ`). If the external reference is anything other than 27 MHz, every
  programmed frequency scales wrong. Either the design intends a 27 MHz external
  reference, or the firmware needs a settable reference frequency (natural fit: a new
  `SETARGFX3` argument). **Design decision needed — see §5.**

---

## 4. Required firmware changes (the port backlog)

### 4.1 Board identification (blocking — stock firmware mis-identifies TAPRX-888)

`RunApplication.c:150–207`: the only supported detection is *probe the R828D tuner
at I2C 0x1A while feeding it 16 MHz on Si5351 CLK1, then sense GPIO36*. TAPRX-888 has
no R828D, so stock v0.1.0 lands in `glHWconfig = NORADIO`: `rx888r2_GpioInitialize()`
never runs, no GPIO is configured, and the board is unusable even though `GPIOFX3` /
`SETARGFX3` handlers call `rx888r2_*` unconditionally (`USBHandler.c:201,321,326`).

The board provides the fix: **ID straps ID0–ID2 (GPIO33/36/45) and ID5–ID7
(GPIO41/22/21)**. Port plan:

- Add `TAPRX888` to `enum RadioModel` in `protocol.h` (next free value, e.g. `0x05`),
  so `TESTFX3`/`GETSTATS` report the correct model to hosts.
- New detection path: read the ID straps with pull-ups at boot (before the LED
  reuses ID5–ID7), map a designated code to `TAPRX888`; keep the R828D probe as the
  fallback so one image can still run on an RX888mk2 if desired.
- **Open question for the designer:** the intended ID code assignments, and why
  ID3/ID4 are absent (only 6 of 8 ID nets exist; GPIO42–44 are unlabeled/unconnected).

### 4.2 IO matrix + debug UART vs SPI boot flash (blocking for SPI-flash use)

`StartUp.c:61–66` sets `useUart=CyTrue, useSpi=CyFalse, lppMode=UART_ONLY`, and
`InitializeDebugConsole()` (`DebugConsole.c:309`) starts the UART unconditionally. In
`UART_ONLY` LPP mode the FX3 UART sits on **GPIO53–56 — the exact pins TAPRX-888
dedicates to the MX25L3233F boot flash**. Running the stock image on TAPRX-888 would
toggle flash pins (contention with the flash outputs is possible depending on flash
state). Port plan:

- `useSpi=CyTrue`, `useUart=CyFalse`, default LPP mode; route debug through the
  existing USB debug channel (`READINFODEBUG`, `_DEBUG_USB_` is already the default in
  `protocol.h:93`), which keeps `TRACESERIAL` off.
- Decide whether the firmware should be able to **program** the flash in-system
  (new vendor commands wrapping `CyU3PSpi*`), or whether flashing is done only via the
  FX3 bootloader (USB fallback mode + Cypress/`fx3load`-style tooling). In-system
  programming is the convenient path for field updates and fits the existing
  vendor-command architecture.
- The produced `SDDC_FX3.img` (elf2img default output) is the same image format the
  FX3 SPI boot ROM consumes, so no build change is needed for SPI boot itself.

### 4.3 New board file `radio/taprx888.c`

Model it on `radio/rx888r2.c` (160 lines — small):

- `taprx888_GpioInitialize()`: outputs SHDN(28), DITH(29), RAND(20), VGA_D(26),
  VGA_CLK(27), VGA_LE(38), DIS_5351(34), AUTOCLK_N(37), EXTCLKSEL_N(35), LED R/G/B
  (21/41/22, after ID read); inputs EXT_REF_ACTIVE(17), OVFL(25).
- `taprx888_SetGain()`: identical bit-bang as upstream (same GPIOs).
- `taprx888_SetAttenuator()`: no hardware — reject or no-op (`DAT31_ATT`).
- `taprx888_GpioSet()`: drop BIAS_HF/BIAS_VHF/VHF_EN/PGA bits; decide mapping for the
  now-free `GPIOFX3` control-word bits (candidates: clock controls, LED).
- LED handling: upstream blinks LED_BLUE=GPIO21 from `Support.c:36`; on TAPRX-888
  GPIO21 is the **red** channel — remap status indication to the RGB set (note: the
  LED common pin's rail didn't resolve in my trace; confirm polarity/common from the
  schematic before coding).

### 4.4 Protocol surface (keep compatible, extend)

- Keep all command codes and `GETSTATS` layout; extend (as upstream did, by
  appending) to expose: `EXT_REF_ACTIVE` state, OVFL counter, clock-source setting.
- New `SETARGFX3` args (IDs ≥ 15): clock-source mode (auto / force-TCXO / force-ext),
  possibly reference frequency (§3), possibly Si5351 disable.
- `HANGFX3`/`HANGMAIN` test hooks and the recovery cascade carry over untouched.

### 4.5 Things to *not* carry

- R828D/VHF remnants beyond the detection fallback (R828D I2C probe constants,
  `BIAS_*`, `VHF_EN`) — TAPRX-888 scope is HF-only.
- `DAT31_ATT` semantics (no PE4304 on board).

---

## 5. Open questions for the designer (before coding starts)

1. **ID-strap encoding:** intended codes on ID0–ID2/ID5–ID7, and the ID3/ID4 gap.
2. **External reference frequency:** fixed 27 MHz, or variable (→ firmware needs a
   reference-frequency parameter for the Si5351 PLL math)?
3. **`DIS_5351` circuit action** (GPIO34): my trace reaches the refclk sheet pin
   `DISABLE_5351` but its load didn't resolve (the Si2343 PMOS pins traced as
   unconnected — possibly a schematic WIP area). Confirm what it gates and its
   polarity.
4. **LED common rail/polarity** (D3 pin 1 didn't resolve to a net in my trace).
5. **Boot-strap default** shipped on the BOM (which PMODE 0 Ω options are fitted) —
   determines whether first bring-up is USB-boot or SPI-with-fallback.
6. **Flash programming path:** in-firmware vendor command vs bootloader-only.
7. **Fork home:** e.g. `tapr/taprx888-firmware` (see §6).

## 6. Recommended repo strategy

- **Fork, don't vendor:** create a TAPR fork of `ringof/rx888-firmware`, branch from
  the `v0.1.0` tag, keep `upstream` as a remote so the active upstream flow (recovery
  work, test scenarios) can be merged in. MIT license permits this freely; keep the
  existing copyright notices and add TAPR's.
- Keep changes additive and board-scoped (`radio/taprx888.c`, detection, IO matrix
  switch) to minimize merge friction with upstream.
- CI: upstream's `build.yml` + Debian `gcc-arm-none-eabi` reproduces the build
  (verified in this session with 13.2.1, the upstream-tested version).
- Known upstream flakes to be aware of when soak-testing: issues #111, #113, #119.

## 7. Suggested next steps

1. Designer answers §5 (schematic-side confirmations).
2. Create the fork; land a `radio/taprx888.c` + ID-strap detection + IO-matrix PR
   as the first change, keeping RX888mk2 support intact.
3. Bench bring-up over USB boot using `rx888_tools` + `tests/fw_test.sh` before any
   SPI-flash work.
4. Then: clock-control vendor-command extensions, GETSTATS additions, SPI flashing.
