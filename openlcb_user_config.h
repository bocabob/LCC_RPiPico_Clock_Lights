/** @file openlcb_user_config.h
 *  @brief Project configuration for OpenLcbCLib -- Standard configurable node
 */

#ifndef __OPENLCB_USER_CONFIG__
#define __OPENLCB_USER_CONFIG__

#include "StandardVersion.h"

// SNIP software_version (LCC_NODE_STANDARD.md §7.3): the standard's revision, then this node's patch.
// Restart the patch at 1 with each new revision; CDI.xml's <softwareVersion> mirrors it.
#define NODE_SOFTWARE_VERSION_STR  LCC_NODE_STANDARD_REVISION_STR ".1"

// SNIP manufacturer and model: the SNIP block, CDI.xml's <identification> and the firmware image's
// identity marker (node_firmware.cpp) all say these.
#define NODE_SNIP_MANUFACTURER     "Gamble"
#define NODE_SNIP_MODEL            "Fastclock & Lights"

// =============================================================================
// Feature Flags
// =============================================================================

#define OPENLCB_COMPILE_EVENTS
#define OPENLCB_COMPILE_DATAGRAMS
#define OPENLCB_COMPILE_MEMORY_CONFIGURATION
#define OPENLCB_COMPILE_CONFIG_MEMORY
#define OPENLCB_COMPILE_BROADCAST_TIME
#define OPENLCB_COMPILE_FIRMWARE

// =============================================================================
// Transport -- since the 2026-12-07 re-vendor (upstream 76957356) the library
// asks for one explicitly
// =============================================================================

#define OPENLCB_COMPILE_CAN

// =============================================================================
// Core Message Buffer Pool
// =============================================================================
// The library uses a pool of message buffers of different sizes.  Tune these
// for your platform's available RAM.  The total number of buffers is the sum
// of all four types.  On 8-bit processors the total must not exceed 126.
//
//   BASIC    (16 bytes each)  -- most OpenLCB messages fit in this size
//   DATAGRAM (72 bytes each)  -- datagram protocol messages
//   SNIP     (256 bytes each) -- SNIP replies and Events with Payload
//   STREAM   (512 bytes each) -- stream data transfer (future use)

#define USER_DEFINED_BASIC_BUFFER_DEPTH              32
#define USER_DEFINED_DATAGRAM_BUFFER_DEPTH           4
#define USER_DEFINED_SNIP_BUFFER_DEPTH               4
#define USER_DEFINED_STREAM_BUFFER_DEPTH             1
// Tunes the maximum number of bytes in a single stream data frame.  Five static
// buffers of this size are allocated for the message dispatcher sibling response
// queue.  Values below 256 are accepted; the sibling dispatch buffers will be
// clamped to 256 (the SNIP payload size) automatically.
#define USER_DEFINED_STREAM_BUFFER_LEN               256    // ignored and overridden to 1 if OPENLCB_COMPILE_STREAM is not defined

// =============================================================================
// Virtual Node Allocation
// =============================================================================
// How many virtual nodes this device can host.  Most simple devices use 1.
// Train command stations may need more (one per locomotive being controlled).

#define USER_DEFINED_NODE_BUFFER_DEPTH               4

// =============================================================================
// Events (requires OPENLCB_COMPILE_EVENTS)
// =============================================================================
// Maximum number of produced/consumed events per node, and how many event ID
// ranges each node can handle.  Ranges are used by protocols like Train Search
// that work with contiguous blocks of event IDs.
// Range counts must be at least 1 for valid array sizing.

#define USER_DEFINED_PRODUCER_COUNT                  64
#define USER_DEFINED_PRODUCER_RANGE_COUNT            5
#define USER_DEFINED_CONSUMER_COUNT                  64
#define USER_DEFINED_CONSUMER_RANGE_COUNT            5

// =============================================================================
// Configuration Memory (requires OPENLCB_COMPILE_CONFIG_MEMORY)
// =============================================================================
// The two address values tell the SNIP protocol where in your node's
// configuration memory space the user-editable name and description strings
// begin.  The standard layout puts the user name at address 0 and the user
// description immediately after at byte 62:
//   63 = LEN_SNIP_USER_NAME_BUFFER (63)

// =============================================================================
// Train Protocol (requires OPENLCB_COMPILE_TRAIN)
// =============================================================================
// TRAIN_NODE_COUNT        -- max simultaneous train nodes (often equals
//                            NODE_BUFFER_DEPTH for a dedicated command station)
// MAX_LISTENERS_PER_TRAIN -- max consist members (listener slots) per train
// MAX_TRAIN_FUNCTIONS     -- number of DCC function outputs: 29 = F0 through F28

#define USER_DEFINED_TRAIN_NODE_COUNT                4
#define USER_DEFINED_MAX_LISTENERS_PER_TRAIN         6
#define USER_DEFINED_MAX_TRAIN_FUNCTIONS             29

// =============================================================================
// Listener Alias Verification (requires OPENLCB_COMPILE_TRAIN)
// =============================================================================
// LISTENER_PROBE_TICK_INTERVAL  -- how many 100ms ticks between prober calls
//                                  (1 = every 100ms, 2 = every 200ms, etc.)
// LISTENER_PROBE_INTERVAL_TICKS -- 100ms ticks between probes of the SAME entry
//                                  (250 = 25 seconds)
// LISTENER_VERIFY_TIMEOUT_TICKS -- 100ms ticks to wait for AMD reply before
//                                  declaring stale (30 = 3 seconds)

#define USER_DEFINED_LISTENER_PROBE_TICK_INTERVAL    1
#define USER_DEFINED_LISTENER_PROBE_INTERVAL_TICKS   250
#define USER_DEFINED_LISTENER_VERIFY_TIMEOUT_TICKS   30

// =============================================================================
// Application-defined node pointer (forward-declared to avoid circular include)
// =============================================================================

#ifdef __cplusplus
extern "C" {
#endif

extern const struct node_parameters_TAG OpenLcbUserConfig_node_parameters;

extern struct openlcb_node_TAG *OpenLcbUserConfig_node_id;

#ifdef __cplusplus
}
#endif

#endif /* __OPENLCB_USER_CONFIG__ */
