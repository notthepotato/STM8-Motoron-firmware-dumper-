/**
 * esp-stlink-compatible STM8 SWIM programmer for the M5 Cardputer (ESP32-S3).
 *
 * Presents the same USB serial protocol as rumpeltux/esp-stlink, so the host
 * drives it with:   stm8flash -c espstlink -p <part> -s flash -r dump.bin
 *
 * Firmware protocol version reported: 0.2 (enables stm8flash's reset-before-
 * entry path). See serial-protocol.md in the original project.
 *
 * Bonus: send a single '?' in a serial terminal to run a SWIM self-test
 * (asserts reset, does SWIM entry, reports the sync result). stm8flash never
 * sends '?', so this does not interfere with normal operation.
 */

#include <Arduino.h>
#include "swim.h"

#define FW_VERSION_MAJOR 0
#define FW_VERSION_MINOR 2

#define CMD_SRST    0x00
#define CMD_ROTF    0x01
#define CMD_WOTF    0x02
#define CMD_RESET   0xFD
#define CMD_INIT    0xFE
#define CMD_VERSION 0xFF

// 1 cmd + 1 len + 3 addr + up to 255 data
static uint8_t cmd_buf[1 + 4 + 255];
static int cmd_idx = 0;

static void send_ack()        { Serial.write(cmd_buf[0]); }
static void send_error(int code) {
  code = -code;
  Serial.write((uint8_t)0xFF);
  Serial.write((uint8_t)(code >> 8));
  Serial.write((uint8_t)(code));
}

static const char *swim_err_name(int c) {
  switch (c) {
    case SWIM_ERROR_READ_BIT_TIMEOUT:  return "READ_BIT_TIMEOUT";
    case SWIM_ERROR_INVALID_TARGET_ID: return "INVALID_TARGET_ID";
    case SWIM_ERROR_PARITY:            return "PARITY";
    case SWIM_ERROR_NACK:              return "NACK";
    case SWIM_ERROR_SYNC_TIMEOUT_1:    return "SYNC_TIMEOUT_1 (no low pulse from target)";
    case SWIM_ERROR_SYNC_TIMEOUT_2:    return "SYNC_TIMEOUT_2 (no sync release from target)";
    default:                           return "error";
  }
}

static void self_test() {
  Serial.println();
  Serial.println(F("=== SWIM self-test ==="));
  reset(1);                 // NRST low (assert reset)
  delayMicroseconds(1000);
  int d = swim_entry();     // apply SWIM activation + read sync pulse
  reset(0xFF);              // release NRST to pull-up input
  if (d < 0) {
    Serial.printf("SWIM entry FAILED: %s (code %d)\r\n", swim_err_name(d), d);
    Serial.println(F("Check wiring: 1k pull-up from SWIM (Grove G2/GPIO2) to the"));
    Serial.println(F("STM8's 3V3, NRST on G1/GPIO1, common ground, target powered at 3.3V."));
  } else {
    Serial.printf("SWIM entry OK. sync = %d cycles (~%d us, expect ~16us)\r\n",
                  d, d / 240);
    Serial.println(F("Link is good. Now read the chip with dump.py (or stm8flash)."));
  }
  Serial.println(F("======================"));
}

static void handle_command() {
  int result = 0;
  send_ack();
  switch (cmd_buf[0]) {
    case CMD_SRST:
      result = srst();
      break;
    case CMD_ROTF:
      result = rotf(cmd_buf + 1, cmd_buf + 5);
      cmd_idx += cmd_buf[1];
      break;
    case CMD_WOTF:
      result = wotf(cmd_buf + 1);
      cmd_idx = 5;
      break;
    case CMD_INIT:
      result = swim_entry();
      // stm8flash expects 80 MHz cycles, as counted by the original, and warns about anything else.
      if (result > 0) result /= 3;
      cmd_buf[cmd_idx++] = result >> 8;
      cmd_buf[cmd_idx++] = result;
      break;
    case CMD_RESET:
      reset(cmd_buf[1]);
      cmd_idx = 1;
      break;
    case CMD_VERSION:
      cmd_buf[cmd_idx++] = FW_VERSION_MAJOR;
      cmd_buf[cmd_idx++] = FW_VERSION_MINOR;
      break;
    default:
      result = -1;
  }
  if (result < 0) {
    send_error(result);
  } else {
    cmd_buf[0] = 0;                       // success marker
    Serial.write(cmd_buf, cmd_idx);
  }
  cmd_idx = 0;
}

void setup() {
  setCpuFrequencyMhz(240);   // SWIM timing assumes a fixed 240 MHz clock
  swim_init();
  Serial.setRxBufferSize(1024);  // the longest command (260 bytes) doesn't fit the default 256
  Serial.begin(921600);          // baud is ignored over native USB CDC
  // No greeting here: it would wait in the USB buffer and stm8flash would take it for the answer to
  // its first command.
}

void loop() {
  // A program that was stopped halfway through a command must not spoil the next one's first.
  static uint32_t last_byte = 0;
  if (cmd_idx > 0 && !Serial.available() && millis() - last_byte > 500) cmd_idx = 0;

  while (Serial.available()) {
    uint8_t b = (uint8_t)Serial.read();
    last_byte = millis();

    // Interactive self-test trigger (not part of the binary protocol).
    if (cmd_idx == 0 && b == '?') { self_test(); continue; }

    cmd_buf[cmd_idx++] = b;

    // Wait until the full command (with its arguments) has arrived.
    if (cmd_buf[0] == CMD_ROTF  && cmd_idx < 5) continue;
    if (cmd_buf[0] == CMD_WOTF  && cmd_buf[1] != cmd_idx - 5) continue;
    if (cmd_buf[0] == CMD_RESET && cmd_idx < 2) continue;

    handle_command();
  }
}
