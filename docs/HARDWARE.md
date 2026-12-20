# Hardware specification — preliminary, not a wiring release

## Site and water path
Existing tap connected to available household water supply -> manual isolation valve -> suitable backflow protection for shared domestic supply -> filter -> distribution manifold -> two individually controlled NC valves -> root irrigation (durian) and low-pressure drip (vegetables). Central valves beside control enclosure, only water pipe routed to zones. Existing well pump remains manual. No tank access. Measure static/dynamic pressure and bucket flow at tap/emitters, tank usable volume and water reserve before choosing valves/pipe and daily limits. For gravity head, theoretical pressure ~0.098 bar/m, actual lower with flow. Prefer 12 V DC normally closed direct-acting zero differential valve with adequate flow and continuous-duty rating, or fail-close motorized ball valve if necessary; motor valve driver differs, do not assume any 2/3-wire model works like solenoid. Verify datasheet, flow and minimum differential, pressure, duty cycle. Manual isolation needed if valve jams. Backflow device selection depends on shared potable system; qualified installer to assess.

## Power/control
Draft 12 V circuit with every wire, STOP rearm and an independent duration cutout: `VALVE_WIRING.md` (not built; it replaces the LM2596 with a fixed 5 V USB converter so the board never has two supplies).

220 V household outlet -> isolated certified 12 V DC adapter indoors, dry; only low voltage outdoors. Proposed 12V 3A pending actual load, startup, voltage drop and fault load. Fuse and correctly rated cable. 12V -> buck LM2596 adjusted to 5V before connection -> ESP32 DevKit suitable 5V input and relay logic power. GPIO 3.3V only, no 5V/12V into GPIO. Verify relay input compatibility and reset-safe default, DC inductive contact rating. Power circuit per solenoid: +12V -> fuse -> NC latching STOP power interrupt -> COM relay -> NO -> valve positive; valve negative -> 12V return. Flyback diode across DC coil (cathode to +). Proper grounds/isolated interfaces per actual relay. Independent STOP cuts valve power but not controller; auxiliary contact informs firmware. Prevent automatic re-energizing when STOP is released, including stuck GPIO/relay; design/test a suitable rearm interlock. Manual water shutoff required for jammed valve. Hardware watchdog/independent duration cutout consider before unattended use. No mains wiring in wet area; qualified installer for mains.

## STOP input polarity, rearm and independent cutout (design status)
**Polarity (owner decision, GPIO34).** Healthy = HIGH: the NC auxiliary contact of the latching STOP connects GPIO34 to 3V3, and an external 10k pull-down to GND holds the pin LOW otherwise (GPIO34 has no internal pull). STOP pressed, broken wire or lost 3V3 all read LOW = asserted, so every wiring fault fails closed. Assert is immediate on a single LOW sample; release needs 50 ms of continuous HIGH (kStopReleaseMs). The first sample at boot decides the initial state: the pin is configured before safety.begin(), and STOP held at boot starts latched. STOP needs no authentication and never resumes tasks.

**Watchdog.** If the hardware task watchdog is not armed, or a feed is rejected, the supervisor goes to Fault(Watchdog), outputs OFF and locked; clearFault is refused while the watchdog is unarmed. Timeout stays 5 s with panic reset; the chip boots LOCKED.

**Rearm (3 steps, nothing automatic).** (1) Mechanically release the latching STOP. (2) Serial `rearm`: refused with STOP_ACTIVE while STOP is still asserted and with OUTPUT_ACTIVE while the output pad readback is active; success only clears the latch and the system stays LOCKED. (3) Explicit `unlock`. Every boot requires this sequence because a reset loses the previous STOP history. Serial `clearfault` only clears a recoverable fault after STOP release, inactive readback, healthy budget, successful watchdog feed and durable save. It leaves the STOP latch unchanged. If storage, configuration, schedule or mutex initialization failed, or the fault lock was unreadable, repair the cause and boot successfully before clearing a saved fault. A valid saved lock alone is recoverable. The readback is the GPIO pad level (LED-only bench); it is NOT valve position or flow.

**Open items, honestly stated**
- Stuck-healthy input (contact welded closed, pin shorted to 3V3) cannot be detected in software; needs a second contact or a test pulse. Not built.
- Independent hardware duration cutout is a DESIGN proposal, NOT built or tested: a timer/supervisor IC drops the relay-driver enable after a maximum time regardless of the MCU, wired so an MCU reset also drops it (and re-arming it needs a deliberate action, not just power-up). Until it exists, a hung or misbehaving MCU/relay is not covered by an independent time limit; do not use unattended.
- Not measured: command-to-GPIO-OFF <= 100 ms under load. Host tests only prove "one poll pass"; kLoopStallMs = 1000 ms is larger than that target, so real measurement is required. LED bench only, with owner approval (issue #14).
- No physical valve activation is authorised; STOP polarity and rearm are verified in host tests and simulation only.

## Proposed GPIO mapping (verify exact DevKit pinout)
| GPIO | Use |
|---|---|
| 25,26 | Valve A/B relay outputs (bench LEDs active HIGH) |
| 21,22 | RTC SDA/SCL |
| 32,33 | Zone buttons |
| 34 | STOP auxiliary input (healthy = HIGH, external 10k pull-down required; see "STOP input polarity") |
| 23 | Status LED with resistor |
| 27,19,18,17,16 | Candidate expansion; verify board conflicts |

Avoid strapping/flash pins; board-specific checks mandatory. Active-low relay may energize on reset; external bias/driver inhibit needed. RTC DS3231 on compatible 3.3V module, check I2C pullups and battery circuit (no charging nonrechargeable CR2032). RTC pin battery preserves time, not controller power. Firmware reads it at 0x68, 100 kHz, and refuses starts after an oscillator stop until the time is set again (serial `time`). Not run on a real module yet. No connection of USB and another power source unless board supports it.

## BOM estimate (VND, unverified market prices)
| Item | Qty | Est. each |
|---|---:|---:|
| ESP32-WROOM | 1 | Owned |
| 3.3V-compatible relay 2ch | 1 | 30,000 |
| RTC DS3231 | 1 | 35,000 |
| Adapter 12V 3A | 1 | 80,000 |
| Buck LM2596 | 1 | 20,000 |
| 12V NC valves | 2 | 90,000 |
| Filter | 1 | 70,000 |
| Manual valve/fittings | 1 | 50,000 |
| Pipe/emitters | 1 lot | 200,000 |
| Buttons | 2 | 10,000 |
| Latching STOP | 1 | 40,000 |
| LED/resistor | 1 lot | 10,000 |
| IP65 enclosure | 1 | 80,000 |
| Cable glands | 4 | 5,000 |
| Diodes, fuses, cables, terminals | 1 lot | 60,000 |

Total estimated 895,000 VND (excludes backflow protection, installation and possible additional safeguards). Prices not verified; do not purchase valves before measurements. IP65 enclosure appropriate with rated glands, shade, mounting above splash, cable strain relief, condensation/heat management. Expansion 4/8 channels only after mapping/power/fault checks and driver support (possible MCP23017 later). S3 reserved.

## Bench now
Follow SPRINT_01.md; two LEDs + 330 ohm each, USB only. Do not connect relay/valve/pump to alpha. Exact board and real wiring pending. Concept drawing from previous conversation is illustrative only and depicts a hand-operated pump inaccurately; actual pump is manually switched electrical pump, not confirmed hand pump. It is intentionally excluded from this handoff to prevent misinterpretation.
