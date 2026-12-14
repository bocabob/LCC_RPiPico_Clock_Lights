# LCC_RPiPico_Clock_Lights

An OpenLCB (LCC) node running on a Raspberry Pi Pico / Pico 2 (v3.0 generic Node board)
that combines a fast clock display with NeoPixel lighting control:

- **Fast clock display** — receives the LCC broadcast fast clock and shows the current
  layout time on a 7″ 800×480 LT7381 (RA8876-compatible) display
- **NeoPixel lighting control** — controls up to four WS2811/WS2812 LED strings with
  per-pixel effects, group scheduling, and time-based on/off driven by the fast clock

This project is part of a family of node firmwares sharing a common platform — see
[`LCC_RPiPico_Common/LCC_NODE_STANDARD.md`](../LCC_RPiPico_Common/LCC_NODE_STANDARD.md)
for the cross-project conventions this README assumes, and
[`LCC_RPiPico_Common/CLAUDE.md`](../LCC_RPiPico_Common/CLAUDE.md) as the entry point for
Claude Code sessions working across the family.

**Authors:** Jim Kueneman, Bob Gamble
**Node ID range:** `05.01.01.01.94.xx` — assigned to Bob Gamble / Southern Piedmont

---

## Safety

This is a hobby project, not a certified product. It has had no FCC or other compliance testing,
it is not a toy, and it comes with no warranty ([LICENSE](LICENSE)). Build and run it at your own
risk.

- **Power:** use listed (UL or ETL) supplies, and fuse each supply's output for the wiring it
  feeds.
- **LCC bus power:** if the node feeds the bus, follow the bus power rules in the
  [Node Standard](https://github.com/bocabob/LCC_RPiPico_Common/blob/master/LCC_NODE_STANDARD.md): inject only from a 9–15 V supply that powers nothing else,
  never from a track, motor or LED supply.
- **USB is for the bench:** flashing and the serial console. A USB cable to a mains-powered PC
  ties the PC's ground to the node's, and through the LCC bus to the layout's, which can create a
  ground loop. On the layout, configure the node over the LCC bus.
- **LED strings draw real current:** up to about 60 mA per pixel at full white (WS2812-type).
  Size the LED supply, its wiring and anything that carries LED power, the board's connectors
  included, for the total. Feed long strings power at more than one point, and fuse the LED supply.
- **Do not leave it running unattended.**

---

## Features

- Fast clock display: LCC broadcast time shown centred on the 7″ screen via the native
  RA8876/LT7381 hardware font
- Four independent NeoPixel LED strings, up to 20 pixels each
- Per-pixel, per-channel (R/G/B) effect configuration: off, constant, blink, flicker
- Six independently controllable groups with LCC event-based on/off
- Per-group time-based scheduling driven by the LCC broadcast fast clock
- Two global luminosity levels (full / dim) controlled by LCC events
- String-level on/off/toggle and effects on/off/toggle via LCC events
- Per-string dimmer toggle
- Configuration stored in external I2C EEPROM (non-volatile, survives power cycles)
- Configuration accessible and editable via any standard LCC configuration tool (JMRI, etc.)
- **Protected node identity** — node ID survives config wipes/EEPROM_VERSION bumps;
  provisioned via the serial `N`/`Y` command pair (Node Standard §7.1)
- **Factory reset gesture** — hold Blue+Gold for 2s at boot to wipe config to CDI
  defaults without a serial connection (§7.2)
- **Firmware upgrade over LCC** (JMRI's "Download Firmware"). The new image is checked
  before anything is flashed: this product, this board, a `.bin`, every byte in its place
  (Node Standard §10.1). See [Firmware Upgrade](#firmware-upgrade) below.
- **Hardware watchdog** over both cores: a hung `loop()` or `loop1()` resets the board
  within 3 s, and the next boot says which loop stopped (§8.1)
- **Settings kept across appended settings**: a version that only adds settings at the end
  of the CDI keeps the configuration (§7.1)
- Serial monitor debug interface for NVM management and diagnostics
- Dual-core RP2040: Core 0 runs the LCC/CAN stack, Core 1 runs pixel processing

---

## Board Support

The active hardware target is the **v3.0 generic Node board** — see the Node Standard's
§4 (Board Versioning) for the full family history; v2.5–v2.95 board revisions remain
supported in `board_configs/` but v3.0 is current.

Edit [`ProjectConfig.h`](ProjectConfig.h) — the **single source of truth** for board and
display driver selection:

```cpp
#define LCC_BOARD_NODE_V30              // v3.0 board (current generic NODE board)
#define DISPLAY_DRIVER_RA8876_NATIVE    // native RA8876_RP2040 library (LT7381 / RA8876)
```

[`NodeConfig.h`](NodeConfig.h) maps the v3.0 physical connector pins to this project's
functional signal names (NeoPixel strings, display, touch) — pin assignments are
carried over unchanged from the v2.95 board header, since I/O-1 and I/O-2 pins 1–4 are
wired identically between the two revisions.

---

## Hardware — v3.0

| Component | Details |
|---|---|
| **MCU** | Raspberry Pi Pico / Pico 2, v3.0 generic Node carrier board |
| **CAN controller** | MCP2517/2518FD on SPI0 (gp0–4) — fixed-function on the Node board |
| **EEPROM** | 24LC256 (32 KB) on I2C1 (gp6/7), address `0x50` |
| **Display** | ER-TFTMC070-4 — 7″, 800×480, LT7381 controller (RA8876-compatible), native driver |
| **Touch controller** | XPT2046 resistive, shares SPI1 with the display (defined but not actively used — display is fast-clock output only) |
| **NeoPixel** | Up to 4 strings |

### Pin Assignments (v3.0)

| Signal | GPIO | Connector |
|---|---|---|
| CAN (MCP2517/18 SPI0) | gp0–4 | fixed |
| EEPROM I2C1 (SDA/SCL) | gp6/gp7 | fixed |
| Display SDI/CS/SCK/SDO (SPI1) | gp8/9/10/11 | I/O-1 pins 1–4 |
| Touch MISO/CS (XPT2046, SPI1 alternates) | gp12/13 | I/O-1 pins 7/8 |
| Display RST | gp14 | I/O-1 pin 9 |
| NeoPixel A–D | gp16/17/18/19 | I/O-2 pins 1–4 |
| Blue Button | gp5 | I/O-2 pin 10 |
| Gold Button | gp28 | I/O-3 pin 5 |

> **NeoPixel wiring best practices:** add a 1000 µF capacitor across the strip's + and
> − supply; place a 300–500 Ω resistor in series with each data line; use a
> logic-level converter on the data line when driving 5 V strips from the 3.3 V Pico.

See [`NodeConfig.h`](NodeConfig.h) for the authoritative mapping.

---

## LCC Node Identity

The node's LCC node ID is **not** a hardcoded `#define` — it lives in a protected NVM
region that survives config wipes and `EEPROM_VERSION` bumps (Node Standard §7.1). On
an unprovisioned board it falls back to a legacy default and prints a warning:

```cpp
#define NODE_ID_DEFAULT 0x050101019400   // fallback only — provision a real ID below
```

Provision (or re-provision) a node over serial, two-step with confirmation. Type the ID's 12 hex
digits as JMRI shows them, with dots, or together (`N050101019400`); colons, dashes or spaces
between them work too. Check the ID in the reply before you type `Y`:

```
N05.01.01.01.94.00   → node replies "Confirm with 'Y' to write node ID 05.01.01.01.94.00"
Y                    → node writes the identity block and reboots
```

---

## Dependencies

Install via the Arduino IDE Library Manager or manually:

| Library | Purpose |
|---|---|
| `ACAN2517` by Pierre Molinaro | MCP2517/2518 CAN transceiver driver |
| [`RA8876_RP2040`](https://github.com/wwatson4506/Ra8876LiteTeensy) | LT7381/RA8876 native display driver |
| [`NeoPixelBusLg`](https://github.com/Makuna/NeoPixelBus) by Makuna | NeoPixel control with luminance support |
| `I2C_eeprom` by Rob Tillaart | EEPROM read/write (`USE_TILLAART`) |
| `LibPrintf` | `printf()` support over Serial |
| `PicoOTA` | Over-the-air firmware update (Philhower core) |
| `LittleFS` | Flash filesystem for OTA image staging |
| `Wire`, `SPI` | Built into the Arduino core |

The OpenLCB stack (`src/openlcb/`, `src/drivers/canbus/`) is vendored as the
MustangPeak OpenLcbCLib, upstream `76957356` (taken 2026-12-07). Don't change it to suit this
node: do that in `callbacks.cpp` or the node's own code (Node Standard §10). The one exception
is a genuine error in the library. Its fix is kept minimal, marked in the code with a dated
comment, listed in an `upstream_fixes/README.md` ledger and sent upstream as a suggested fix.
This node has none yet. `src/pico/` is this node's own driver code, not the library's: the
CAN driver there follows §10.2.

> **Board package:** Use [Earle Philhower's RP2040 package](https://github.com/earlephilhower/arduino-pico#installation) — **not** the Mbed package.
> Board target: `rp2040:rp2040:rpipico2`

---

## Build Configuration

See [`sketch.yaml`](sketch.yaml) for the full settings arduino-cli uses. The Arduino IDE doesn't read that file, so set Flash Size and Optimize under **Tools** there:

- Flash Size: **4MB (Sketch: 2MB, FS: 2MB)**. Firmware upgrade over LCC stages the new image in
  that 2 MB filesystem; a build without it stops with an `#error` (§10.1)
- Optimization: `Small`
- C++ standard: `gnu++17`

The SNIP software version is `"<standard revision>.<patch>"` (§7.3), now **33.1**: Node
Standard Rev 33 (`StandardVersion.h`), patch 1 (`NODE_SOFTWARE_VERSION_STR` in
`openlcb_user_config.h`). `CDI.xml`'s `<softwareVersion>` must say the same.

---

## Firmware Upgrade

The node takes a new firmware image over LCC, through JMRI's OpenLCB "Download Firmware" tool
(Node Standard §10.1, `node_firmware.*`). The node ID and the configuration live in the EEPROM,
and an upgrade leaves them. The lights and the clock keep running while the image arrives.

- **The image** is the `.bin` of a build of this sketch, for the same board in `ProjectConfig.h`,
  with Flash Size "4MB (Sketch: 2MB, FS: 2MB)". In the Arduino IDE, Sketch > Export Compiled
  Binary writes it to the sketch's `build/` folder; arduino-cli leaves it in its build folder.
  It is about 1.1 MB, most of it the clock faces' pictures.
- **Checked before anything is flashed.** Every image carries an identity marker, for this
  build:
  `LCCFW1|Gamble|Fastclock & Lights|board=node-v3.0|chip=pico2|hw=3.0|sw=33.1|built=...`
  The image is refused, nothing is flashed, and the node says why on the console and carries on
  as it was, when:
  - it has no marker (another product, or a build from before the check), or its marker names
    another product, board or chip. The versions may differ either way;
  - it is a `.uf2` or an `.elf`;
  - a write left a hole or an overlap (a resend of bytes already taken is fine);
  - the session stopped: 30 s with no write ends it.
- **Offered only with room.** The node offers the upgrade only when LittleFS mounts with room
  for an image (this one's size plus a quarter). Otherwise it leaves the protocol out and says so
  at boot.
- **Which image runs.** The boot prints the marker and the CRC-32 of the running image, which
  equals the CRC-32 of the `.bin` that was loaded. Console `f` shows both, with the upgrade's
  state. To get a `.bin`'s CRC-32:

  ```
  py -c "import sys, zlib; print('%08x' % zlib.crc32(open(sys.argv[1], 'rb').read()))" LCC_RPiPico_Clock_Lights.ino.bin
  ```

---

## Configuration Memory (CDI)

Node configuration (string count, luminosity levels, effect frequency, group/string
event IDs, etc.) is stored in external EEPROM and described by [`CDI.xml`](CDI.xml).
Edit it with any LCC configuration tool (e.g. JMRI's PanelPro) over the LCC bus.

`CDI.xml` is the one source of the layout. Whenever it changes, regenerate both files made
from it with [`LCC_RPiPico_Common/cdi_to_c_array.py`](../LCC_RPiPico_Common/cdi_to_c_array.py)
(Node Standard §7):

```
py ../LCC_RPiPico_Common/cdi_to_c_array.py CDI.xml -o out.txt
py ../LCC_RPiPico_Common/cdi_to_c_array.py CDI.xml --layout -o cdi_layout.h
```

- `_cdi_data[]` in `openlcb_user_config.c`, the CDI the node serves: splice the byte rows
  from `out.txt` between `static const uint8_t _cdi_data[] = {` and `};`, keeping the blank
  line after the brace. Don't edit the array by hand.
- `cdi_layout.h`, written whole: where each segment and element of the CDI starts.
  `config_mem_helper.cpp` `static_assert`s `config_mem_t` against it, so a struct that no
  longer matches the CDI does not compile. The event states, which are not in the CDI, sit
  after it at `CDI_SPACE_253_END` (3700).

A change to the layout bumps `EEPROM_VERSION` in `BoardSettings.h`, and the next boot writes the
defaults over the configuration. A change that only appends settings at the end of the CDI can
keep it instead: see `EEPROM_VERSION_APPENDED_FROM` and `EEPROM_APPENDED_ADDR` there (§7.1).

The display's own two choices, the clock style and 12/24 h, are not in the CDI: they are set by
touch and kept in the chip's flash (the core's `EEPROM.h`).

### Consumed Events (registration order)

| Index | Event |
|---|---|
| 0 | Full luminosity on |
| 1 | Low luminosity on |
| 2–13 | Groups 0–5 on/off (pairs) |
| 14–41 | Strings 0–3 × 7 events (all-on, all-off, all-toggle, effects-on, effects-off, effects-toggle, dimmer-toggle) |

---

## LED Effects

Each LED lead (R, G, or B channel) is independently configured:

| Field | Description |
|---|---|
| `intensity` | Channel brightness (0–255) |
| `effect` | 0 = off, 1 = constant, 2 = blink, 3 = flicker |
| `cycles_on` | Effect cycles to stay on (blink/flicker) |
| `cycles_off` | Effect cycles to stay off (blink/flicker) |
| `starting_cycle` | Initial state for blink/flicker |
| `group` | Group number (0–5) that gates this channel |

Effect cycle period is set by `effect_cycle_frequency` in the Attributes segment
(default 100 ms).

---

## Serial CLI Commands

Connect at **115200 baud** (USB, on the bench). Commands common across the node family (Node Standard §11)
plus this project's own:

| Key | Action |
|---|---|
| `h` | Print help |
| `clear` | NVM to `0x00`, then a reboot. Typed whole, confirmed with `Y` within 15 s |
| `i` | Reset NVM to CDI default values |
| `erase` | Factory reset: NVM to `0xFF`, then a reboot that writes the CDI defaults. Typed whole, confirmed with `Y` within 15 s |
| `p` | Toggle LCC message logging |
| `m` | Toggle config memory read/write logging |
| `f` | Firmware: this image's identity marker and CRC-32, and the upgrade's state |
| `w` | Watchdog: its state, and the longest turn of each loop since the last `w` |
| `W0` / `W1` | Stop `loop()` / `loop1()` on purpose, to test the watchdog: the board resets within 3 s |
| `t` | Display current fast clock time |
| `q` | Send a fast clock query on the LCC bus |
| `N` | Provision/re-provision node identity: `N` and 12 hex digits, with or without dots — two-step, confirm with `Y` |

---

## Architecture

The Pico runs two cores (Node Standard §8 dual-core contract):

- **Core 0** (`setup()` / `loop()`): OpenLCB protocol stack, CAN comms, event handling,
  serial CLI, the display and touch
- **Core 1** (`setup1()` / `loop1()`): NeoPixel effect processing — never blocks on
  `delay()`, EEPROM I/O, or CAN traffic
- **Watchdog** (`node_watchdog.*`, §8.1): `loop1()` feeds the chip's hardware watchdog, and
  only while `loop()` is still turning. If either loop stops for 3 s
  (`NODE_WATCHDOG_TIMEOUT_MS`), the board resets, and the next boot says which loop stopped.
  Anything that stays in one turn for over a second calls `NodeWatchdog_feed()` as it goes, as
  the EEPROM accesses in `config_mem_helper.cpp` and the console's wipes do. A full redraw of
  the clock (a new style, 12/24 h) is estimated at well under a second; `w` measures it. If the display did not start,
  nothing is drawn: the display library waits 3-5 s per drawing call for a display that does
  not answer, longer than the watchdog allows.

Key modules:

| File | Role |
|---|---|
| `LCC_RPiPico_Clock_Lights.ino` | Entry point: `setup()`/`loop()` (LCC, Core 0), `loop1()` (pixels, Core 1) |
| `ProjectConfig.h` | Single switch: board macro + display driver macro |
| `BoardSettings.h` | Dispatches to the matching `board_configs/` header; NVM/storage sizing; global tuning constants |
| `NodeConfig.h` | Functional pin layer: NeoPixel strings, display geometry, touch pin mapping |
| `board_configs/BoardPins_Node_v30.h` | v3.0 physical pin topology (current) |
| `board_configs/BoardPins_Node_v25/26/27/28/295.h` | Earlier Node-family pin topology (still supported) |
| `ClockDisplay.h` / `.cpp` | Fast-clock rendering (`setupDisplay()`, `drawFastClock()`), touch; draws nothing if the display did not start |
| `DisplayDriver.h` / `.cpp` | `TT_Display` wrapper around `RA8876_RP2040` (LT7381-compatible) |
| `NPlights.h` / `.cpp` | NeoPixel state machine and effect processing |
| `callbacks.cpp` | OpenLCB event handlers, 100ms timer, CAN Rx/Tx, the firmware upgrade's callbacks (passed to `node_firmware.*`) — the only place consumers/producers are registered (Node Standard §10) |
| `node_firmware.h` / `.cpp` | Firmware upgrade over LCC: staging, the image checks, the identity marker, console `f` (§10.1) |
| `node_watchdog.h` / `.cpp` | Hardware watchdog over both loops, console `w`/`W0`/`W1` (§8.1) |
| `config_mem_helper.cpp` | EEPROM config storage; `config_mem_t` checked against `cdi_layout.h`; appended settings (§7.1) |
| `cdi_layout.h` | Generated from `CDI.xml` (`cdi_to_c_array.py --layout`): where each CDI segment and element starts |
| `StandardVersion.h` | The Node Standard revision this node follows (33), the first part of the SNIP software version |
| `NodeIdentity.h` / `.cpp` | Protected-NVM node identity block (Node Standard §7.1) |

---

## License

- **This project's own files** are under the BSD 2-Clause License, in [LICENSE](LICENSE).
- **Third-party code:** [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) lists every library in
  the firmware, vendored or linked at build time, with its license and notices.
  [licenses/](licenses/) holds the long license texts. Both go with every firmware image.
- The OpenLCB stack is Jim Kueneman's [OpenLcbCLib](https://github.com/JimKueneman/OpenLcbCLib),
  BSD-2-Clause.
- `nixie_images.h` and `pragotron_images.h` hold JMRI's Nixie and Pragotron clock digits,
  under JMRI's license: GPL-2.0 with a linking exception, in
  [licenses/JMRI-LICENSE.txt](licenses/JMRI-LICENSE.txt). THIRD_PARTY_NOTICES.md says more.
