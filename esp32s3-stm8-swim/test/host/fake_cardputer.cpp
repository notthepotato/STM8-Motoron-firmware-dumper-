// The whole firmware on a pretend serial port, wired to the simulated STM8, so that the PC programs
// can be tested for real. Prints the port's name, then serves it until its standard input closes.
//   fake_cardputer <memory.bin> [rop] [absent] [noisy]
#include <fcntl.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>
#include "Arduino.h"
#include "stm8_model.h"

void setup();
void loop();

static int tty = -1;
SerialPort Serial;

int SerialPort::available() {
  struct pollfd p = {tty, POLLIN, 0};
  return poll(&p, 1, 0) > 0 && (p.revents & POLLIN);
}
int SerialPort::read() { uint8_t b; return ::read(tty, &b, 1) == 1 ? b : -1; }
size_t SerialPort::write(const uint8_t *data, size_t n) {
  for (size_t done = 0; done < n;) {
    ssize_t w = ::write(tty, data + done, n - done);
    if (w <= 0) return done;
    done += w;
  }
  return n;
}
uint32_t millis(void) {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

int main(int argc, char **argv) {
  FILE *f = argc > 1 ? fopen(argv[1], "rb") : nullptr;
  if (!f) return 2;
  size_t n = fread(stm8.mem.data(), 1, stm8.mem.size(), f);
  fclose(f);
  bool noisy = false;
  for (int i = 2; i < argc; i++) {
    if (!strcmp(argv[i], "rop")) stm8.rop = true;
    if (!strcmp(argv[i], "absent")) stm8.present = false;
    if (!strcmp(argv[i], "noisy")) noisy = true;
  }
  tty = posix_openpt(O_RDWR | O_NOCTTY);
  if (tty < 0 || !n || grantpt(tty) || unlockpt(tty)) return 2;
  int keep = open(ptsname(tty), O_RDWR | O_NOCTTY);   // so the port survives programs closing it
  struct termios t;
  tcgetattr(keep, &t);
  cfmakeraw(&t);
  tcsetattr(keep, TCSANOW, &t);

  setup();
  printf("%s\n", ptsname(tty));
  fflush(stdout);
  srand(7);
  for (;;) {
    struct pollfd p[2] = {{tty, POLLIN, 0}, {0, POLLIN, 0}};
    poll(p, 2, 50);
    if (p[1].revents) break;
    if (noisy && rand() % 8 == 0) stm8.corrupt_byte = rand() % 128;
    else stm8.corrupt_byte = -1;
    loop();
  }
  printf("writes to memory: %d, resets: %u\n", stm8.flash_writes, stm8.resets);
  return 0;
}
