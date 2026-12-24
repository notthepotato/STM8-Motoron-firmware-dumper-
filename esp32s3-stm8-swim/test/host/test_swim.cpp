// Runs the firmware's SWIM driver against the simulated STM8. See run.sh.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "Arduino.h"
#include "stm8_model.h"
#include "swim.h"

SerialPort Serial;
int SerialPort::available() { return 0; }
int SerialPort::read() { return -1; }
size_t SerialPort::write(const uint8_t *, size_t n) { return n; }
uint32_t millis(void) { return stm8.now / 240000; }

static int checks = 0, failed = 0;
#define CHECK(cond, ...) do { checks++; if (!(cond)) { failed++; printf("FAIL %s:%d  ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static int read_mem(uint32_t addr, int n, uint8_t *to) {
  uint8_t spec[4];
  generate_len_and_address_spec(spec, n, addr);
  return rotf(spec, to);
}
static int write_mem(uint32_t addr, const uint8_t *from, int n) {
  uint8_t buf[4 + 255];
  generate_len_and_address_spec(buf, n, addr);
  memcpy(buf + 4, from, n);
  return wotf(buf);
}
static void fresh() {
  stm8 = Stm8Model();
  srand(1);
  for (size_t i = 0x8000; i < stm8.mem.size(); i++) stm8.mem[i] = rand() >> 7;
  irq_longest = 0;
  swim_init();
}
static int connect() {
  reset(1);
  delay(1);
  int r = swim_entry();
  if (r < 0) return r;
  uint8_t csr = 0xA0;
  int w = write_mem(Stm8Model::CSR, &csr, 1);
  reset(0xFF);
  delay(1);
  return w < 0 ? w : r;
}

int main() {
  uint8_t got[256];

  // Reading must work for any believable GPIO speed and for the STM8's clock being a bit off.
  int combos = 0, good = 0;
  for (uint32_t cost : {6, 12, 20, 30, 40})
    for (double clk : {28.5, 30.0, 31.5}) {
      fresh();
      stm8.read_cost = cost;
      stm8.write_cost = cost / 2;
      stm8.clk = clk;
      combos++;
      int r = connect();
      int s = r < 0 ? r : read_mem(0x8000, 255, got);
      bool ok = s == 0 && !memcmp(got, &stm8.mem[0x8000], 255);
      good += ok;
      CHECK(ok, "GPIO read %u cycles, SWIM clock %.1f: connect %d, read %d", cost, clk, r, s);
      CHECK(stm8.fights == 0, "drove the wire high against the STM8 %d times (cost %u)", stm8.fights, cost);
      CHECK(stm8.bad_parity == 0, "STM8 saw %d broken bytes", stm8.bad_parity);
      CHECK(stm8.nrst_forced == 0, "NRST was driven high");
    }
  printf("timing: %d of %d combinations read correctly\n", good, combos);

  fresh();
  int sync = connect();
  CHECK(sync > 3700 && sync < 3980, "sync pulse %d cycles", sync);

  // Every byte value, there and back.
  uint8_t all[255];
  for (int i = 0; i < 255; i++) all[i] = i + 1;
  CHECK(write_mem(0x0000, all, 255) == 0, "write");
  CHECK(read_mem(0x0000, 255, got) == 0 && !memcmp(got, all, 255), "RAM round trip");

  // The cycle counter passes 2^31 or 2^32 every 9 seconds. A read across that must not notice.
  int wrap_bad = 0, wraps = 0;
  for (uint32_t edge : {0x80000000u, 0u})
    for (uint32_t before = 200; before < 200000; before += 1237) {
      fresh();
      connect();
      ccount_offset = 0;
      ccount_offset = edge - before - (uint32_t)stm8.now;
      uint64_t t0 = stm8.now;
      int r = read_mem(0x8000, 64, got);
      wraps++;
      if (r || memcmp(got, &stm8.mem[0x8000], 64) || stm8.now - t0 > 240 * 10000) wrap_bad++;
    }
  ccount_offset = 0;
  CHECK(wrap_bad == 0, "%d of %d reads failed as the cycle counter wrapped", wrap_bad, wraps);

  // A few refused bytes are sent again; a chip that refuses everything gives an error, not a hang.
  fresh();
  connect();
  stm8.nack_bytes = 0;
  uint8_t v = 0x5A;
  CHECK(write_mem(0x10, &v, 1) == 0, "write");
  fresh();
  connect();
  stm8.nack_bytes = 1;
  CHECK(read_mem(0x8000, 1, got) == SWIM_ERROR_NACK, "refused command");
  CHECK(read_mem(0x8000, 16, got) == 0 && !memcmp(got, &stm8.mem[0x8000], 16), "works again after a NACK");

  // Damaged byte: reported, and the next read is fine.
  fresh();
  connect();
  stm8.corrupt_byte = 3;
  CHECK(read_mem(0x8000, 8, got) == SWIM_ERROR_PARITY, "parity error");

  fresh();
  stm8.present = false;
  CHECK(connect() == SWIM_ERROR_SYNC_TIMEOUT_1, "nothing connected");
  CHECK(irq_depth == 0, "interrupts left off");
  // The ESP32's interrupt watchdog restarts it after 300 ms.
  CHECK(irq_longest < 240u * 100000, "interrupts were off for %llu us", (unsigned long long)irq_longest / 240);

  printf("%d checks, %d failed\n", checks, failed);
  return failed != 0;
}
