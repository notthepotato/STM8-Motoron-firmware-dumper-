/**
 * SWIM bit-bang driver for ESP32-S3 (M5 Cardputer).
 *
 * Ported from rumpeltux/esp-stlink (ESP8266), (C) 2017 Hagen Fritsch, GPLv3+.
 * Port keeps the same host-facing serial protocol so stm8flash's `espstlink`
 * backend talks to it unchanged.
 */
#ifndef SWIM_H
#define SWIM_H

#include <stdint.h>
#include <stddef.h>

// --- SWIM error codes (negative), matching the original firmware ---
#define SWIM_ERROR_READ_BIT_TIMEOUT    -1
#define SWIM_ERROR_INVALID_TARGET_ID   -2
#define SWIM_ERROR_PARITY              -3
#define SWIM_ERROR_NACK                -4
#define SWIM_ERROR_SYNC_TIMEOUT_1      -5
#define SWIM_ERROR_SYNC_TIMEOUT_2      -6

#ifdef __cplusplus
extern "C" {
#endif

void    swim_init(void);
int     swim_entry(void);                 // returns sync-pulse duration (cycles) or negative error
void    reset(int on);                    // 1=pull low, 0 or 0xFF=let go (the STM8's pull-up raises it)
int     srst(void);                       // SWIM soft reset command
int     rotf(const uint8_t *len_and_address_spec, uint8_t *dest);   // read-on-the-fly
int     wotf(const uint8_t *data);        // write-on-the-fly
void    generate_len_and_address_spec(uint8_t *dest, size_t len, uint32_t address);

#ifdef __cplusplus
}
#endif

#endif  // SWIM_H
