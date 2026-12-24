// A pretend STM8 on the other end of the SWIM wire, in simulated time.
//
// The firmware's own swim.cpp runs against this unchanged: every register access and every look at
// the cycle counter moves the clock on a little, and the model answers on the wire with the bit
// timing from ST's UM0470 (low speed: 22 clocks a bit, 2 low + 20 high = 1, 20 low + 2 high = 0).
#pragma once
#include <stdint.h>
#include <vector>

struct Stm8Model {
  // ---- knobs ----
  double   clk          = 30;   // CPU cycles per SWIM clock (30 = exactly 8 MHz seen from 240 MHz)
  uint32_t read_cost    = 20;   // CPU cycles a GPIO read takes
  uint32_t write_cost   = 10;   // ... a GPIO write
  uint32_t ccount_cost  = 3;    // ... one look at the cycle counter
  bool     present      = true; // false: nothing is wired up
  bool     rop          = false;// read-out protected: flash and EEPROM read as 0x71
  int      nack_bytes   = 0;    // refuse this many bytes (-1: all of them)
  int      corrupt_byte = -1;   // send this byte of a read with a wrong parity bit

  // ---- what happened ----
  int      fights       = 0;    // times the host drove the wire high while the STM8 held it low
  int      nrst_forced  = 0;    // times the host drove NRST high instead of letting it go
  int      bad_parity   = 0;    // bytes from the host with a wrong parity bit
  int      flash_writes = 0;    // writes to anything that isn't a RAM or debug register
  uint32_t resets       = 0;
  bool     in_reset     = false;
  bool     active       = false;

  std::vector<uint8_t> mem = std::vector<uint8_t>(0x30000, 0);
  uint64_t now = 0;             // CPU cycles

  // Called with the host's side of the wire: is it pulling low / pushing high?
  void host_drive(bool low, bool high) {
    if (high && target_low(now)) fights++;
    if (low == host_low_) return;
    host_low_ = low;
    low ? on_fall() : on_rise();
  }
  void nrst(bool low, bool high) {
    if (high) nrst_forced++;
    if (low && !in_reset) { resets++; active = false; state_ = IDLE; mem[CSR] = 0; mem[DM_CSR2] = 0; }
    in_reset = low;
  }
  bool line_high() { return !host_low_ && !target_low(now); }

  static const uint32_t CSR = 0x7F80, DM_CSR2 = 0x7F99;

 private:
  enum State { IDLE, ENTRY, COMMAND, ARGS, SEND } state_ = IDLE;
  struct Low { uint64_t from, to; };
  std::vector<Low> lows_;
  bool     host_low_ = false;
  uint64_t fall_ = 0;
  int      entry_edges_ = 0;
  uint32_t bits_ = 0;
  int      nbits_ = 0;
  int      cmd_ = 0;
  std::vector<uint8_t> args_;
  uint32_t left_ = 0, addr_ = 0;
  int      sent_ = 0;

  uint64_t cycles(double clocks) const { return (uint64_t)(clocks * clk + 0.5); }
  bool target_low(uint64_t t) {
    size_t keep = 0;
    bool low = false;
    for (Low &l : lows_) {
      if (t >= l.from && t < l.to) low = true;
      if (t < l.to) lows_[keep++] = l;
    }
    lows_.resize(keep);
    return low;
  }
  uint64_t send_bit(uint64_t at, bool one) {
    lows_.push_back({at, at + cycles(one ? 2 : 20)});
    return at + cycles(22);
  }

  void on_fall() {
    if (state_ != IDLE && state_ != ENTRY && now - fall_ > 240000 && state_ != COMMAND) idle();
    fall_ = now;
  }
  void idle() { state_ = active ? COMMAND : IDLE; bits_ = nbits_ = 0; args_.clear(); }

  void on_rise() {
    if (!present) return;
    uint64_t low = now - fall_;
    if (!active) return entry(low);
    bool bit = low < cycles(11);
    if (state_ == SEND) {                      // the host's ACK for a byte we sent
      if (bit) { addr_++; left_--; }
      if (left_) send_byte(fall_ + cycles(24)); else idle();
      return;
    }
    bits_ = bits_ << 1 | bit;
    nbits_++;
    if (state_ == COMMAND && nbits_ == 5) got_command();
    else if (state_ == ARGS && nbits_ == 10) got_byte();
  }

  void entry(uint64_t low) {                   // 16 us low, then 4 pulses at 1 kHz and 4 at 2 kHz
    double us = low / 240.0;
    if (entry_edges_ == 0 && us > 14 && us < 100) { entry_edges_ = 1; return; }
    if (entry_edges_ == 0) return;
    double want = entry_edges_ <= 4 ? 500 : 250;
    if (us < want * 0.9 || us > want * 1.1) { entry_edges_ = 0; return; }
    if (++entry_edges_ == 9) {
      entry_edges_ = 0;
      active = true;
      idle();
      uint64_t at = now + 240 * 5;
      lows_.push_back({at, at + cycles(128)});
    }
  }

  bool parity_ok(int n) {                      // n data bits followed by their parity
    return (__builtin_popcount(bits_ & ((1u << (n + 1)) - 1)) & 1) == 0;
  }
  void ack(bool yes) { send_bit(fall_ + cycles(23), yes); }

  void got_command() {
    bool ok = parity_ok(3) && !(bits_ & 0x10);
    if (!ok) bad_parity++;
    if (ok && refuse()) ok = false;
    cmd_ = bits_ >> 1 & 7;
    ack(ok);
    bits_ = nbits_ = 0;
    if (!ok) return;
    if (cmd_ == 1 || cmd_ == 2) { state_ = ARGS; args_.clear(); }
  }
  bool refuse() {
    if (nack_bytes < 0) return true;
    if (nack_bytes > 0) { nack_bytes--; return true; }
    return false;
  }
  void got_byte() {
    bool ok = parity_ok(8) && !(bits_ & 0x200);
    if (!ok) bad_parity++;
    if (ok && refuse()) ok = false;
    uint8_t b = bits_ >> 1;
    bits_ = nbits_ = 0;
    ack(ok);
    if (!ok) return;
    args_.push_back(b);
    if (args_.size() < 4) return;
    if (args_.size() == 4) {
      left_ = args_[0];
      addr_ = args_[1] << 16 | args_[2] << 8 | args_[3];
      if (cmd_ == 1) {
        if (!left_) return idle();
        state_ = SEND;
        sent_ = 0;
        send_byte(fall_ + cycles(23 + 24));
      } else if (!left_) idle();
      return;
    }
    poke(addr_++, b);
    if (!--left_) idle();
  }
  void poke(uint32_t a, uint8_t v) {
    if (a != CSR && !(mem[CSR] & 0x20)) return;   // SWIM_DM: the rest of memory is off limits
    if (a != CSR && a != DM_CSR2 && a >= 0x1000) flash_writes++;
    if (a < mem.size()) mem[a] = v;
  }
  uint8_t peek(uint32_t a) {
    if (a >= mem.size() || (a != CSR && !(mem[CSR] & 0x20))) return 0;
    if (rop && ((a >= 0x8000) || (a >= 0x4000 && a < 0x4800))) return 0x71;
    return mem[a];
  }
  void send_byte(uint64_t at) {
    uint8_t v = peek(addr_);
    bool parity = __builtin_parity(v);
    if (sent_++ == corrupt_byte) parity = !parity;
    at = send_bit(at, true);
    for (int i = 7; i >= 0; i--) at = send_bit(at, v >> i & 1);
    send_bit(at, parity);
  }
};

extern Stm8Model stm8;
extern uint32_t  ccount_offset;   // where the simulated cycle counter starts
extern int       irq_depth;       // interrupts off right now?
extern uint64_t  irq_longest;     // longest stretch with interrupts off, in cycles
