/*
 * node_watchdog.h -- the RP2350's hardware watchdog, for both cores. Brought here 2026-12-07
 * (LCC_RPiPico_Common/node_backport_plan.md Phase 3) from LCC_RPiPico_CommandStation's
 * callbacks_watchdog.*, with the Booster's feed for long jobs (booster_watchdog.*). Kept close to
 * them, so they stay easy to compare.
 *
 * The hazard: a hung loop. If loop() (Core 0: LCC, CAN, the console) stops, the node drops off the
 * bus and nothing can reach it. If loop1() (Core 1: the node's own work; here the pixel strings)
 * stops, its outputs freeze as they were while the node still answers on LCC. Either way the safe
 * thing is to reset the chip, and the boot that follows says so.
 *
 * How: each core counts the turns of its loop (a heartbeat). Core 1 feeds the watchdog, at most
 * every 100 ms, only when Core 0's heartbeat has moved since the last feed; that Core 1 runs the
 * feeding code is what shows Core 1 is running. So the chip resets NODE_WATCHDOG_TIMEOUT_MS
 * (BoardSettings.h, 3 s) after both cores were last seen running. The watchdog is armed when both
 * loops have started, never in setup(), and never disarmed.
 *
 * Work that stays in one turn longer than that feeds it as it goes (NodeWatchdog_feed()): every
 * direct EEPROM access in config_mem_helper.cpp pauses 10 ms, so the configuration's wipes (over
 * 5 s) and the defaults' write feed it per chunk; the firmware upgrade's 2 s pause before its
 * reboot feeds it too. The longest other absence is a USB serial write, which can block for up to a
 * second when the host stops reading.
 *
 * Each core also watches the other's heartbeat, only to leave a note for the boot report: when the
 * other core has not moved for a third of the timeout, it writes "core N stalled" into watchdog
 * scratch register 0 (registers 0-3 are the application's and survive the reset), and takes it
 * back if that core moves on. No note after a watchdog reset means the feeding core, Core 1,
 * stopped itself, or both did.
 *
 * A deliberate reboot (rp2040.reboot(): an LCC reboot request, a firmware upgrade, the console's
 * wipes, the node ID provisioning) is not a watchdog reset: the SDK marks its own watchdog timeouts
 * in scratch register 4, which watchdog_reboot() clears. A power-on, the reset button and an upload
 * are not either.
 *
 * Console:
 *   'w'    the state, and the longest turn of each loop since boot or the last 'w'
 *   'W0'   stops loop() (Core 0) on purpose: LCC and the console go silent
 *   'W1'   stops loop1() (Core 1) on purpose: the node's own work freezes
 * Either way the board should reset within about the timeout, and the boot reports it.
 */

#ifndef NODE_WATCHDOG_H
#define NODE_WATCHDOG_H

#include <stdbool.h>
#include <stdint.h>

// setup(): true when the previous reset was the watchdog timing out. Read before it is armed (both
// loops running), which overwrites what tells it.
bool NodeWatchdog_previous_reset_was_watchdog(void);

// setup(), after the banner: says so loudly if the previous reset was the watchdog, and which core.
void NodeWatchdog_print_boot_report(void);

// loop(): every turn, first thing. Counts Core 0's heartbeat and watches Core 1's.
void NodeWatchdog_core0_tick(void);

// loop1(): every turn, first thing. Counts Core 1's heartbeat, arms the watchdog once Core 0's loop
// runs, then feeds it while Core 0 keeps running.
void NodeWatchdog_core1_tick(void);

// Either core, for work that keeps one turn longer than the timeout, called as it goes: counts as a
// turn of this core's loop. Nothing more before the watchdog is armed.
void NodeWatchdog_feed(void);

// The console's 'w', and 'W0' / 'W1'. Stopping the console's own core does not return.
void NodeWatchdog_print_status(void);
void NodeWatchdog_hang(uint8_t core);

#endif  // NODE_WATCHDOG_H
