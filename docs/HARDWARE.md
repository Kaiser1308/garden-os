# Hardware specification — preliminary, not a wiring release

## Site and water path
Existing tap connected to available household water supply -> manual isolation valve -> suitable backflow protection for shared domestic supply -> filter -> distribution manifold -> two individually controlled NC valves -> root irrigation (durian) and low-pressure drip (vegetables). Central valves beside control enclosure, only water pipe routed to zones. Existing well pump remains manual. No tank access. Measure static/dynamic pressure and bucket flow at tap/emitters, tank usable volume and water reserve before choosing valves/pipe and daily limits. For gravity head, theoretical pressure ~0.098 bar/m, actual lower with flow. Prefer 12 V DC normally closed direct-acting zero differential valve with adequate flow and continuous-duty rating, or fail-close motorized ball valve if necessary; motor valve driver differs, do not assume any 2/3-wire model works like solenoid. Verify datasheet, flow and minimum differential, pressure, duty cycle. Manual isolation needed if valve jams. Backflow device selection depends on shared potable system; qualified installer to assess.

## Power/control
220 V household outlet -> isolated certified 12 V DC adapter indoors, dry; only low voltage outdoors. Proposed 12V 3A pending actual load, startup, voltage drop and fault load. Fuse and correctly rated cable. 12V -> buck LM2596 adjusted to 5V before connection -> ESP32 DevKit suitable 5V input and relay logic power. GPIO 3.3V only, no 5V/12V into GPIO. Verify relay input compatibility and reset-safe default, DC inductive contact rating. Power circuit per solenoid: +12V -> fuse -> NC latching STOP power interrupt -> COM relay -> NO -> valve positive; valve negative -> 12V return. Flyback diode across DC coil (cathode to +). Proper grounds/isolated interfaces per actual relay. Independent STOP cuts valve power but not controller; auxiliary contact informs firmware. Prevent automatic re-energizing when STOP is released, including stuck GPIO/relay; design/test a suitable rearm interlock. Manual water shutoff required for jammed valve. Hardware watchdog/independent duration cutout consider before unattended use. No mains wiring in wet area; qualified installer for mains.

## Proposed GPIO mapping (verify exact DevKit pinout)
| GPIO | Use |
|---|---|
| 25,26 | Valve A/B relay outputs (bench LEDs active HIGH) |
| 21,22 | RTC SDA/SCL |
| 32,33 | Zone buttons |
| 34 | STOP auxiliary input, external pull resistor required |
| 23 | Status LED with resistor |
| 27,19,18,17,16 | Candidate expansion; verify board conflicts |

Avoid strapping/flash pins; board-specific checks mandatory. Active-low relay may energize on reset; external bias/driver inhibit needed. RTC DS3231 on compatible 3.3V module, check I2C pullups and battery circuit (no charging nonrechargeable CR2032). RTC pin battery preserves time, not controller power. Check oscillator stop/invalid date before schedule. No connection of USB and another power source unless board supports it.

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
