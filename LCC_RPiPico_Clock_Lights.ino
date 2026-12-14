/** \copyright
 * Copyright (c) 2026, Jim Kueneman & Bob Gamble
 * All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions are met:
 *
 *  - Redistributions of source code must retain the above copyright notice,
 *    this list of conditions and the following disclaimer.
 *
 *  - Redistributions in binary form must reproduce the above copyright notice,
 *    this list of conditions and the following disclaimer in the documentation
 *    and/or other materials provided with the distribution.
 *
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
 * AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
 * IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
 * ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE
 * LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
 * CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
 * SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
 * INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
 * CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
 * ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
 * POSSIBILITY OF SUCH DAMAGE.
 *
 * \file RPiPico.ino
 *
 * This sketh will create a OpenLcb Node.  
 * See the BoardSettings.h file for pin assigments. Library dependencies are per include statements.
 *
 * @author Jim Kueneman, Bob Gamble
 * @date 7 Jan 2025 - 4 Mar 2026
 */

#include "Arduino.h"
#include <Wire.h>
#include <stdlib.h>
#include <LibPrintf.h>

#include "BoardSettings.h"

#include "callbacks.h"
#include "openlcb_user_config.h"
#include "config_mem_helper.h"
#include "NodeIdentity.h"
#include "node_firmware.h"
#include "node_watchdog.h"

#include "src/pico/rpi_pico_drivers.h"
#include "src/pico/rpi_pico_can_drivers.h"

#include "src/drivers/canbus/can_config.h"
#include "src/openlcb/openlcb_config.h"
#include "src/openlcb/openlcb_application.h"
#include "src/utilities/mustangpeak_endian_helper.h"
#include "src/openlcb/openlcb_application_broadcast_time.h"

#include "NPlights.h"
#include "ClockDisplay.h"

// Fallback used only until the protected NVM identity block is provisioned
// (see NodeIdentity.h / LCC_NODE_STANDARD.md §7.1). Provision a permanent ID
// with the 'N' serial command rather than relying on this for new boards.
#define NODE_ID_DEFAULT 0x050101019400      // 05 01 01 01 94 ** range assigned to Bob Gamble / Southern Piedmont

static const can_config_t can_config = {
    .transmit_raw_can_frame  = &RPiPicoCanDriver_transmit_raw_can_frame,
    .is_tx_buffer_clear      = &RPiPicoCanDriver_is_can_tx_buffer_clear,
    .lock_shared_resources   = &RPiPicoDrivers_lock_shared_resources,
    .unlock_shared_resources = &RPiPicoDrivers_unlock_shared_resources,
    .on_rx                   = &Callbacks_on_can_rx_callback,
    .on_tx                   = &Callbacks_on_can_tx_callback,
    .on_alias_change         = &Callbacks_alias_change_callback,
};

static const openlcb_config_t openlcb_config = {
    .lock_shared_resources           = &RPiPicoDrivers_lock_shared_resources,
    .unlock_shared_resources         = &RPiPicoDrivers_unlock_shared_resources,
    .config_mem_read                 = &ConfigMemHelper_config_mem_read,
    .config_mem_write                = &ConfigMemHelper_config_mem_write,
    .reboot                          = &RPiPicoDrivers_reboot,
    .factory_reset                   = &Callbacks_operations_request_factory_reset,
    .freeze                          = &Callbacks_freeze,
    .unfreeze                        = &Callbacks_unfreeze,
    .firmware_write                  = &Callbacks_write_firemware,
    .on_100ms_timer                  = &Callbacks_on_100ms_timer_callback,
    .on_login_complete               = &Callbacks_on_login_complete,
    .on_consumed_event_identified    = &Callbacks_on_consumed_event_identified,
    .on_consumed_event_pcer          = &Callbacks_on_consumed_event_pcer,
    .on_broadcast_time_changed       = &Callbacks_on_broadcast_time_time_changed,
};

// Factory-reset gesture: hold Blue + Gold buttons for 2s at boot to wipe and
// reinitialize configuration memory to CDI defaults. Does NOT touch the
// protected NVM identity region above CONFIG_MEM_SIZE (§7.1) — node ID
// survives this reset, same as it survives the 'r'/'i' serial commands.
// No-op if BLUE_BUTTON_PIN/GOLD_BUTTON_PIN are unavailable on this board's
// active breakout combo (shared with another function) — see NodeConfig.h.
void _check_factory_reset_gesture(void) {
#if defined(BLUE_BUTTON_PIN) && defined(GOLD_BUTTON_PIN)
  pinMode(BLUE_BUTTON_PIN, INPUT_PULLUP);
  pinMode(GOLD_BUTTON_PIN, INPUT_PULLUP);

  if (digitalRead(BLUE_BUTTON_PIN) != LOW || digitalRead(GOLD_BUTTON_PIN) != LOW) {
    return;  // not held — normal boot
  }

  Serial.println("Blue+Gold held at boot — hold 2s to wipe and reinitialize NVM (release to cancel)...");
  uint32_t startMs = millis();
  while (digitalRead(BLUE_BUTTON_PIN) == LOW && digitalRead(GOLD_BUTTON_PIN) == LOW) {
    if (millis() - startMs >= 2000) {
      Serial.println("Wiping configuration memory to factory defaults...");
      ConfigMemHelper_reset_config_mem();
      ConfigMemHelper_reset_and_write_default(OpenLcbUserConfig_node_id);
      NodeIdentity_write_eeprom_version(EEPROM_VERSION);  // this chip now matches the current layout
      Serial.println("NVM wiped and reinitialized. Continuing boot...");
      return;
    }
    delay(20);
  }
  Serial.println("Released early — factory reset cancelled.");
#endif
}

void _check_for_nvm_initialization(void) {

  Serial.println("Checking for initialized NVM");
  // LCC_NODE_STANDARD.md §7.1 (+12): the EEPROM_VERSION marker records which layout last wrote this
  // chip's defaults (backported from LCC_RPiPico_Booster, 2026-11-25). Defaults are (re)written when
  // the first byte of configuration memory is 0xFF (a fresh chip), or when the marker holds another
  // EEPROM_VERSION (the CDI/config_mem_t layout changed). A chip with a configuration but no marker
  // yet (written by firmware from before the marker) keeps its configuration: it is taken as this
  // version and marked, so the update that brings the marker does not wipe a working node's
  // settings. If that same update also changes the layout, send 'i' once for the new defaults.
  bool blank = ConfigMemHelper_is_config_mem_reset();
  uint8_t stored_version = NodeIdentity_read_eeprom_version();

  if (!blank && stored_version == 0xFF) {

    Serial.print("No EEPROM_VERSION marker yet: keeping the configuration, marked as version ");
    Serial.println(EEPROM_VERSION);
    NodeIdentity_write_eeprom_version(EEPROM_VERSION);

#if defined(EEPROM_VERSION_APPENDED_FROM)
  } else if (!blank && stored_version == EEPROM_VERSION_APPENDED_FROM) {

    // This version only appended settings (BoardSettings.h): the settings already on the chip stay, and
    // the new ones get their defaults. From LCC_RPiPico_Booster (node_backport_plan.md Phase 4).
    Serial.print("EEPROM_VERSION ");
    Serial.print(stored_version);
    Serial.print(" -> ");
    Serial.print(EEPROM_VERSION);
    Serial.print(": keeping the configuration; defaults written from address ");
    Serial.print(EEPROM_APPENDED_ADDR);
    Serial.println(" on (what this version added)");
    if (ConfigMemHelper_write_defaults_from(OpenLcbUserConfig_node_id, EEPROM_APPENDED_ADDR)) {
      NodeIdentity_write_eeprom_version(EEPROM_VERSION);
    } else {
      Serial.println("*** writing them failed: the marker is left as it was, so the next boot tries again");
    }
#endif

  } else if (blank || stored_version != EEPROM_VERSION) {

    if (!blank) {
      Serial.print("EEPROM_VERSION changed (stored=");
      Serial.print(stored_version);
      Serial.print(", firmware=");
      Serial.print(EEPROM_VERSION);
      Serial.println(") -- resetting configuration memory");
    }

    Serial.println("Initializing Configuration Memory to 0x00");
    ConfigMemHelper_clear_config_mem();
    Serial.println("Writing default values to the Configuration Memory");
    ConfigMemHelper_reset_and_write_default(OpenLcbUserConfig_node_id);
    NodeIdentity_write_eeprom_version(EEPROM_VERSION);
    Serial.println("Defaults set...");

  } else {

    Serial.println("Configuration Memory has been previously initialized");

  }

}

void _register_producers(void) {

  OpenLcbApplication_clear_producer_eventids(OpenLcbUserConfig_node_id);

}

void _register_consumers(void) {

  OpenLcbApplication_clear_consumer_eventids(OpenLcbUserConfig_node_id);

  OpenLcbApplication_register_consumer_eventid(OpenLcbUserConfig_node_id, swap_endian64(ConfigMemHelper_config_data.attributes.full_luminosity_on), ConfigMemHelper_config_data.consumer_status[0]);  // need to read the state from the NVM to know if it is on/off/unknown when registering the consumer event ID
  OpenLcbApplication_register_consumer_eventid(OpenLcbUserConfig_node_id, swap_endian64(ConfigMemHelper_config_data.attributes.low_luminosity_on), ConfigMemHelper_config_data.consumer_status[1]);

  for (int i = 0; i < 6; i++) {
     OpenLcbApplication_register_consumer_eventid(OpenLcbUserConfig_node_id, swap_endian64(ConfigMemHelper_config_data.controls.cntrl_group[i].turn_group_on), ConfigMemHelper_config_data.consumer_status[2]);
     OpenLcbApplication_register_consumer_eventid(OpenLcbUserConfig_node_id, swap_endian64(ConfigMemHelper_config_data.controls.cntrl_group[i].turn_group_off), ConfigMemHelper_config_data.consumer_status[3]);
  }

  for (int i = 0; i < 4; i++) {
     OpenLcbApplication_register_consumer_eventid(OpenLcbUserConfig_node_id, swap_endian64(ConfigMemHelper_config_data.strings.string[i].all_on), ConfigMemHelper_config_data.consumer_status[6]);
     OpenLcbApplication_register_consumer_eventid(OpenLcbUserConfig_node_id, swap_endian64(ConfigMemHelper_config_data.strings.string[i].all_off), ConfigMemHelper_config_data.consumer_status[7]);
     OpenLcbApplication_register_consumer_eventid(OpenLcbUserConfig_node_id, swap_endian64(ConfigMemHelper_config_data.strings.string[i].all_toggle), ConfigMemHelper_config_data.consumer_status[8]);
     OpenLcbApplication_register_consumer_eventid(OpenLcbUserConfig_node_id, swap_endian64(ConfigMemHelper_config_data.strings.string[i].effects_on), ConfigMemHelper_config_data.consumer_status[9]);
     OpenLcbApplication_register_consumer_eventid(OpenLcbUserConfig_node_id, swap_endian64(ConfigMemHelper_config_data.strings.string[i].effects_off), ConfigMemHelper_config_data.consumer_status[10]);
     OpenLcbApplication_register_consumer_eventid(OpenLcbUserConfig_node_id, swap_endian64(ConfigMemHelper_config_data.strings.string[i].effects_toggle), ConfigMemHelper_config_data.consumer_status[11]);
     OpenLcbApplication_register_consumer_eventid(OpenLcbUserConfig_node_id, swap_endian64(ConfigMemHelper_config_data.strings.string[i].dimmer_toggle), ConfigMemHelper_config_data.consumer_status[12]);
  }
  
}

bool node_initiated = false;

void setup() {
  // put your setup code here, to run once:

  pinMode(LED_BUILTIN, OUTPUT);
  
  Serial.begin(115200);
  uint32_t stimer = millis();
  while (!Serial && (millis() - stimer < 3000)) {   // wait for 3 secs for USB/serial connection to be established
    delay(100);
  }

  NodeWatchdog_print_boot_report();   // loudly, if the previous reset was the watchdog

  Serial.println("Can Statemachine init.....");
  
  RPiPicoCanDriver_setup();
  RPiPicoDriver_setup();

  CanConfig_initialize(&can_config);
  OpenLcbConfig_initialize(&openlcb_config);

  Callbacks_initialize();

  Serial.println("Creating Node.....");

  uint64_t node_id = NodeIdentity_read();
  if (node_id == 0) {
    Serial.println("*** Node identity not provisioned in protected NVM ***");
    Serial.println("Using built-in default ID for this boot. Provision a permanent ID with 'N<12-hex-digit-id>' then 'Y' to confirm.");
    node_id = NODE_ID_DEFAULT;
  }
  // The upgrade over LCC is offered only when LittleFS has room for an image (node_firmware.h).
  OpenLcbUserConfig_node_id = OpenLcbConfig_create_node(node_id, NodeFirmware_node_parameters(&OpenLcbUserConfig_node_parameters));
  // do this after initialization or the I2C will not be initialized

  _check_factory_reset_gesture();

  _check_for_nvm_initialization();

  // Read the NVM into the local data structures
  Serial.println("Loading NVM values into Config Mem data variable");
  ConfigMemHelper_read(OpenLcbUserConfig_node_id, &ConfigMemHelper_config_data);
  Serial.println("Data variable loaded and ready for use");
  
  initStringFlags();
  SetupPixels();
  InitialzePixels();  // TODO: JDK THIS CAUSED A HANG ON MY BOARD....

  setupDisplay();   // initialise RA8876 and draw blank clock screen

  // Now use the data found in the data structures to register the current event IDs
  // need to read states from NVM to know the state when registering the consumer event IDs
  _register_consumers();
  _register_producers();

  OpenLcbApplicationBroadcastTime_setup_consumer(OpenLcbUserConfig_node_id, BROADCAST_TIME_ID_DEFAULT_FAST_CLOCK); // initialize the fast clock

  node_initiated = true;
}


void setup1() {
  while (!node_initiated)
  {
    delay(1000);  /* wait */
    Serial.print(" . ");
  }
  
  Serial.println("Loop 1 started \n");
}

// The console's two wipes of the configuration (LCC_NODE_STANDARD.md §11, Rev 32): whole words,
// "erase" (to 0xFF: the boot then writes the CDI's defaults) and "clear" (to 0x00), each confirmed
// with 'Y' within 15 s; any other key cancels. Each ends with a reboot: CDI reads and writes go
// through the RAM copy (config_mem_helper.cpp), which a wipe leaves as it was, so without the reboot
// the node and JMRI went on showing the old settings, and a CDI write then landed alone in the wiped
// EEPROM. Until 2026-11-26 they were the single letters 'r' and 'c'; an 'r' typed for 't' wiped the
// Booster's settings on its layout. Neither touches the protected region above CONFIG_MEM_SIZE
// (node ID, EEPROM_VERSION marker).
typedef enum { _WIPE_NONE = 0, _WIPE_ERASE, _WIPE_CLEAR } _wipe_t;
#define _WIPE_CONFIRM_MS 15000UL
static _wipe_t _wipe_pending = _WIPE_NONE;
static uint32_t _wipe_asked_ms = 0;

// 'e' and 'c': the rest of the line must make the word "erase" or "clear".
static void _console_wipe_word(char first) {
  char buf[16];
  size_t n = Serial.readBytesUntil('\n', buf, sizeof(buf) - 1);
  while (n > 0 && (buf[n - 1] == '\r' || buf[n - 1] == ' ')) {
    n--;
  }
  buf[n] = '\0';
  bool erase = (first == 'e');
  if (strcmp(buf, erase ? "rase" : "lear") != 0) {
    Serial.println("The configuration's wipes are whole words, \"erase\" and \"clear\" ('h' for help). Nothing done.");
    return;
  }
  NodeIdentity_cancel_provision();   // one confirmation waits at a time
  _wipe_pending = erase ? _WIPE_ERASE : _WIPE_CLEAR;
  _wipe_asked_ms = millis();
  if (erase) {
    Serial.println("erase: every byte of the configuration to 0xFF, then a reboot, and the boot writes the CDI's defaults.");
    Serial.println("  The node name and every setting go. The node ID stays (the protected region).");
  } else {
    Serial.println("clear: every byte of the configuration to 0x00, then a reboot. The node then runs on zeros");
    Serial.println("  (no name, every setting and event 0) until 'i' writes the CDI's defaults. The node ID stays.");
  }
  Serial.println("  'Y' within 15 s to go ahead; any other key cancels.");
}

static void _console_wipe_confirmed(void) {
  _wipe_t which = _wipe_pending;
  _wipe_pending = _WIPE_NONE;
  if ((uint32_t)(millis() - _wipe_asked_ms) > _WIPE_CONFIRM_MS) {
    Serial.println("Too late: more than 15 s. Nothing done; type the word again.");
    return;
  }
  if (which == _WIPE_ERASE) {
    Serial.println("Setting NVM to 0xFF (factory fresh configuration)...");
    ConfigMemHelper_reset_config_mem();
  } else {
    Serial.println("Setting NVM to 0x00...");
    ConfigMemHelper_clear_config_mem();
  }
  Serial.println("COMPLETE. Rebooting...");
  Serial.flush();
  delay(100);
  rp2040.reboot();
}

// ==== Loop One for LCC processes ==========================
void loop() {

  NodeWatchdog_core0_tick();   // this loop's heartbeat, for the hardware watchdog (node_watchdog.h)

  if (Serial.available()) {

    char ch = (char)Serial.read();

    if (_wipe_pending != _WIPE_NONE && ch != 'Y' && ch != '\r' && ch != '\n') {
      _wipe_pending = _WIPE_NONE;
      Serial.println("Configuration wipe cancelled: nothing done");
    }

    switch (ch) {

      case 'h':
        Serial.println("'h': Help");
        Serial.println("'i': Resetting NVM to CDI default values");
        Serial.println("'erase': the configuration to 0xFF, then a reboot: the boot writes the CDI's defaults (confirm with 'Y')");
        Serial.println("'clear': the configuration to 0x00, then a reboot: zeros until 'i' (confirm with 'Y')");
        Serial.println("  Neither touches the node ID.");
        Serial.println("'p': Toggle Message Logging");
        Serial.println("'m': Toggle Config Mem read/write Logging");
        Serial.println("'t': Display current time");
        Serial.println("'q': Query current time");
        Serial.println("'f': Firmware: this image's identity and CRC, and the upgrade over LCC");
        Serial.println("'w': Watchdog: its state, and the longest turn of each loop since the last 'w'");
        Serial.println("'W0' / 'W1': stop loop() / loop1() on purpose, to test the watchdog (the board resets)");
        Serial.println("'N<12 hex digits>': Provision node identity, e.g. N05.01.01.01.94.37 or N050101019437 — confirm with 'Y'");
      break;
      case 'e':
      case 'c':
        _console_wipe_word(ch);   // "erase" or "clear", then 'Y' (above)
      break;
      case 'i':
        Serial.println("Resetting NVM to default values...");
        ConfigMemHelper_reset_and_write_default(OpenLcbUserConfig_node_id);  // reset all EEPROM to CDI defined defaults
        NodeIdentity_write_eeprom_version(EEPROM_VERSION);  // this chip now matches the current layout
        Serial.println("Resetting NVM to default values COMPLETE");
      break;
      case 'p':
        Serial.print("Toggling Message Logging...)");
        Serial.println();
        Callbacks_toggle_log_messages(); 
      break;
      case 'm':
        Serial.print("Toggling Config Mem Logging...");
        Serial.println();
        if (ConfigMemHelper_toggle_log_access()) {
          Serial.println("Logging Access");
        } else {
          Serial.println("Not Logging Access");
        }
      break;
      case 'f':
        NodeFirmware_print_status();
      break;
      case 'w':
        NodeWatchdog_print_status();
      break;
      case 'W': {   // 'W0' or 'W1'
        char which[4];
        size_t n = Serial.readBytesUntil('\n', which, sizeof(which) - 1);
        while (n > 0 && (which[n - 1] == '\r' || which[n - 1] == ' ')) {
          n--;
        }
        NodeWatchdog_hang((n == 1 && (which[0] == '0' || which[0] == '1')) ? (uint8_t)(which[0] - '0') : 2);
      }
      break;
      case 'q':
        OpenLcbApplicationBroadcastTime_send_query(OpenLcbUserConfig_node_id, BROADCAST_TIME_ID_DEFAULT_FAST_CLOCK);
      break;
      case 't': {
        broadcast_clock_state_t* clock = OpenLcbApplicationBroadcastTime_get_clock(BROADCAST_TIME_ID_DEFAULT_FAST_CLOCK);

        // clock->is_running = true;

        printf("Current time: %02d:%02d\n", clock->time.hour, clock->time.minute);
      }
      break;
      case 'N': {
        // The whole line, so nothing of it is left to run as other commands. The ID's 12 hex
        // digits may be split by dots, colons, dashes or spaces, as JMRI shows it: 05.01.01.01.94.1A.
        char line[48];
        size_t n = Serial.readBytesUntil('\n', line, sizeof(line));
        bool ok = n < sizeof(line);
        if (!ok) {
          while (Serial.available() && Serial.read() != '\n') {}   // the rest of a long line
        }
        uint64_t id = 0;
        int digits = 0;
        for (size_t i = 0; ok && i < n; i++) {
          const char c = line[i];
          if (c >= '0' && c <= '9') {
            id = (id << 4) | (uint64_t)(c - '0');
          } else if ((c | 0x20) >= 'a' && (c | 0x20) <= 'f') {
            id = (id << 4) | (uint64_t)((c | 0x20) - 'a' + 10);
          } else {
            ok = (c == '.' || c == ':' || c == '-' || c == ' ' || c == '\r');
            continue;
          }
          digits++;
        }
        if (!ok || digits != 12) {
          Serial.println("Usage: N<12 hex digits>, e.g. N05.01.01.01.94.37 or N050101019437");
        } else {
          NodeIdentity_begin_provision(id);
          // snprintf, not Serial.printf: LibPrintf.h makes printf a macro, printf_, which Serial lacks.
          char shown[18];
          snprintf(shown, sizeof(shown), "%02X.%02X.%02X.%02X.%02X.%02X",
                   (unsigned)(id >> 40) & 0xFF, (unsigned)(id >> 32) & 0xFF, (unsigned)(id >> 24) & 0xFF,
                   (unsigned)(id >> 16) & 0xFF, (unsigned)(id >> 8) & 0xFF, (unsigned)id & 0xFF);
          Serial.print("Confirm with 'Y' to write node ID ");
          Serial.println(shown);
        }
      }
      break;
      case 'Y':
        if (_wipe_pending != _WIPE_NONE) {
          _console_wipe_confirmed();   // reboots, unless too late
        } else if (NodeIdentity_provision_pending()) {
          if (NodeIdentity_confirm_provision()) {
            // Config memory (including the node-ID-based default event IDs
            // computed in config_mem_helper.cpp) was written using whatever
            // ID was active at the time — NODE_ID_DEFAULT if this is a fresh
            // board provisioned before its first boot's defaults were ever
            // written. Wipe to 0xFF (fresh) so _check_for_nvm_initialization()
            // rewrites the defaults next boot using the just-provisioned real
            // ID. Safe: the identity block itself lives in the protected NVM
            // region above CONFIG_MEM_SIZE, untouched by this reset.
            ConfigMemHelper_reset_config_mem();
            Serial.println("Node identity written. Rebooting to regenerate event IDs from the new node ID...");
            delay(100);
            rp2040.reboot();
          } else {
            Serial.println("Failed to write node identity.");
          }
        } else {
          Serial.println("Nothing is waiting for 'Y' (N<node ID>, erase, clear).");
        }
      break;
    };
  }

  RPiPicoCanDriver_process_receive();

  OpenLcbConfig_run();

  NodeFirmware_run();    // a firmware upgrade's "ready" retry and its 30 s timeout

  // Poll the fast clock's actual running state every iteration rather than
  // relying on the time-changed callback — that callback only fires while
  // the clock is ticking, so it never observes a Stop (see ClockDisplay.cpp).
  broadcast_clock_state_t* fast_clock = OpenLcbApplicationBroadcastTime_get_clock(BROADCAST_TIME_ID_DEFAULT_FAST_CLOCK);
  if (fast_clock) {
    updateClockRunningState(fast_clock->is_running);
  }

  processTouchDisplay();
}

// ==== Loop Two for node function processes ==========================
void loop1() {
  NodeWatchdog_core1_tick();   // this loop's heartbeat; feeds the hardware watchdog while loop() runs too
  ProcessPixels();
}