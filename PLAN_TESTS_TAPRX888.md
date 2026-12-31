# PLAN: test-suite changes for TAPRX-888 (`feature/taprx888`)

**Status: proposal — derived from a code audit of `tests/` at `03901b9`,
awaiting approval.**

Companion to `PLAN_TAPRX888.md` (expands its work item 7). The test
harness (`tests/fw_test.sh`, `tests/fx3_cmd.c` + `fx3_*.c`) today assumes
an RX888mk2 in three ways the TAPRX-888 breaks: hardcoded GPIO control
words, attenuator tests that must *succeed*, and GPIO blast patterns that
on TAPRX-888 could reach clock-critical controls. All file:line
references are to the branch at `03901b9`.

Audit provenance: every claim below was verified by reading the cited
line on this branch; nothing is speculative except where marked
"implementation PR decision".

## 0. Keystone: make the harness board-aware at runtime

One board profile, selected once by the `TESTFX3` probe, instead of
conditionals sprinkled through tests:

```c
struct board_profile {
    uint8_t  hwconfig;        /* 0x04 RX888r2, 0x05 TAPRX888 */
    uint32_t park_word;       /* "ADC standby, LEDs idle" GPIOFX3 word */
    uint32_t idle_word;       /* "awake, known-good" GPIOFX3 word */
    uint32_t fuzz_mask;       /* bits GPIO blast tests may touch */
    bool     has_attenuator;  /* DAT31_ATT accepted vs rejected */
};
```

- `fx3_cmd.c`: resolve the profile after device open (TESTFX3 hwconfig
  byte); all tests take their GPIO words / expectations from it.
- `fw_test.sh`: probe step records the model and exports it for the
  shell-level checks (att smoke, parked-state words).

## 1. Board identity

| # | Change | Where | Why |
|---|---|---|---|
| 1.1 | Accept `hwconfig` 0x04 *or* 0x05; report which; fail on others | `fw_test.sh:276-280` (today: hard `== 04`) | TAPRX888 model code is 0x05 (PLAN decision 1) |
| 1.2 | Firmware image name split | `fw_test.sh:18` (usage), `:182` (default `../SDDC_FX3/SDDC_FX3.img`), `:187` (bail-out text); CI `.github/workflows/build.yml:52-53`, `release.yml` | PLAN work item 3 renames images to `SDDC_FX3_RX888R2.img` / `SDDC_FX3_TAPRX888.img` |
| 1.3 | `--board` override flag (optional) for running against a board whose firmware predates the model code | `fw_test.sh` | bring-up convenience |

## 2. Hardcoded GPIO control words → board profile

Every literal below encodes RX888mk2 semantics (`protocol.h:70-80`:
bit 5 SHDWN, bit 11 LED_BLUE):

| Literal | Sites | Replace with |
|---|---|---|
| `0x0800` (LED_BLUE, "known-good idle") | `fx3_cmd.c:3154` (gpio_extremes restore), `:3176` (hw_smoke), `fw_test.sh:152`, `:291` | `profile->idle_word` |
| `0x0820` (LED_BLUE\|SHDWN, "parked") | `fx3_cmd.c:4759`, `:4862`; `fw_test.sh:102`, `:107` | `profile->park_word` |

Notes:

- SHDWN is control-word bit 5 on both boards (same LTC2208 SHDN pin,
  GPIO28 — `radio/rx888r2.c:11`, PLAN pin map), so `stats_shdn`'s check
  (`fx3_cmd.c:1503`) carries over **provided** `taprx888_ReadGpioState()`
  packs bit 5 identically — that is already a PLAN work-item-2
  requirement; add a cross-check test (read gpio_state after explicit
  SHDN set/clear) so a packing regression is caught on either board.
- TAPRX-888 LED bits are active-low RGB on different pins with a
  control-word mapping not yet defined (implementation PR decision);
  the profile words are where that mapping lands — no test logic
  changes when it does.

## 3. GPIO blast tests vs. clock-critical bits

`gpio_extremes` writes `0x00000000 / 0xFFFFFFFF / 0x0001FFFF`
(`fx3_cmd.c:3138`); `gpio_during_stream` cycles
all-ones/`0xAAAAAAAA`/`0x5555...` mid-stream (`fx3_cmd.c:2614`). On the
mk2 the worst reachable state is ADC asleep (SHDN), which the tests
already restore. On TAPRX-888, **if** the freed control-word bits get
mapped to `DIS_5351` (GPIO34), `EXTCLKSEL_N` (GPIO35) or `AUTOCLK_N`
(GPIO37), the same patterns power-cycle the Si5351 (all register state
lost) or force-select an absent external reference — the sample clock
dies and every later streaming test cascade-fails. The existing recovery
(`idle word` + 200 ms + `STARTADC`, `fx3_cmd.c:3176-3180`) does **not**
cover a post-power-cycle chip: full re-init is the `Si5351Init()`
boot/reload path (#163), not the `STARTADC` path.

Changes:

- 3.1 Blast patterns masked per board: writes become
  `pattern & profile->fuzz_mask`. RX888mk2 mask = all bits (today's
  behavior, unchanged). TAPRX-888 mask excludes any clock-critical bits
  that end up host-reachable.
- 3.2 After any GPIO-blast test: restore `idle_word` → re-establish the
  clock (`STARTADC` at the test frequency) → **verify PLL lock** (reuse
  the `stats_pll` readout) before PASS. Applies to both boards; on the
  mk2 it's a no-op strengthening.
- 3.3 **Feedback into the firmware implementation PR (decision to make
  *before* the `taprx888_GpioSet` mapping is frozen):** keep `DIS_5351`
  out of the host `GPIOFX3` word entirely — it is a recovery control;
  natural homes are the `health.c` recovery level (PLAN work item 5)
  and/or a validated `SETARGFX3` arg. Likewise `EXTCLKSEL_N`/`AUTOCLK_N`
  belong to the validated clock-source `SETARGFX3` arg (PLAN work item
  4), not raw GPIO bits. If no clock-critical control is reachable via
  raw `GPIOFX3`, the blast tests are safe on both boards *by
  construction* and 3.1's TAPRX-888 mask reduces to "same as mk2 minus
  removed bits".

## 4. Attenuator tests (no PE4304; firmware rejects `DAT31_ATT`)

PLAN work item 2: `taprx888_SetAttenuator()` → reject. Every site that
expects `DAT31_ATT` to succeed:

| Site | Today | Change |
|---|---|---|
| `att 0` / `att 63` smoke, `fw_test.sh:311-320` | expects success | board-gated: mk2 as today; TAPRX-888 expects STALL → becomes a positive "DAT31_ATT correctly rejected" check |
| `setarg_boundary`, `fx3_cmd.c:2459-2495` | DAT31 boundary values accepted | expectation from `profile->has_attenuator` |
| setarg sweep, `fx3_cmd.c:1047` | DAT31 writes succeed | same gating |
| soak scenario case 2, `fx3_cmd.c:2582` | random DAT31 writes | drop scenario from the table when `!has_attenuator` (weight 0) |
| `readinfodebug_flood`, `fx3_cmd.c:3307` | 50× DAT31 writes as EP0 filler | switch filler to `AD8370_VGA` — valid on both boards, keeps this test board-neutral |
| `data_sanity`, `fx3_cmd.c:3853-3881` | att=63 + VGA=0 to minimize signal | VGA-only reduction on TAPRX-888; re-tune the 4096-byte capture threshold without the ~31 dB attenuator floor |

VGA tests are untouched: AD8370 on the same GPIO26/27/38 bit-bang on
both boards (`TAPRX888_HW_REVIEW.md` §2).

## 5. GETSTATS decode + new field coverage

- `fx3_stats.c:28` copies `gpio_state` from bytes [26..29] and prints it
  raw (`:45`) — fine; any future *decode* must name bits per board
  (mk2 VHF_EN/BIAS_* positions are TAPRX-888 clock-selection signals).
- New append-only fields (PLAN work item 4: EXT_REF_ACTIVE state,
  ref-switch edge count, OVFL count, Si5351 power-cycle count) each get
  a readback test.
- `wLength` clamp test: legacy 24/26/30 and extended lengths, response
  limited to the host-requested length (already PLAN work item 7; lives
  naturally next to `stats` in `fx3_cmd.c`).

## 6. New TAPRX-888 clock tests

- 6.1 **Clock pre-flight** (both boards, before the streaming section):
  source parked auto/TCXO + PLL locked, via GETSTATS. TAPRX-888 analogue
  of `pll_preflight`.
- 6.2 **Source-transition fault path**: force-external with no reference
  connected → expect explicit stream stop, clock-fault flag + cause in
  GETSTATS, EP0 alive, recovery by host retry (PLAN decision 2 state
  machine). No external hardware needed — the *absence* of a reference
  is the fixture.
- 6.3 **With-reference transition tests** (needs a signal generator on
  the bench): auto-switch follows EXT_REF_ACTIVE; forced select; PLL
  relock + `GETSTATS` transition report. Gate behind a new
  `--ext-ref` flag so the default suite stays self-contained.
- 6.4 **`DIS_5351` recovery**: trigger the power-cycle path, verify full
  re-init + relock (pairs with PLAN work item 5; soak scenario for the
  Si5351 power-cycle counter).
- 6.5 Existing `clk0_chip_query`, `clock_pull`, `freq_hop` port as-is
  (I2C to the same Si5351 at 0x60).

## 7. Explicitly unchanged

EP0 fuzz, stale-command STALLs, console/debug tests, watchdog/recovery
cascade (`test_health_recovery`, `test_main_recovery`, `watchdog_*`),
stop/start cycling, backpressure, wedge recovery: board-independent,
port unchanged — except that every test ends by restoring
`profile->park_word`/`idle_word` instead of a literal, which falls out
of §2 mechanically.

PPS (`#125`) is absent from this branch's tests (verified: no `pps`
references under `tests/` at `03901b9`); when that work merges to
`main`, its GPIO18 toggle mechanism needs the same per-board treatment
(GPIO18 = mk2 BIAS_VHF, TAPRX-888 testpoint TP11).

## 8. Sequencing

1. §0–§2 (board profile + literals) land **with** the Phase 3
   `BOARD=TAPRX888` firmware split, since image names (§1.2) change in
   the same stroke; pure refactor for mk2 — regression gate: identical
   `fw_test.sh` results on mk2 before/after.
2. §3 (blast masks + clock re-establishment) lands before the first
   TAPRX-888 streaming bring-up; §3.3 is a design input to the firmware
   PR and should be decided first.
3. §4 (attenuator gating) with the firmware that rejects `DAT31_ATT`.
4. §5–§6 track their firmware features (GETSTATS extensions, clock
   state machine, `DIS_5351` recovery) PR by PR.

## Validation

- mk2: full `fw_test.sh` run before/after §0–§2 refactor — identical
  pass set (known flakes #111/#113/#119 aside) proves the refactor is
  behavior-neutral.
- TAPRX-888: bring-up order per `PLAN_TAPRX888.md` §Implementation
  order; the suite becomes usable at phase 4 (enumeration + streaming).
