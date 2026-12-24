// Connects the firmware's register accesses to the simulated STM8.
#include "Arduino.h"
#include "stm8_model.h"

Stm8Model stm8;
uint32_t  ccount_offset = 0;
int       irq_depth = 0;
uint64_t  irq_longest = 0;

static uint32_t out_ = 0, enable_ = 0, open_drain_ = 0;
static uint64_t irq_since = 0;

static void update_pins() {
  const uint32_t SWIM = 1u << 2, NRST = 1u << 1;
  stm8.host_drive((enable_ & SWIM) && !(out_ & SWIM), (enable_ & SWIM) && (out_ & SWIM) && !(open_drain_ & SWIM));
  stm8.nrst((enable_ & NRST) && !(out_ & NRST), (enable_ & NRST) && (out_ & NRST) && !(open_drain_ & NRST));
}

void REG_WRITE(int reg, uint32_t v) {
  stm8.now += stm8.write_cost;
  switch (reg) {
    case GPIO_OUT_W1TS_REG:    out_ |= v; break;
    case GPIO_OUT_W1TC_REG:    out_ &= ~v; break;
    case GPIO_ENABLE_W1TS_REG: enable_ |= v; break;
    case GPIO_ENABLE_W1TC_REG: enable_ &= ~v; break;
  }
  update_pins();
}
uint32_t REG_READ(int) {
  stm8.now += stm8.read_cost;
  return stm8.line_high() ? 1u << 2 : 0;
}
uint32_t host_ccount(void) { stm8.now += stm8.ccount_cost; return (uint32_t)stm8.now + ccount_offset; }
uint32_t host_irq_off(void) { if (!irq_depth++) irq_since = stm8.now; return 0; }
void host_irq_restore(uint32_t) {
  if (!--irq_depth && stm8.now - irq_since > irq_longest) irq_longest = stm8.now - irq_since;
}
void pinMode(int pin, int mode) {
  uint32_t m = 1u << pin;
  open_drain_ = mode == OUTPUT_OPEN_DRAIN ? open_drain_ | m : open_drain_ & ~m;
  enable_ = (mode == OUTPUT || mode == OUTPUT_OPEN_DRAIN) ? enable_ | m : enable_ & ~m;
  update_pins();
}
void delayMicroseconds(uint32_t us) { stm8.now += (uint64_t)us * 240; }
void delay(uint32_t ms) { delayMicroseconds(ms * 1000); }
