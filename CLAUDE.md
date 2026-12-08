# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

See [../LCC_RPiPico_Common/LCC_NODE_STANDARD.md](../LCC_RPiPico_Common/LCC_NODE_STANDARD.md) for cross-project conventions (toolchain, board versioning, dual-core contract, CDI/EEPROM handling, naming). This file documents only what is specific to this node.

## Build Environment

- **Board family/revision**: Node board family — `LCC_BOARD_NODE_V30` (the generic v3.0 Node board) is current (`ProjectConfig.h`); v2.5–v2.95 supported
- **Node Standard revision**: 33 (`StandardVersion.h`); SNIP software version 33.1 (§7.3). `CDI.xml`'s `<softwareVersion>` mirrors it, so a new patch or revision changes both and regenerates `_cdi_data[]`
- **Display driver**: `DISPLAY_DRIVER_RA8876_NATIVE` (LT7381 7" 800×480, register-compatible with RA8876)
- Project-specific library: `RA8876_RP2040` (the display), beyond the family standard (`ACAN2517`, `I2C_eeprom`, `NeoPixelBus`, `Wire`); the firmware upgrade uses the core's `LittleFS` and `PicoOTA`
- Tools > Flash Size must be "4MB (Sketch: 2MB, FS: 2MB)": `node_firmware.cpp` stops the build otherwise (§10.1). The image is about 1.1 MB, most of it `nixie_images.h` and `pragotron_images.h`

## Architecture

This is an OpenLCB (LCC) node combining a fast-clock display (LCC broadcast time on a 7" 800×480 LT7381 display) with NeoPixel lighting control (up to four WS2811/WS2812 strings, per-pixel effects, group scheduling driven by the same fast clock).

### Key Module Responsibilities

| File | Role |
|---|---|
| [LCC_RPiPico_Clock_Lights.ino](LCC_RPiPico_Clock_Lights.ino) | Entry point, node init, consumer/producer registration, serial CLI |
| [ClockDisplay.cpp](ClockDisplay.cpp) | Renders fast-clock time to the display |
| [DisplayDriver.cpp](DisplayDriver.cpp) | Low-level display driver glue |
| [NPlights.cpp](NPlights.cpp) | NeoPixel string/group effects, scheduling, luminosity |
| [callbacks.cpp](callbacks.cpp) | OpenLCB event handlers (consumed/produced), fast clock receive, 100ms timer |
| [config_mem_helper.cpp](config_mem_helper.cpp) | I2C EEPROM config storage, CDI-driven memory map; `static_assert`s `config_mem_t` against `cdi_layout.h` |
| [cdi_layout.h](cdi_layout.h) | Generated from `CDI.xml` by `cdi_to_c_array.py --layout`; never edited by hand |
| [node_firmware.cpp](node_firmware.cpp) | Firmware upgrade over LCC (§10.1): image checks, identity marker, console `f` |
| [node_watchdog.cpp](node_watchdog.cpp) | Hardware watchdog over both loops (§8.1), console `w`/`W0`/`W1` |
| [src/pico/rpi_pico_can_drivers.cpp](src/pico/rpi_pico_can_drivers.cpp) | This node's CAN driver (§10.2), not vendored library code |
| [BoardSettings.h](BoardSettings.h) | All hardware pin and storage definitions |
| `nixie_images.h` / `pragotron_images.h` | Bitmap assets for alternate clock face styles |

### Key Data Flow

1. **Fast clock receive**: LCC broadcast fast-clock event → `callbacks.cpp` → `ClockDisplay.cpp` updates rendered time
2. **NeoPixel scheduling**: fast-clock time → `NPlights.cpp` group schedule check → on/off per group
3. **LCC lighting control**: consumed event (string/group on/off/toggle, luminosity) → `callbacks.cpp` → `NPlights.cpp`

### Important Implementation Notes

- Dual-core: Core 0 runs LCC/CAN stack and display; Core 1 runs NeoPixel pixel processing
- v2.95 board pairs NeoPixel on I/O-2 (gp16-19) with the LT7381 display + XPT2046 touch on I/O-1 (gp8-14) — see `board_configs/BoardPins_Node_v295.h` if/when added for this family
- Node ID range `05.01.01.01.94.xx` (Bob Gamble / Southern Piedmont)

**Protected NVM identity block** (standard §7.1) is implemented:
`NodeIdentity.h`/`.cpp` read/write a 12-byte block above `CONFIG_MEM_SIZE`
(now `32704`, down from `32768`, freeing 64 reserved bytes). On boot, if the
block isn't provisioned, the node falls back to the legacy hardcoded
`NODE_ID_DEFAULT` for that session and logs a warning — it does not halt.
Provision a permanent ID with the serial `'N<12 hex digits>'` + `'Y'` confirm
commands.

`LCC_BOARD_NODE_V30` (generic v3.0 Node board) is now selectable in
`ProjectConfig.h`.

**Shared with PixelLights.** `config_mem_helper.*`, `NodeIdentity.*`, `node_firmware.*`,
`node_watchdog.*`, `src/pico/` and the CDI's layout are PixelLights' (this node's CDI differs only
in the model name), so `cdi_layout.h` is the same file. A change to one node's copy belongs in
the other's too, unless it is about the display.

- **A `CDI.xml` change regenerates two files** with `cdi_to_c_array.py` (§7): `_cdi_data[]` in `openlcb_user_config.c` (splice the rows) and `cdi_layout.h` (written whole). Change `config_mem_t` to match: the `static_assert`s stop the build until struct and CDI agree. Bump `EEPROM_VERSION`; for a change that only appends settings at the end, `EEPROM_VERSION_APPENDED_FROM`/`EEPROM_APPENDED_ADDR` in `BoardSettings.h` keep the configuration (§7.1). The event states, not in the CDI, sit after it at `CDI_SPACE_253_END` (3700).
- **The watchdog resets the board 3 s after either loop stops.** The display runs in `loop()`, on Core 0. Anything new that stays in one turn of `loop()` or `loop1()` for over a second must call `NodeWatchdog_feed()` as it goes. Console `w` shows the longest turn of each loop. `ClockDisplay.cpp` draws nothing unless `tft.init()` succeeded (`_displayReady`): the RA8876 library's `check2dBusy()` polls a million times (3-5 s) per call when no display answers. A new drawing entry point needs the same check.
- **Firmware upgrade:** `NodeFirmware_hold()` is the default no-op here; the lights and the clock keep running during an upgrade. The image's identity marker comes from `NODE_SNIP_MANUFACTURER`/`NODE_SNIP_MODEL` (`openlcb_user_config.h`) and the board selection, so a build that changes either is refused over LCC by a node still running the build before it: load that one over USB.
- **Vendored OpenLcbCLib** (`src/openlcb/`, `src/drivers/canbus/`, upstream `76957356`): don't change it to suit this node; a genuine library error is the one exception, under §10's rules (minimal, marked, ledger in `upstream_fixes/README.md`, sent upstream when the user says so).
- Node-specific console commands (§11): `t` shows the fast clock's time, `q` sends a fast clock query.
