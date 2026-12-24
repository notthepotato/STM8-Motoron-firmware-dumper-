// The few Arduino / ESP32-S3 names the firmware uses, backed by the simulated STM8 in stm8_model.h.
#pragma once
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

enum { GPIO_OUT_W1TS_REG, GPIO_OUT_W1TC_REG, GPIO_ENABLE_W1TS_REG, GPIO_ENABLE_W1TC_REG, GPIO_IN_REG };
enum { INPUT, OUTPUT, INPUT_PULLUP, OUTPUT_OPEN_DRAIN };

void     REG_WRITE(int reg, uint32_t value);
uint32_t REG_READ(int reg);
uint32_t host_ccount(void);
uint32_t host_irq_off(void);
void     host_irq_restore(uint32_t state);
void     pinMode(int pin, int mode);
void     delay(uint32_t ms);
void     delayMicroseconds(uint32_t us);
uint32_t millis(void);
inline void setCpuFrequencyMhz(int) {}

#define F(s) s

struct SerialPort {
  void   begin(unsigned long) {}
  size_t setRxBufferSize(size_t n) { return n; }
  int    available();
  int    read();
  size_t write(const uint8_t *data, size_t n);
  size_t write(uint8_t b) { return write(&b, 1); }
  void   println(const char *s = "") { printf("%s\r\n", s); }
  void   printf(const char *fmt, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    write((const uint8_t *)buf, n);
  }
};
extern SerialPort Serial;
