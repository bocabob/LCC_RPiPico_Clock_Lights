/*
 * node_firmware.h -- firmware upgrade over LCC: JMRI's OpenLCB "Download Firmware" (the Firmware
 * Upgrade protocol, Memory Configuration space 0xEF; LCC_NODE_STANDARD.md §10.1). Brought here
 * 2026-12-07 (LCC_RPiPico_Common/node_backport_plan.md Phase 2) from LCC_RPiPico_Booster's
 * booster_firmware.*, which came from LCC_RPiPico_CommandStation's callbacks_firmware.* and
 * firmware_identity.*: the same LittleFS + PicoOTA mechanism and the same checks, without the
 * Booster's track. Kept close to them, so they stay easy to compare.
 *
 *  - At boot, NodeFirmware_node_parameters() offers the upgrade (the protocol and space 0xEF) only
 *    when LittleFS mounts with room for an image (this one's size plus a quarter); otherwise the node
 *    is created from a copy of its parameters without them. It also removes the "bootloader.bin"
 *    that the handler this replaced left in LittleFS after each upgrade.
 *  - Freeze (space 0xEF) opens the staging file and calls NodeFirmware_hold(true). Each Write goes in
 *    at its address: the next byte is appended, a resend of bytes already taken is answered OK and
 *    skipped, and anything else refuses the image. Unfreeze checks the image: a .bin (a .uf2 or an
 *    .elf is refused), with this node's identity. Then it is staged with PicoOTA and the node
 *    reboots; the core's OTA loader flashes it before this firmware runs again.
 *  - The image must carry this family's identity marker for this product and this board:
 *      LCCFW1|Gamble|Fastclock & Lights|board=node-v3.0|chip=pico2|hw=3.0|sw=33.1|built=...
 *    So another node's image, or this node's built for another board, is never flashed. An image
 *    refused, or one that did not arrive whole: nothing is flashed, NodeFirmware_hold(false), and the
 *    node carries on as it was.
 *  - A session with no Write for 30 s ends itself (NodeFirmware_run()), the same way.
 *  - The node ID and the configuration live in the EEPROM: an upgrade leaves them.
 *
 * The image is the .bin of a build of this sketch (Sketch > Export Compiled Binary; arduino-cli leaves
 * it in its build folder), built for the same board in ProjectConfig.h, with Tools > Flash Size
 * "4MB (Sketch: 2MB, FS: 2MB)". Console: 'f'.
 */

#ifndef NODE_FIRMWARE_H
#define NODE_FIRMWARE_H

#include <stdint.h>
#include <stdbool.h>

#include "src/openlcb/openlcb_types.h"

// This firmware's identity marker (above). Kept in the image because the code reads it.
extern const char NodeFirmware_marker[];

// setup(), when the node is created: the parameters to create it with (the full ones, or a copy
// without the upgrade). Mounts LittleFS once to see its room; formats it the first time.
const node_parameters_t *NodeFirmware_node_parameters(const node_parameters_t *full);

// The openlcb_config_t callbacks (callbacks.cpp's Callbacks_freeze, _unfreeze and _write_firemware
// pass through to these).
void NodeFirmware_freeze(openlcb_statemachine_info_t *statemachine_info, config_mem_operations_request_info_t *request_info);
void NodeFirmware_unfreeze(openlcb_statemachine_info_t *statemachine_info, config_mem_operations_request_info_t *request_info);
void NodeFirmware_write(openlcb_statemachine_info_t *statemachine_info, config_mem_write_request_info_t *write_info, write_result_t write_result);

// loop(): the "ready" after Freeze if the first try was not taken, and the 30 s inactivity timeout.
void NodeFirmware_run(void);

// The console's 'f'.
void NodeFirmware_print_status(void);

// The node's own part: true when an upgrade starts (Freeze), false when one ends without a reboot
// (refused or abandoned). After an image is staged it stays held until the reboot. A node whose
// outputs must not change during an upgrade holds them here (the Booster holds its track off); the
// default, in node_firmware.cpp, does nothing. Define it in callbacks.cpp to replace it.
void NodeFirmware_hold(bool held);

#endif // NODE_FIRMWARE_H
