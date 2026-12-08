/*
 * node_watchdog.cpp -- see node_watchdog.h.
 *
 * Not vendored; this node's own code (2026-12-07), from LCC_RPiPico_CommandStation's
 * callbacks_watchdog.cpp (two cores) and LCC_RPiPico_Booster's booster_watchdog.cpp (the feed). What
 * differs from the station's: the console is on Core 0 and prints with Serial; there is no track to
 * hold off after a watchdog reset; the watchdog is armed only once both loops have run a turn (a
 * feed from setup() does not count); and the longest turn of each loop is kept, for 'w'.
 */

#include "node_watchdog.h"
#include "BoardSettings.h"   // NODE_WATCHDOG_TIMEOUT_MS

#include "Arduino.h"

#include <hardware/timer.h>
#include <hardware/watchdog.h>
#include <hardware/structs/watchdog.h>

static_assert(NODE_WATCHDOG_TIMEOUT_MS == 0 || (NODE_WATCHDOG_TIMEOUT_MS >= 1500 && NODE_WATCHDOG_TIMEOUT_MS <= 8000),
              "NODE_WATCHDOG_TIMEOUT_MS: 0 (no watchdog) or 1500-8000 ms -- a USB serial write can stall a core for a second, and 8 s is the longest the RP2040 family allows");

#define _CHECK_PERIOD_US  25000UL                                               // how often each core looks at the other's heartbeat
#define _FEED_PERIOD_US   100000UL                                              // the feeding core feeds no more often than this
#define _NOTE_AFTER_US    ((uint32_t)NODE_WATCHDOG_TIMEOUT_MS * 1000UL / 3UL)   // a core away this long is noted as stalled

// Watchdog scratch register 0 holds the note "a core stalled" (registers 0-3 are the application's and
// survive the watchdog's reset; the SDK keeps 4-7). The upper half is a magic number, so a register that
// holds anything else -- a power-on, an old image -- never reads as a note. The station's values.
#define _NOTE_MAGIC       0xC5570000UL
#define _NOTE_MAGIC_MASK  0xFFFF0000UL
#define _NOTE_CORE0       0x1UL      // Core 0 had stopped (Core 1 writes this)
#define _NOTE_CORE1       0x2UL      // Core 1 had stopped (Core 0 writes this)

// ---- The heartbeats: each core writes its own, and only that one ---------------------------------
static volatile uint32_t _hb0 = 0;
static volatile uint32_t _hb1 = 0;
static volatile bool _loop_started[2] = { false, false };   // set by the ticks only, never by a feed
static volatile bool _hang_requested[2] = { false, false };

// ---- The longest turn of each loop (or between feeds): each core measures its own ------------------
static uint32_t _turn_start_us[2] = { 0, 0 };
static bool _turn_started[2] = { false, false };
static volatile uint32_t _longest_us[2] = { 0, 0 };
static volatile bool _longest_restart[2] = { false, false };   // 'w' asks, each core starts again

static void _measure(uint8_t core, uint32_t now) {
  if (!_loop_started[core]) {
    return;                              // a feed from setup() (the boot's EEPROM read) is not a turn
  }
  if (_longest_restart[core]) {
    _longest_restart[core] = false;
    _longest_us[core] = 0;
  } else if (_turn_started[core]) {
    uint32_t turn = now - _turn_start_us[core];
    if (turn > _longest_us[core]) {
      _longest_us[core] = turn;
    }
  }
  _turn_start_us[core] = now;
  _turn_started[core] = true;
}

// ---- The previous reset ------------------------------------------------------------------------
// Worked out from registers that nothing changes until the watchdog is armed, so the first call gives
// the answer for the whole boot.
static volatile bool _evaluated = false;
static bool _was_watchdog = false;      // the watchdog timed out (not a deliberate reboot, not a power-on)
static uint8_t _note_mask = 0;          // _NOTE_* bits the note held; 0 = no note

static void _evaluate(void) {
  if (_evaluated) {
    return;
  }
  uint32_t note = watchdog_hw->scratch[0];
  _was_watchdog = watchdog_caused_reboot() && watchdog_enable_caused_reboot();
  _note_mask = ((note & _NOTE_MAGIC_MASK) == _NOTE_MAGIC) ? (uint8_t)(note & (_NOTE_CORE0 | _NOTE_CORE1)) : 0;
  _evaluated = true;
}

bool NodeWatchdog_previous_reset_was_watchdog(void) {
  _evaluate();
  return _was_watchdog;
}

static void _print_which_core(void) {
  if (_note_mask & _NOTE_CORE0) {
    Serial.println("    Core 0 (loop(): LCC, CAN and the console) had stopped.");
  }
  if (_note_mask & _NOTE_CORE1) {
    Serial.println("    Core 1 (loop1(): the node's own work) had stopped.");
  }
  if (_note_mask == 0) {
    Serial.println("    No note was left about which core, so the one that feeds the watchdog (Core 1) stopped itself, or both did.");
  }
}

void NodeWatchdog_print_boot_report(void) {
  _evaluate();
  if (!_was_watchdog) {
    return;
  }
  Serial.println("*** THE PREVIOUS RESET WAS THE WATCHDOG: a core stopped running its loop for longer than it allows.");
  _print_which_core();
  Serial.println();
}

#if NODE_WATCHDOG_TIMEOUT_MS > 0

// ---- Core 1: feeds the watchdog while Core 0 keeps running ---------------------------------------
static volatile bool _armed = false;
static volatile uint32_t _last_feed_us = 0;
static volatile uint32_t _c0_last_progress_us = 0;   // Core 1's view of Core 0 (the status shows it)
static uint32_t _c1_last_check_us = 0;
static uint32_t _c1_seen_hb0 = 0;
static bool _c1_noted = false;                       // this core has written "core 0 stalled"

// ---- Core 0: only watches Core 1's heartbeat, for the note --------------------------------------
static uint32_t _c0_last_check_us = 0;
static uint32_t _c0_seen_hb1 = 0;
static uint32_t _c1_last_progress_us = 0;
static bool _c0_noted = false;                       // this core has written "core 1 stalled"

static void _arm(void) {
  // The previous reset's traces must be read before this overwrites them (watchdog_enable stamps
  // scratch register 4), and the note is taken away so the next reset does not read this one's.
  _evaluate();
  watchdog_hw->scratch[0] = 0;
  watchdog_enable(NODE_WATCHDOG_TIMEOUT_MS, true);
  _armed = true;
  Serial.print("Watchdog armed: both loops are running; the board resets if either stays away for ");
  Serial.print((uint32_t)NODE_WATCHDOG_TIMEOUT_MS);
  Serial.println(" ms ('w' shows its state)");
}

#endif  // NODE_WATCHDOG_TIMEOUT_MS > 0

// A turn of Core 0: its heartbeat, and a look at Core 1's.
static void _beat0(uint32_t now) {

  _hb0++;
  _measure(0, now);

#if NODE_WATCHDOG_TIMEOUT_MS > 0
  if ((uint32_t)(now - _c0_last_check_us) < _CHECK_PERIOD_US) {
    return;
  }
  _c0_last_check_us = now;
  if (!_loop_started[1]) {
    return;                              // Core 1 has not reached its loop yet
  }
  uint32_t h1 = _hb1;
  if (h1 != _c0_seen_hb1) {
    _c0_seen_hb1 = h1;
    _c1_last_progress_us = now;
    if (_c0_noted) {
      hw_clear_bits(&watchdog_hw->scratch[0], _NOTE_CORE1);   // it moved on: take the note back
      _c0_noted = false;
    }
    return;
  }
  if (!_c0_noted && (uint32_t)(now - _c1_last_progress_us) >= _NOTE_AFTER_US) {
    hw_set_bits(&watchdog_hw->scratch[0], _NOTE_MAGIC | _NOTE_CORE1);
    _c0_noted = true;
  }
#endif
}

// A turn of Core 1: its heartbeat, and the feed while Core 0 keeps running.
static void _beat1(uint32_t now) {

  _hb1++;
  _measure(1, now);

#if NODE_WATCHDOG_TIMEOUT_MS > 0
  if ((uint32_t)(now - _c1_last_check_us) < _CHECK_PERIOD_US) {
    return;
  }
  _c1_last_check_us = now;
  if (!_loop_started[0] || !_loop_started[1]) {
    return;                              // a loop has not started: nothing to judge, nothing to arm yet
  }
  uint32_t h0 = _hb0;
  if (h0 != _c1_seen_hb0) {
    // Core 0 has run since the last look, and this core is running: feed.
    _c1_seen_hb0 = h0;
    _c0_last_progress_us = now;
    if (_c1_noted) {
      hw_clear_bits(&watchdog_hw->scratch[0], _NOTE_CORE0);   // it moved on: take the note back
      _c1_noted = false;
    }
    if (!_armed) {
      _arm();
      _last_feed_us = now;
    } else if ((uint32_t)(now - _last_feed_us) >= _FEED_PERIOD_US) {
      watchdog_update();
      _last_feed_us = now;
    }
    return;
  }
  // Core 0 has not moved since the last look, so the watchdog is NOT fed. Once it has been away for a
  // while, leave a note saying which core it was: the reset comes in the time that is left.
  if (!_c1_noted && (uint32_t)(now - _c0_last_progress_us) >= _NOTE_AFTER_US) {
    hw_set_bits(&watchdog_hw->scratch[0], _NOTE_MAGIC | _NOTE_CORE0);
    _c1_noted = true;
  }
#endif
}

static void _stop_here(void) {
  for (;;) {
    tight_loop_contents();               // 'W0' / 'W1': this core's loop stops here, on purpose
  }
}

void NodeWatchdog_core0_tick(void) {
  if (_hang_requested[0]) {
    _stop_here();
  }
  _loop_started[0] = true;
  _beat0(time_us_32());
}

void NodeWatchdog_core1_tick(void) {
  if (_hang_requested[1]) {
    _stop_here();
  }
  _loop_started[1] = true;
  _beat1(time_us_32());
}

void NodeWatchdog_feed(void) {
  uint32_t now = time_us_32();
  if (get_core_num() == 0) {
    _beat0(now);                         // Core 1 sees the heartbeat move, and feeds
  } else {
    _beat1(now);
  }
}

static void _print_ms(uint32_t us) {
  Serial.print(us / 1000UL);
  Serial.print('.');
  Serial.print((us / 100UL) % 10UL);
  Serial.print(" ms");
}

void NodeWatchdog_print_status(void) {

  _evaluate();
  Serial.print("Watchdog: ");
#if NODE_WATCHDOG_TIMEOUT_MS > 0
  Serial.print(_armed ? "armed" : "not armed yet (it waits for both loops to run)");
  Serial.print(", timeout ");
  Serial.print((uint32_t)NODE_WATCHDOG_TIMEOUT_MS);
  Serial.print(" ms");
  if (_armed) {
    Serial.print("; ");
    Serial.print(watchdog_get_time_remaining_ms());
    Serial.print(" ms left if nothing feeds it (fed about every 100 ms)");
  }
  Serial.println();
#else
  Serial.println("OFF (NODE_WATCHDOG_TIMEOUT_MS is 0 in BoardSettings.h)");
#endif
  Serial.print("  heartbeats (turns of each loop): loop() ");
  Serial.print(_hb0);
  Serial.print(", loop1() ");
  Serial.println(_hb1);
  Serial.print("  longest turn since boot or the last 'w': loop() ");
  _print_ms(_longest_us[0]);
  Serial.print(", loop1() ");
  _print_ms(_longest_us[1]);
  Serial.println();
#if NODE_WATCHDOG_TIMEOUT_MS > 0
  if (_armed) {
    uint32_t now = time_us_32();
    Serial.print("  last feed ");
    Serial.print((uint32_t)(now - _last_feed_us) / 1000UL);
    Serial.print(" ms ago; loop() last seen running ");
    Serial.print((uint32_t)(now - _c0_last_progress_us) / 1000UL);
    Serial.println(" ms ago");
  }
#endif
  Serial.print("  previous reset: ");
  if (_was_watchdog) {
    Serial.println("THE WATCHDOG");
    _print_which_core();
  } else {
    Serial.println("not the watchdog (a power-on, the reset button, an upload or a deliberate reboot)");
  }
  Serial.println("  'W0' / 'W1' stop loop() / loop1() on purpose: the board should reset within about the timeout");

  _longest_restart[0] = true;            // each loop measures again from its next turn
  _longest_restart[1] = true;
}

void NodeWatchdog_hang(uint8_t core) {

  if (core > 1) {
    Serial.println("'W0' stops loop() (Core 0), 'W1' stops loop1() (Core 1). Nothing done.");
    return;
  }
#if NODE_WATCHDOG_TIMEOUT_MS > 0
  if (!_armed) {
    Serial.println("The watchdog is not armed yet: nothing would reset the board. Nothing done.");
    return;
  }
#else
  Serial.println("The watchdog is OFF (NODE_WATCHDOG_TIMEOUT_MS is 0): nothing would reset the board. Nothing done.");
  return;
#endif
  if (core == 0) {
    Serial.println("loop() (Core 0) stops NOW, on purpose: LCC, CAN and this console go silent.");
  } else {
    Serial.println("loop1() (Core 1) stops now, on purpose: the node's own work freezes as it is; LCC and this console keep running.");
  }
  Serial.println("The watchdog should reset the board within about its timeout, and the boot report says so.");
  Serial.flush();
  if (core == get_core_num()) {
    _stop_here();
  }
  _hang_requested[core] = true;          // the other core's next tick stops there
}
