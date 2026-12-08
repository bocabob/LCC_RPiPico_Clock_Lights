#include <stdbool.h>
/** \copyright
 * Copyright (c) 2025, Jim Kueneman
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
 * \file rpi_pico_can_drivers.cpp
 *
 * This file in the interface between the OpenLcbCLib and the specific MCU/PC implementation
 * to read/write on the CAN bus.  A new supported MCU/PC will create a file that handles the
 * specifics then hook them into this file through #ifdefs
 *
 * @author Jim Kueneman
 * @date 31 Dec 2025
 */

#include "rpi_pico_can_drivers.h"

#include "../drivers/canbus/can_rx_statemachine.h"
#include "../drivers/canbus/can_types.h"
#include "../openlcb/openlcb_gridconnect.h"
#include "../utilities/mustangpeak_string_helper.h"

#ifdef ARDUINO_COMPATIBLE
// include any header files the Raspberry Pi Pico need to compile under Arduino/PlatformIO
#include "Arduino.h"
#include <ACAN2517.h>
#include <SPI.h>
#endif

// Uncomment to enable logging
//#define LOG_SETUP
//#define LOG_SUCCESSFUL_SETUP_PARAMETERS

// static const byte MCP2517_CS = 17;   // CS input of MCP2517
// static const byte MCP2517_INT = 20;  // INT output of MCP2517

// Create a ACAN2517 Object
static ACAN2517 can(MCP2517_CS, MCP2517_SPI, MCP2517_INT);

void RPiPicoCanDriver_setup(void) {

  // Initialize Raspberry Pi Pico CAN features

//--- Define alternate pins for SPI
  MCP2517_SPI.setMOSI (MCP2517_SDI) ;
  MCP2517_SPI.setMISO (MCP2517_SDO) ;
  MCP2517_SPI.setSCK (MCP2517_SCK) ;
//--- Begin SPI -- false (manual CS) so MCP2517_CS stays plain GPIO until ACAN2517 takes it
  MCP2517_SPI.begin(false);

//--- Pre-reset (2026-12-07, from LCC_RPiPico_Booster's driver, which took it from the CommandStation's):
//    the MCP2517/2518 keeps its power and its mode through a reset of the Pico alone -- an upload, or a
//    hardware watchdog reset. Left in Normal Mode, can.begin() times out waiting for Configuration Mode
//    and the node stays silent. The SPI reset instruction puts it in Configuration Mode first.
  pinMode(MCP2517_CS, OUTPUT);
  digitalWrite(MCP2517_CS, HIGH);
  MCP2517_SPI.beginTransaction(SPISettings(800000, MSBFIRST, SPI_MODE0));
  digitalWrite(MCP2517_CS, LOW);
  MCP2517_SPI.transfer16(0x0000);          // MCP2517FD/MCP2518FD SPI reset instruction
  digitalWrite(MCP2517_CS, HIGH);
  MCP2517_SPI.endTransaction();
  delay(10);

  // Setup for 125kHz
  ACAN2517Settings settings(ACAN2517Settings::OSC_40MHz, 125UL * 1000UL);

#ifndef LOG_SETUP
  const uint32_t beginError = can.begin(settings, [] {
    can.isr();
  });
  if (beginError != 0) {   // always said: a silent failure here looks like a quiet bus
    Serial.print("*** CAN: the MCP2518 did not start, ACAN2517 error 0x");
    Serial.println(beginError, HEX);
  }
#endif

#ifdef LOG_SETUP  // Uncomment the define above to enable
  const uint16_t errorCode = can.begin(settings, [] {
    can.isr();
  });
  Serial.print("\nerrorCode=");
  Serial.println(errorCode);
  if (errorCode == 0) {
#ifdef LOG_SUCCESSFUL_SETUP_PARAMETERS  // Uncomment the define above to enable
    Serial.print("\nBit Rate prescaler: ");
    Serial.println(settings.mBitRatePrescaler);
    Serial.print("Phase segment 1: ");
    Serial.println(settings.mPhaseSegment1);
    Serial.print("Phase segment 2: ");
    Serial.println(settings.mPhaseSegment2);
    Serial.print("SJW: ");
    Serial.println(settings.mSJW);
    Serial.print("Actual bit rate: ");
    Serial.print(settings.actualBitRate());
    Serial.println(" bit/s");
    Serial.print("Exact bit rate ? ");
    Serial.println(settings.exactBitRate() ? "yes" : "no");
    Serial.print("Sample point: ");
    Serial.print(settings.samplePointFromBitStart());
    Serial.println("%");
#endif
  } else {
    Serial.print("\n\nACAN ERROR: Configuration error 0x");
    Serial.println(errorCode, HEX);
  }
#endif
}

void RPiPicoCanDriver_process_receive(void) {

  can_msg_t can_msg;
  CANMessage frame;

  if (can.available()) {

    if (can.receive(frame)) {

      if (frame.ext) {  // Only Extended messages

        can_msg.state.allocated = true;
        can_msg.payload_count = frame.len;
        can_msg.identifier = frame.id;

        for (int i = 0; i < frame.len; i++) {

          can_msg.payload[i] = frame.data[i];
        }
  
        CanRxStatemachine_incoming_can_driver_callback(&can_msg);
     
      }
    }
  }
}

bool RPiPicoCanDriver_is_can_tx_buffer_clear(void) {

  // ACAN Library does not have a method to know if the buffer is full, I believe OpenLcbCLib will
  // function correctly if the Transmit fails as well.  This was just for a short cut if available.

  return true;
}

// A frame leaves only when another node acknowledges it. With none on the bus (no cable, or every
// other node off or rebooting), nothing leaves, the MCP2518's FIFO and the driver's buffer fill, and
// tryToSend() fails from then on. OpenLcbCLib (CanTxStatemachine_send_openlcb_message()) waits, without
// a limit, for the rest of a message whose first frame went out, so loop() stops for good (found on
// LCC_RPiPico_Booster's int_v1 with no LCC cable, 2026-11-17, where its watchdog then reset the board
// every 3 s; brought here 2026-12-07, node_backport_plan.md Phase 1). So the
// frames are dropped (reported as sent) until one is taken again, once nothing has gone for
// CAN_TX_STALL_MS and the MCP2518 says no node acknowledges (CiTREC: TXBP, error-passive, or TXBO,
// bus-off); or once nothing has gone for CAN_TX_GIVE_UP_MS whatever it says (a controller that never
// started). A busy bus drains in a few ms and keeps its error counter low, so it only waits. Nobody
// is there to hear the dropped frames; a node that joins later asks for what it needs.
#define CAN_TX_STALL_MS     100
#define CAN_TX_GIVE_UP_MS  1000   // well inside a 3 s hardware watchdog
#define CAN_TREC_TXBP      (1UL << 20)
#define CAN_TREC_TXBO      (1UL << 21)

static bool     _tx_dropping   = false;
static uint32_t _tx_fail_since = 0;     // millis() of the first failure in a run; 0: none
static uint32_t _tx_fail_last  = 0;     // millis() of the latest failure: a long gap starts a new run
static uint32_t _tx_dropped    = 0;

bool RPiPicoCanDriver_transmit_raw_can_frame(can_msg_t *msg) {

  CANMessage frame;

  frame.ext = true;
  frame.id = msg->identifier;
  frame.len = msg->payload_count;
  for (int i = 0; i < frame.len; i++) {

    frame.data[i] = msg->payload[i];
  }

  if (can.tryToSend(frame)) {

    if (_tx_dropping) {
      Serial.print("CAN: frames leaving again (");
      Serial.print(_tx_dropped);
      Serial.println(" dropped while no node took them)");
    }
    _tx_dropping = false;
    _tx_fail_since = 0;
    _tx_dropped = 0;
    return true;
  }

  if (!_tx_dropping) {

    uint32_t now = millis();
    if (_tx_fail_since == 0 || now - _tx_fail_last > CAN_TX_STALL_MS) {
      _tx_fail_since = now ? now : 1;   // a new run: the last try was long ago, so it says nothing
    }
    _tx_fail_last = now;
    uint32_t stalled = now - _tx_fail_since;
    if (stalled < CAN_TX_STALL_MS) {
      return false;   // the library tries again
    }
    if (stalled < CAN_TX_GIVE_UP_MS && (can.errorCounters() & (CAN_TREC_TXBP | CAN_TREC_TXBO)) == 0) {
      return false;   // stalled, but frames are acknowledged: a busy bus
    }
    _tx_dropping = true;
    Serial.print("CAN: nothing has left for ");
    Serial.print(stalled);
    Serial.println(" ms (no other node on the bus?): frames are dropped until one is taken");
  }

  _tx_dropped++;
  return true;
}

bool RPiPicoCanDriver_tx_dropping(void) {

  return _tx_dropping;
}

void RPiPicoCanDriver_pause_can_rx(void) {

  // Not required as the ACAN2517 library uses and interrupt to get the next message in the background and we access it from the mainloop
}

void RPiPicoCanDriver_resume_can_rx(void) {

  // Not required as the ACAN2517 library uses and interrupt to get the next message in the background and we access it from the mainloop
}
