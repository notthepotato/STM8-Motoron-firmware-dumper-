/**
 * SWIM bit-bang driver for ESP32-S3 (M5 Cardputer).
 *
 * Ported from rumpeltux/esp-stlink (ESP8266), (C) 2017 Hagen Fritsch, GPLv3+.
 * This file is therefore also GPLv3+.
 *
 * ----------------------------------------------------------------------------
 * PORTING NOTES (read before tuning):
 *
 * 1. Clock. The original counts CPU cycles at 80 MHz. The S3 runs at 240 MHz,
 *    so every cycle-based constant below is the original value x3. CPU MUST be
 *    locked at 240 MHz (we call setCpuFrequencyMhz(240) in setup) and power
 *    management / DFS must be OFF, or the timing drifts.
 *
 * 2. GPIO bitmask. The original hard-codes SWIM=GPIO4, and its bit comparisons
 *    literally compare the read result against that pin's mask (BIT4). Here SWIM
 *    is GPIO2, so "line is high" == SWIM_MASK (=4), exposed as SWIM_HIGH. Do not
 *    replace SWIM_HIGH with a literal 1.
 *
 * 3. The two constants most likely to need hand-tuning on real hardware are
 *    SHORT_PERIOD_LENGTH and SWIM_CLOCK — they absorb GPIO write latency, which
 *    differs between the ESP8266 and the S3. If swim_entry works but reads are
 *    flaky/parity-error, nudge these first. Put a logic analyzer on SWIM.
 * ----------------------------------------------------------------------------
 */

#include "swim.h"
#include <Arduino.h>
#include "soc/gpio_reg.h"
#include "esp_attr.h"

// ===================== Board wiring (M5 Cardputer Grove port) ================
// Grove HY2.0-4P:  Black=GND  Red=5V(DO NOT USE for logic)  Yellow=G2=GPIO2  White=G1=GPIO1
#define SWIM_GPIO 2
#define NRST_GPIO 1
#define SWIM_MASK (1u << SWIM_GPIO)
#define NRST_MASK (1u << NRST_GPIO)
#define SWIM_HIGH (SWIM_MASK)   // value READ_PIN returns when the SWIM line is high

// ===================== Fast GPIO (GPIO 0..31 bank) ==========================
#define GP_SET(mask)  REG_WRITE(GPIO_OUT_W1TS_REG, (mask))      // drive high
#define GP_CLR(mask)  REG_WRITE(GPIO_OUT_W1TC_REG, (mask))      // drive low
#define GP_OEN(mask)  REG_WRITE(GPIO_ENABLE_W1TS_REG, (mask))   // output enable
#define GP_ODIS(mask) REG_WRITE(GPIO_ENABLE_W1TC_REG, (mask))   // output disable -> input
#define READ_PIN(mask) (REG_READ(GPIO_IN_REG) & (mask))

#define SET_PIN_HIGH(mask) GP_SET(mask)
#define SET_PIN_LOW(mask)  GP_CLR(mask)
// Drive push-pull: set level first then enable the driver.
#define PIN_AS_OUTPUT(mask) do { GP_SET(mask); GP_OEN(mask); } while (0)
// Release to input; external 1k pull-up (plus the pad pull-up set in swim_init)
// holds the line high.
#define PIN_AS_INPUT(mask)  do { GP_ODIS(mask); } while (0)

// ===================== Timing (cycles @ 240 MHz) ============================
#define CPU_MHZ 240
#define MICROS_TO_CYCLES(x) ((uint32_t)(x) * CPU_MHZ)

// original 10 @80MHz -> 30 @240MHz. One SWIM "clock" unit (125 ns).
#define SWIM_CLOCK 30
// original 27 @80MHz -> 81 @240MHz. Low-pulse width that encodes a bit value.
#define SHORT_PERIOD_LENGTH 81
// Sample the incoming bit after 9 swim clocks.
#define BIT_HALF_TIME (9 * SWIM_CLOCK)
// A full SWIM bit cell is 22 swim clocks.
#define BIT_TOTAL_PERIOD_LENGTH (22 * SWIM_CLOCK)
// Small wall-clock gaps from the original, scaled x3.
#define BYTE_GAP   600   // was 200
#define SETTLE_GAP 120   // was 40
#define POST_SYNC  72    // was 24 (>=300 ns)

// Loop-iteration timeout for read_bit. Scaled x3 so the wall-clock wait matches.
static uint32_t TIMEOUT = 0x7FF * 3;

// Bit-position masks used for framing (NOT pin related).
#define BIT0 (1u << 0)
#define BIT3 (1u << 3)
#define BIT8 (1u << 8)

// How often one byte is sent again before giving up. Interrupts are off meanwhile, so without a limit
// a target that refuses everything would end in a watchdog reset.
#define MAX_NACKS 20

// ===================== Interrupts and cycle counter (Xtensa LX7) ============
#if defined(__XTENSA__)
#define RSIL(r)   __asm__ __volatile__("rsil %0,15 ; esync" : "=a"(r))
#define WSR_PS(w) __asm__ __volatile__("wsr %0,ps ; esync" ::"a"(w) : "memory")

static inline uint32_t enter_critical(void) {
  uint32_t state;
  RSIL(state);
  return state;
}
static inline void leave_critical(uint32_t state) { WSR_PS(state); }
static inline uint32_t IRAM_ATTR get_ccount(void) {
  uint32_t ccount;
  __asm__ __volatile__("rsr %0,ccount" : "=a"(ccount));
  return ccount;
}
#else   // the PC tests in test/host
#define enter_critical()  host_irq_off()
#define leave_critical(s) host_irq_restore(s)
#define get_ccount()      host_ccount()
#endif
static inline void IRAM_ATTR sync_ccount(uint32_t next) {
  // Subtract first, then look at the sign. Written as (int32_t)a - (int32_t)b < 0 the compiler may
  // turn it into a < b, which goes wrong every 9 seconds, when the counter passes 2^31: the wait
  // ends early, or lasts 9 seconds.
  while ((int32_t)(get_ccount() - next) < 0)
    ;
}

// ===================== Bit-level primitives (from the original) ===============
static inline void IRAM_ATTR finish_sync(uint32_t last) {
  sync_ccount(last + BIT_TOTAL_PERIOD_LENGTH - SHORT_PERIOD_LENGTH);
  SET_PIN_HIGH(SWIM_MASK);
}

static void IRAM_ATTR write_bit_sync(uint32_t next, uint32_t prev_bit,
                                     uint32_t current_bit) {
  if (!prev_bit) {
    sync_ccount(next - SHORT_PERIOD_LENGTH);
    SET_PIN_HIGH(SWIM_MASK);
  }
  sync_ccount(next);
  SET_PIN_LOW(SWIM_MASK);
  if (current_bit) {
    sync_ccount(next + SHORT_PERIOD_LENGTH);
    SET_PIN_HIGH(SWIM_MASK);
  }
}

static int IRAM_ATTR read_bit(uint32_t *start);

static int IRAM_ATTR write_byte(uint32_t *pnext, uint32_t data, uint32_t mask) {
  uint32_t parity = 0;
  uint32_t next = *pnext;
  next += BYTE_GAP;  // artificial gap; target doesn't mind, eases LA debugging
  while (mask) {
    uint32_t bit = data & mask;
    write_bit_sync(next, data & (mask << 1), bit);
    mask >>= 1;
    parity ^= !!bit;
    next += BIT_TOTAL_PERIOD_LENGTH;
  }
  write_bit_sync(next, data & 1, parity);
  finish_sync(next);
  PIN_AS_INPUT(SWIM_MASK);
  return read_bit(pnext);
}

static int IRAM_ATTR read_bit(uint32_t *start) {
  uint32_t timeout = TIMEOUT;
  while (READ_PIN(SWIM_MASK) && --timeout)
    ;
  if (!timeout) return SWIM_ERROR_READ_BIT_TIMEOUT;
  *start = get_ccount();
  sync_ccount(*start + BIT_HALF_TIME);
  return READ_PIN(SWIM_MASK);  // 0 (low) or SWIM_HIGH (high)
}

// Reads the bit after one that started at *start.
//
// A 0 keeps the line low for 20 of its 22 clocks, so the line has to be seen high before a low can
// mean "next bit". The original relied on the ESP8266 being slow enough to look only after the line
// had gone high. The S3 is quicker, and took the end of a 0 for the start of the next bit.
// The high part is only 250 ns. If it slips by unseen, carry on from where the bit should start.
static int IRAM_ATTR read_next_bit(uint32_t *start) {
  uint32_t due = *start + BIT_TOTAL_PERIOD_LENGTH;
  sync_ccount(*start + 17 * SWIM_CLOCK);
  while (!READ_PIN(SWIM_MASK)) {
    if ((int32_t)(get_ccount() - due) >= 0) {
      *start = due;
      sync_ccount(due + BIT_HALF_TIME);
      return READ_PIN(SWIM_MASK);
    }
  }
  return read_bit(start);
}

static int IRAM_ATTR read_byte(void) {
  uint32_t next;
  int status;
  if ((status = read_bit(&next)) != SWIM_HIGH)  // target always starts with a 1
    return status < 0 ? status : SWIM_ERROR_INVALID_TARGET_ID;
  uint32_t result = 0;
  uint32_t parity = 0;
  for (uint32_t i = 0; i < 9; i++) {
    int bit = read_next_bit(&next);
    if (bit == SWIM_ERROR_READ_BIT_TIMEOUT) return -(int)i - 20;  // mark which bit
    result = result << 1 | !!bit;
    parity ^= result;
  }
  next += BIT_TOTAL_PERIOD_LENGTH;
  sync_ccount(next - SWIM_CLOCK);  // the target may still be holding the line low; don't push against it
  PIN_AS_OUTPUT(SWIM_MASK);
  write_bit_sync(next, 1, !(parity & 1));
  finish_sync(next);
  PIN_AS_INPUT(SWIM_MASK);
  if (parity & 1) return SWIM_ERROR_PARITY;
  return result >> 1;
}

static int IRAM_ATTR send_command(uint32_t cmd, size_t len, const uint8_t *data) {
  PIN_AS_OUTPUT(SWIM_MASK);
  uint32_t next = get_ccount() + SETTLE_GAP;
  int status = write_byte(&next, cmd, BIT3);
  if (status != SWIM_HIGH) return status < 0 ? status : SWIM_ERROR_NACK;
  int nacks = 0;
  for (size_t i = 0; i < len;) {
    next += BIT_TOTAL_PERIOD_LENGTH;
    sync_ccount(next - SWIM_CLOCK);  // a NACK holds the line low until about here
    PIN_AS_OUTPUT(SWIM_MASK);
    int st = write_byte(&next, data[i], BIT8);
    if (st < 0) return st;
    if (st == SWIM_HIGH) { i++; nacks = 0; }           // ACK
    else if (++nacks > MAX_NACKS) return SWIM_ERROR_NACK;  // else NACK -> send it again
  }
  return 0;
}

// ===================== Public API ===========================================
void generate_len_and_address_spec(uint8_t *dest, size_t len, uint32_t addr) {
  dest[0] = len;
  dest[1] = addr >> 16;
  dest[2] = addr >> 8;
  dest[3] = addr;
}

int rotf(const uint8_t *len_and_address_spec, uint8_t *dest) {
  uint32_t state = enter_critical();
  int status = send_command(1, 4, len_and_address_spec);
  if (status < 0) { leave_critical(state); return status; }
  for (int i = 0; i < len_and_address_spec[0]; i++) {
    int result = read_byte();
    if (result < 0) { leave_critical(state); return result; }
    dest[i] = result;
  }
  leave_critical(state);
  return 0;
}

int wotf(const uint8_t *data) {
  uint32_t state = enter_critical();
  int result = send_command(2, 4 + data[0], data);
  leave_critical(state);
  return result;
}

int srst(void) {
  uint32_t state = enter_critical();
  int result = send_command(0, 0, NULL);
  leave_critical(state);
  return result;
}

int swim_entry(void) {
  PIN_AS_OUTPUT(SWIM_MASK);
  uint32_t counter = get_ccount();

  // Initial 16 us LOW.
  SET_PIN_LOW(SWIM_MASK);
  counter += MICROS_TO_CYCLES(16);
  sync_ccount(counter);

  // 4 pulses @1 kHz then 4 pulses @2 kHz (16 half-periods).
  for (int i = 0; i < 16; i++) {
    (i & 1) ? SET_PIN_LOW(SWIM_MASK) : SET_PIN_HIGH(SWIM_MASK);
    for (int j = 0; j < 50; j++) {
      counter += (i < 8 ? MICROS_TO_CYCLES(10) : MICROS_TO_CYCLES(5));
      sync_ccount(counter);
    }
  }

  // Fast part: no interrupts from here.
  uint32_t state = enter_critical();
  SET_PIN_HIGH(SWIM_MASK);
  PIN_AS_INPUT(SWIM_MASK);

  // Device should pull low within ~10 us.
  uint32_t timeout = MICROS_TO_CYCLES(30) / 6;
  while (READ_PIN(SWIM_MASK) && --timeout)
    ;
  counter = get_ccount();
  if (!timeout) { leave_critical(state); return SWIM_ERROR_SYNC_TIMEOUT_1; }

  // Sync bit: device holds low for 128 target-cycles (~16 us). Used as a
  // sanity check that the right device answered.
  timeout = MICROS_TO_CYCLES(30) / 6;
  while (!READ_PIN(SWIM_MASK) && --timeout)
    ;
  int duration = get_ccount() - counter;
  if (!timeout) { leave_critical(state); return SWIM_ERROR_SYNC_TIMEOUT_2; }

  leave_critical(state);
  sync_ccount(counter + duration + POST_SYNC);  // wait >=300 ns
  return duration;
}

// NRST is open drain: pulled low, or let go so that the STM8's own pull-up raises it. The STM8 pulls
// this pin low itself when it resets, so it must never be driven high.
void reset(int on) {
  (on && on != 0xFF) ? SET_PIN_LOW(NRST_MASK) : SET_PIN_HIGH(NRST_MASK);
}

void swim_init(void) {
  pinMode(SWIM_GPIO, INPUT_PULLUP);
  SET_PIN_HIGH(NRST_MASK);  // released before it becomes an output, so starting up doesn't reset the target
  pinMode(NRST_GPIO, OUTPUT_OPEN_DRAIN);
}
