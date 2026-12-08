/*
 * node_firmware.cpp -- see node_firmware.h.
 *
 * Not vendored; this node's own code (2026-12-07), from LCC_RPiPico_Booster's booster_firmware.cpp,
 * which came from LCC_RPiPico_CommandStation's callbacks_firmware.cpp and firmware_identity.cpp. What
 * differs from the Booster's: no track (its hold is NodeFirmware_hold()), no state kept across the
 * reboot, the board taken from BoardSettings.h, and the old handler's staging file cleared at boot.
 */

#include "node_firmware.h"
#include "BoardSettings.h"
#include "openlcb_user_config.h"           // NODE_SNIP_*, NODE_SOFTWARE_VERSION_STR

#include "Arduino.h"
#include <string.h>
#include <stdio.h>
#include <PicoOTA.h>
#include <LittleFS.h>

#include "src/openlcb/openlcb_application.h"
#include "src/openlcb/openlcb_defines.h"   // CONFIG_MEM_SPACE_FIRMWARE, PSI_FIRMWARE_UPGRADE
#include "hardware/regs/addressmap.h"      // XIP_BASE

// The hardware watchdog, where the node has it (node_watchdog.h): the pause before the reboot feeds it.
#if __has_include("node_watchdog.h")
#include "node_watchdog.h"
#define _FEED_WATCHDOG()  NodeWatchdog_feed()
#else
#define _FEED_WATCHDOG()
#endif

// The upgrade stages the new image in LittleFS, which exists only when the board's flash is split as
// Tools > Flash Size > "4MB (Sketch: 2MB, FS: 2MB)". The core hands that split to every compile as
// FS_START / FS_END. The Arduino IDE keeps the setting per sketch and has lost it before (the
// station, 2026-09-22 and 2026-10-13): a build without the filesystem stops here (§10.1).
#if !defined(FS_START) || !defined(FS_END)
#error "No flash layout from the core (FS_START/FS_END): build for the Raspberry Pi Pico 2 with the Arduino-Pico core"
#elif (FS_END - FS_START) < (2 * 1024 * 1024)
#error "Tools > Flash Size must be \"4MB (Sketch: 2MB, FS: 2MB)\": firmware upgrade through LCC stores the new image in that 2 MB filesystem"
#endif

// ---- The identity ---------------------------------------------------------------------------------

// The board, as ProjectConfig.h selects it ("node-v3.0"). A node built more than one way for the same
// board (Turntable's breakouts) defines NODE_FIRMWARE_BOARD itself, so one build's image is never
// flashed onto the other.
#if defined(NODE_FIRMWARE_BOARD)
#define _BOARD  NODE_FIRMWARE_BOARD
#else
#define _BOARD  "node-v" BOARD_HARDWARE_VERSION_STR
#endif

#if defined(PICO_CYW43_SUPPORTED)
#define _CHIP   "pico2w"
#else
#define _CHIP   "pico2"
#endif

#define _TAG_LEN      7                  // "LCCFW1|": the tag, its format version, the first separator
#define _MARKER_MAX   160

const char NodeFirmware_marker[] __attribute__((used)) =
    "LCCFW1|" NODE_SNIP_MANUFACTURER "|" NODE_SNIP_MODEL
    "|board=" _BOARD "|chip=" _CHIP
    "|hw=" BOARD_HARDWARE_VERSION_STR "|sw=" NODE_SOFTWARE_VERSION_STR "|built=" __DATE__ " " __TIME__;

typedef enum {
  _ID_NONE,                // no marker: not an image of this family
  _ID_OK,                  // for this board
  _ID_OTHER_PRODUCT,       // another manufacturer or model: another node's image
  _ID_OTHER_BOARD,         // this node for another board
  _ID_OTHER_CHIP           // a Pico 2 W image
} _id_t;

// The n-th '|'-separated part (0: the tag), into out. False if there are fewer parts.
static bool _part(const char *marker, int n, char *out, size_t size) {
  const char *p = marker;
  for (int i = 0; i < n; i++) {
    p = strchr(p, '|');
    if (!p) {
      return false;
    }
    p++;
  }
  size_t len = strcspn(p, "|");
  if (len >= size) {
    len = size - 1;
  }
  memcpy(out, p, len);
  out[len] = '\0';
  return true;
}

// The value of "|key=..." up to the next '|', into out. False if absent.
static bool _field(const char *marker, const char *key, char *out, size_t size) {
  char pattern[16];
  snprintf(pattern, sizeof(pattern), "|%s=", key);
  const char *p = strstr(marker, pattern);
  if (!p) {
    return false;
  }
  p += strlen(pattern);
  size_t len = strcspn(p, "|");
  if (len >= size) {
    len = size - 1;
  }
  memcpy(out, p, len);
  out[len] = '\0';
  return true;
}

static bool _well_formed(const char *text) {
  char value[48];
  return strncmp(text, NodeFirmware_marker, _TAG_LEN) == 0 && _part(text, 2, value, sizeof(value))
         && _field(text, "board", value, sizeof(value)) && _field(text, "chip", value, sizeof(value))
         && _field(text, "sw", value, sizeof(value));
}

static _id_t _check(const char *marker) {
  char theirs[48];
  char ours[48];
  if (!marker || !marker[0] || !_well_formed(marker)) {
    return _ID_NONE;
  }
  for (int n = 1; n <= 2; n++) {           // the manufacturer and the model
    _part(marker, n, theirs, sizeof(theirs));
    _part(NodeFirmware_marker, n, ours, sizeof(ours));
    if (strcmp(theirs, ours) != 0) {
      return _ID_OTHER_PRODUCT;
    }
  }
  _field(marker, "board", theirs, sizeof(theirs));
  _field(NodeFirmware_marker, "board", ours, sizeof(ours));
  if (strcmp(theirs, ours) != 0) {
    return _ID_OTHER_BOARD;
  }
  _field(marker, "chip", theirs, sizeof(theirs));
  _field(NodeFirmware_marker, "chip", ours, sizeof(ours));
  if (strcmp(theirs, ours) != 0) {
    return _ID_OTHER_CHIP;
  }
  return _ID_OK;
}

static const char *_id_text(_id_t id) {
  switch (id) {
    case _ID_OK:            return "for this board";
    case _ID_OTHER_PRODUCT: return "for another product (another node's image)";
    case _ID_OTHER_BOARD:   return "for another board (ProjectConfig.h's board, or a build option such as Turntable's breakout)";
    case _ID_OTHER_CHIP:    return "for a Pico 2 W";
    default:                return "missing its firmware identity (another product, or a build from before 2026-12-07)";
  }
}

// A scan of the image's bytes for its marker, fed in order as they arrive.
typedef struct {
  uint8_t matched;                       // bytes of the tag matched so far
  bool capturing;                        // inside a marker, after its tag
  uint8_t len;
  char text[_MARKER_MAX];
  bool found;
} _scan_t;

static void _scan(_scan_t *scan, const uint8_t *data, uint32_t len) {
  for (uint32_t i = 0; i < len && !scan->found; i++) {
    uint8_t c = data[i];
    if (scan->capturing) {
      if (c >= 32 && c <= 126 && scan->len < _MARKER_MAX - 1) {
        scan->text[scan->len++] = (char)c;
        continue;
      }
      scan->text[scan->len] = '\0';      // the end of a candidate: its 0, or something no marker holds
      scan->capturing = false;
      scan->len = 0;
      if (c == 0 && _well_formed(scan->text)) {
        scan->found = true;
        return;
      }
      continue;
    }
    if (c == (uint8_t)NodeFirmware_marker[scan->matched]) {
      if (++scan->matched == _TAG_LEN) {
        memcpy(scan->text, NodeFirmware_marker, _TAG_LEN);
        scan->len = _TAG_LEN;
        scan->capturing = true;
        scan->matched = 0;
      }
    } else {
      scan->matched = (c == (uint8_t)NodeFirmware_marker[0]) ? 1 : 0;
    }
  }
}

// CRC-32 (zlib's), to tell images apart: the .bin's and the running image's are the same.
static uint32_t _crc_table[256];
static bool _crc_table_ready = false;

static uint32_t _crc32(uint32_t crc, const uint8_t *data, uint32_t len) {
  if (!_crc_table_ready) {
    for (uint32_t n = 0; n < 256; n++) {
      uint32_t c = n;
      for (int k = 0; k < 8; k++) {
        c = (c & 1) ? 0xEDB88320UL ^ (c >> 1) : c >> 1;
      }
      _crc_table[n] = c;
    }
    _crc_table_ready = true;
  }
  crc = ~crc;
  for (uint32_t i = 0; i < len; i++) {
    crc = _crc_table[(crc ^ data[i]) & 0xFF] ^ (crc >> 8);
  }
  return ~crc;
}

// ---- What the boot found ----------------------------------------------------------------------------

static const char _IMAGE_FILE[] = "firmware.bin";
// The handler this module replaced staged its image here; a copy left in LittleFS is removed at boot.
static const char _OLD_IMAGE_FILE[] = "bootloader.bin";
extern "C" char __flash_binary_end;      // the end of this image in flash (the linker's memmap)

static node_parameters_t _parameters_without_upgrade;
static bool _offered = false;
static uint32_t _room = 0;
static uint32_t _image_size = 0;
static uint32_t _image_crc = 0;

const node_parameters_t *NodeFirmware_node_parameters(const node_parameters_t *full) {

  _image_size = (uint32_t)((uintptr_t)&__flash_binary_end - XIP_BASE);
  _image_crc = _crc32(0, (const uint8_t *)XIP_BASE, _image_size);   // about 50 ms, once
  uint32_t needed = _image_size + _image_size / 4;   // a new image may be somewhat larger than this one
  uint32_t available = 0;
  bool mounted = LittleFS.begin();       // formats a blank filesystem the first time
  if (mounted) {
    if (LittleFS.exists(_OLD_IMAGE_FILE)) {
      LittleFS.remove(_OLD_IMAGE_FILE);
      Serial.println("Firmware: removed the old handler's staged image (bootloader.bin)");
    }
    FSInfo info;
    if (LittleFS.info(info)) {
      available = (uint32_t)(info.totalBytes - info.usedBytes);
    }
    File old = LittleFS.open(_IMAGE_FILE, "r");   // a staged image left over is removed when the next starts
    if (old) {
      available += (uint32_t)old.size();
      old.close();
    }
    LittleFS.end();
  }
  _room = available;
  _offered = mounted && available >= needed;

  Serial.print("Firmware: ");
  Serial.println(NodeFirmware_marker);
  Serial.print("  this image: ");
  Serial.print(_image_size);
  Serial.print(" bytes, CRC-32 ");
  char crc_text[12];
  snprintf(crc_text, sizeof(crc_text), "%08lx", (unsigned long)_image_crc);
  Serial.println(crc_text);

  if (_offered) {
    Serial.print("Firmware upgrade through LCC: offered (");
    Serial.print(available / 1024);
    Serial.println(" KB free in LittleFS)");
    return full;
  }
  if (!mounted) {
    Serial.println("*** Firmware upgrade through LCC: NOT offered -- LittleFS did not mount (Tools > Flash Size?)");
  } else {
    Serial.print("*** Firmware upgrade through LCC: NOT offered -- ");
    Serial.print(available / 1024);
    Serial.print(" KB free in LittleFS, an image needs about ");
    Serial.print(needed / 1024);
    Serial.println(" KB");
  }
  _parameters_without_upgrade = *full;
  _parameters_without_upgrade.protocol_support &= ~(uint64_t)PSI_FIRMWARE_UPGRADE;
  _parameters_without_upgrade.address_space_firmware.present = false;
  _parameters_without_upgrade.configuration_options.low_address_space = CONFIG_MEM_SPACE_ACDI_USER_ACCESS;
  return &_parameters_without_upgrade;
}

// ---- The session ------------------------------------------------------------------------------------

#define _INACTIVITY_MS  30000UL

static bool _active = false;
static File _file;
static uint32_t _bytes = 0;
static bool _valid = false;
static uint32_t _last_activity_ms = 0;
static _scan_t _image_scan;
static uint32_t _crc = 0;
static openlcb_node_t *_node = NULL;
static bool _init_complete_pending = false;
static uint32_t _sessions = 0;
static uint32_t _refused = 0;

// Each write is placed by its address (the Booster, 2026-11-26). Appended in the order they came, a
// write JMRI sent twice (its reply lost on a busy bus) went in twice, and a datagram short a CAN frame
// went in short; either shifts everything after it. Found when the Booster's image H was refused on
// the layout as "missing its firmware identity" although the file holds it.
static uint32_t _resends = 0;            // writes for bytes already taken: answered OK, not written again
static uint32_t _misplaced_at = 0;       // the first write that was neither the next byte nor a resend
static uint32_t _misplaced_expected = 0;
static bool _misplaced = false;
static bool _have_base = false;          // the first write's address: the image's byte 0 (JMRI starts at 0)
static uint32_t _base = 0;

// The image's first bytes, for its format. The core's OTA loader writes the file to flash as it is
// (a .bin, or one gzipped), and a .uf2 or an .elf holds the identity marker too. Flashed, either
// leaves a board that does not run until it is loaded by USB.
static uint8_t _head[4];

static const char *_format_problem(void) {
  if (_bytes < sizeof(_head)) {
    return NULL;
  }
  if (_head[0] == 'U' && _head[1] == 'F' && _head[2] == '2' && _head[3] == '\n') {
    return "a .uf2 file (for the Pico's USB drive): send the .bin";
  }
  if (_head[0] == 0x7F && _head[1] == 'E' && _head[2] == 'L' && _head[3] == 'F') {
    return "an .elf file (the debugger's): send the .bin";
  }
  return NULL;
}

// The node's own hold (node_firmware.h). This default does nothing; callbacks.cpp may replace it.
__attribute__((weak)) void NodeFirmware_hold(bool held) {
  (void)held;
}

// Ends the session without an image: the file closed, the hold released.
static void _session_end(void) {
  if (_file) {
    _file.close();
  }
  LittleFS.end();
  if (_node) {
    _node->state.firmware_upgrade_active = false;
    _node = NULL;
  }
  _active = false;
  _valid = false;
  _init_complete_pending = false;
  NodeFirmware_hold(false);
}

static bool _session_begin(void) {

  if (_active) {
    Serial.println("Firmware upgrade: started again");
    if (_file) {
      _file.close();
    }
  } else {
    Serial.println("Firmware upgrade from JMRI: started");
    NodeFirmware_hold(true);
    _sessions++;
  }

  _active = true;
  _last_activity_ms = millis();
  _bytes = 0;
  _valid = true;                         // false on any write failure
  _resends = 0;
  _misplaced = false;
  _have_base = false;
  memset(&_image_scan, 0, sizeof(_image_scan));
  _crc = 0;

  if (!LittleFS.begin()) {
    Serial.println("Firmware upgrade: LittleFS.begin() FAILED -- no filesystem? (Tools > Flash Size \"4MB (Sketch: 2MB, FS: 2MB)\")");
    _session_end();
    return false;
  }
  if (LittleFS.exists(_IMAGE_FILE)) {
    LittleFS.remove(_IMAGE_FILE);
  }
  _file = LittleFS.open(_IMAGE_FILE, "a");
  if (!_file) {
    Serial.println("Firmware upgrade: the staging file would not open");
    _session_end();
    return false;
  }
  return true;
}

static bool _session_append(uint32_t address, const uint8_t *data, uint32_t len) {
  _last_activity_ms = millis();          // any attempt is JMRI still talking (NodeFirmware_run())
  if (!_active || !_file) {
    return false;
  }
  if (!_have_base) {
    _have_base = true;
    _base = address;
    if (address != 0) {
      Serial.print("Firmware upgrade: the image starts at address ");
      Serial.println(address);
    }
  }
  address -= _base;                      // from here on, the byte of the image
  if (address != _bytes) {
    if (address + len <= _bytes) {
      _resends++;                        // already taken: JMRI did not hear the reply and sent it again
      return true;
    }
    if (!_misplaced) {                   // a hole or an overlap: the image cannot be put together
      _misplaced = true;
      _misplaced_at = address;
      _misplaced_expected = _bytes;
      Serial.print("Firmware upgrade: a write at byte ");
      Serial.print(address);
      Serial.print(", where byte ");
      Serial.print(_bytes);
      Serial.println(" was next -- refusing the rest; JMRI should report the failure");
    }
    _valid = false;
    return false;
  }
  if (!_valid) {
    return false;                        // after a misplaced write, nothing more is taken
  }
  for (uint32_t i = 0; i < len && _bytes + i < sizeof(_head); i++) {
    _head[_bytes + i] = data[i];
  }
  if (_file.write(data, len) != len) {
    _valid = false;
    return false;
  }
  _bytes += len;
  _scan(&_image_scan, data, len);
  _crc = _crc32(_crc, data, len);
  return true;
}

// True: staged, the caller reboots. False: said why, ended the session.
static bool _session_commit(void) {

  if (!_active) {
    return false;
  }
  if (_file) {
    _file.close();
  }

  const char *marker = _image_scan.found ? _image_scan.text : NULL;
  _id_t id = _check(marker);
  const char *format = _format_problem();

  char crc_text[12];
  snprintf(crc_text, sizeof(crc_text), "%08lx", (unsigned long)_crc);

  if (!_valid || _bytes == 0 || id != _ID_OK || format) {
    Serial.print("Firmware upgrade: NOT applied -- ");
    if (format && _valid) {
      Serial.print("the file is ");
      Serial.println(format);
    } else if (!_valid || _bytes == 0) {
      Serial.println("the image did not arrive whole");
      if (_misplaced) {
        Serial.print("  the first misplaced write: at byte ");
        Serial.print(_misplaced_at);
        Serial.print(", where byte ");
        Serial.print(_misplaced_expected);
        Serial.println(" was next");
      }
    } else {
      Serial.print("the image is ");
      Serial.println(_id_text(id));
      if (marker) {
        Serial.print("  its identity: ");
        Serial.println(marker);
      }
      Serial.print("  this node:    ");
      Serial.println(NodeFirmware_marker);
    }
    Serial.print("  received ");
    Serial.print(_bytes);
    Serial.print(" bytes in order, CRC-32 ");
    Serial.print(crc_text);
    Serial.print("; writes sent again and skipped: ");
    Serial.println(_resends);
    if (LittleFS.exists(_IMAGE_FILE)) {
      LittleFS.remove(_IMAGE_FILE);
    }
    _refused++;
    Serial.println("Firmware upgrade: not rebooting; the node carries on");
    _session_end();
    return false;
  }

  Serial.print("Firmware upgrade: image received (");
  Serial.print(_bytes);
  Serial.print(" bytes, CRC-32 ");
  Serial.print(crc_text);
  Serial.print("; writes sent again and skipped: ");
  Serial.print(_resends);
  Serial.println(") -- staging it for the reboot");
  Serial.print("  ");
  Serial.println(marker);

  // PicoOTA's loader flashes it at the next boot, before this firmware runs again.
  picoOTA.begin();
  picoOTA.addFile(_IMAGE_FILE);
  picoOTA.commit();
  LittleFS.end();

  if (_node) {
    _node->state.firmware_upgrade_active = false;
    _node = NULL;
  }
  _active = false;                       // the hold stays: the reboot follows
  return true;
}

// ---- JMRI's Download Firmware -------------------------------------------------------------------

void NodeFirmware_freeze(openlcb_statemachine_info_t *statemachine_info, config_mem_operations_request_info_t *request_info) {

  if (request_info->space_info->address_space != CONFIG_MEM_SPACE_FIRMWARE) {
    return;                              // Freeze is per space: only ours is the firmware's
  }
  if (!_session_begin()) {
    return;                              // the writes that follow fail (no session)
  }
  _node = statemachine_info->openlcb_node;
  _node->state.firmware_upgrade_active = true;   // so the node says it is in Firmware Upgrade mode
  // "Ready to receive": if the library cannot take it now, NodeFirmware_run() tries again. Not a loop
  // here: since OpenLcbCLib 76957356 a send that cannot go now waits in a queue only loop() drains.
  _init_complete_pending = !OpenLcbApplication_send_initialization_event(_node);
}

void NodeFirmware_write(openlcb_statemachine_info_t *statemachine_info, config_mem_write_request_info_t *write_info, write_result_t write_result) {

  bool ok = _active && _session_append(write_info->address, write_info->write_buffer[0], write_info->bytes);
  write_result(statemachine_info, write_info, ok);   // the library sends Write Reply OK or Fail
}

void NodeFirmware_unfreeze(openlcb_statemachine_info_t *statemachine_info, config_mem_operations_request_info_t *request_info) {

  (void)statemachine_info;
  if (request_info->space_info->address_space != CONFIG_MEM_SPACE_FIRMWARE || !_active) {
    return;
  }
  if (_session_commit()) {
    Serial.println("Firmware upgrade: rebooting in 2 seconds...");
    for (int i = 0; i < 20; i++) {       // fed as it goes: 2 s is most of a 3 s watchdog
      delay(100);
      _FEED_WATCHDOG();
    }
    rp2040.reboot();
  }
}

void NodeFirmware_run(void) {

  if (!_active) {
    _init_complete_pending = false;
    return;
  }
  if (_init_complete_pending && _node && OpenLcbApplication_send_initialization_event(_node)) {
    _init_complete_pending = false;
  }
  if (millis() - _last_activity_ms < _INACTIVITY_MS) {
    return;
  }
  Serial.println("Firmware upgrade: nothing for 30 s -- abandoned; the node carries on");
  _session_end();
}

void NodeFirmware_print_status(void) {

  char crc_text[12];
  snprintf(crc_text, sizeof(crc_text), "%08lx", (unsigned long)_image_crc);
  Serial.print("Firmware: ");
  Serial.println(NodeFirmware_marker);
  Serial.print("  this image ");
  Serial.print(_image_size);
  Serial.print(" bytes, CRC-32 ");
  Serial.println(crc_text);
  Serial.print("  upgrade through LCC: ");
  Serial.print(_offered ? "offered" : "NOT offered");
  Serial.print(" (");
  Serial.print(_room / 1024);
  Serial.print(" KB free in LittleFS at boot); sessions since boot ");
  Serial.print(_sessions);
  Serial.print(", images refused ");
  Serial.println(_refused);
  if (_active) {
    Serial.print("  RUNNING: ");
    Serial.print(_bytes);
    Serial.print(" bytes so far, the last ");
    Serial.print((millis() - _last_activity_ms) / 1000UL);
    Serial.println(" s ago");
  }
}
