# Cardputer STM8 SWIM programmer (esp-stlink port)

Turns an **original M5 Cardputer** (ESP32-S3) into an STM8 SWIM programmer that
your laptop drives with **`stm8flash`** — no ST-Link, no extra microcontroller.
It's a port of [rumpeltux/esp-stlink](https://github.com/rumpeltux/esp-stlink)
(ESP8266 → ESP32-S3), keeping the exact same USB serial protocol, so
`stm8flash -c espstlink …` works with it. For just reading a chip there's `dump.py`,
which is one file and needs nothing compiled.

Use case here: dump the firmware off a Pololu Motoron's STM8.

> ⚠️ The timing has been tested against a simulated STM8, with fast and slow GPIO and
> the chip's clock 5% off either way, but not yet on a real one. The `?` self-test
> and `dump.py --check` tell you whether the link works before you trust a dump.

---

## 1. What you need

- Original **M5 Cardputer** (ESP32-S3FN8).
- One **~1 kΩ resistor** (680 Ω–2.2 kΩ is fine) — **required**; the internal
  pull-up is too weak for SWIM.
- 3 jumpers and a way to touch **SWIM**, **NRST**, **GND** on the Motoron.
- The Motoron's **logic rail at 3.3 V** (the STM8's VDD). The S3 is **not** 5 V
  tolerant.

## 2. Wiring

Cardputer Grove port (HY2.0-4P): Black=GND, **Red=5V (do not use)**,
Yellow=**G2=GPIO2**, White=**G1=GPIO1**.

| Cardputer pin | → | Motoron / STM8 |
|---|---|---|
| G2 / GPIO2 (SWIM) | → | STM8 **SWIM** pad |
| G2 / GPIO2 | →(**1 kΩ**)→ | STM8 **3.3 V (VDD)**  ← pull-up, mandatory |
| G1 / GPIO1 (NRST) | → | STM8 **NRST** pad |
| GND | → | Motoron **GND** |

```
   Cardputer                         Motoron (STM8)
   GPIO2 ───────────┬──────────────── SWIM
                    │
                   [1kΩ]
                    │
                    └────────────────  3V3 (VDD)
   GPIO1 ──────────────────────────── NRST
   GND   ──────────────────────────── GND
```

Do **not** power the Motoron from the Grove 5 V pin, and do **not** tie the
pull-up to 5 V.

---

## 3. Build & flash on Windows

The project is plain PlatformIO, which runs the same on Windows as anywhere. Pick
**one** of these two routes.

### Route A — VS Code, no command line (recommended)

1. Install **VS Code** (code.visualstudio.com).
2. In VS Code: Extensions (Ctrl+Shift+X) → search **PlatformIO IDE** → Install.
3. **File → Open Folder…** → pick this `esp32s3-stm8-swim` folder.
4. First time only, PlatformIO downloads the ESP32-S3 toolchain — wait for the
   bottom status bar to finish (a few minutes).
5. Plug the Cardputer into USB. Click the **→ (Upload)** button in the blue
   bottom bar. Done.
6. To test: click the **🔌 (Serial Monitor)** button, then press `?` and Enter.

### Route B — the included .bat scripts

1. Install **Python** from python.org and tick **“Add python.exe to PATH”**.
2. Open **Command Prompt** and run: `pip install -U platformio`
3. In the project folder, double-click:
   - **`build.bat`** — compile only (good first check that it builds).
   - **`upload.bat`** — compile and flash the Cardputer.
   - **`monitor.bat`** — open the serial monitor (press `?` for the self-test).

The scripts find PlatformIO even if it isn't on your PATH.

### Windows notes

- **COM port / drivers:** the Cardputer shows up in **Device Manager → Ports
  (COM & LPT)** as *“USB Serial Device (COMx)”*; Windows 10/11 has the driver
  built in. PlatformIO auto-detects it. If you have several serial devices, pin
  it by adding to `platformio.ini`:
  `upload_port = COM5` and `monitor_port = COM5` (use your number).
- **If upload can’t find the board:** hold the Cardputer’s **G0 button** while
  plugging in USB (forces ROM download mode), release, then upload again.

<details><summary>macOS / Linux</summary>

Install PlatformIO (`pip install -U platformio`), then `pio run -t upload` and
`pio device monitor`. Port is `/dev/cu.usbmodem*` (macOS) or `/dev/ttyACM*`
(Linux).
</details>

---

## 4. Validate the link (before trusting a dump)

Open the serial monitor, type a single `?`, Enter. You want:

```
=== SWIM self-test ===
SWIM entry OK. sync = ~3840 cycles (~16 us, expect ~16us)
```

`SYNC_TIMEOUT_1` means the target never pulled SWIM low: check the 1 kΩ pull-up, the
3.3 V supply, and that you’re on the real SWIM pad.

Close the monitor afterwards, since only one program can use the port.

## 5. Dump the firmware

**Windows:** double-click **`dump.bat`** and type the part number printed on the chip.

**Anywhere:** `pip install pyserial`, then

```
python dump.py stm8s003f3          (use the exact part on your chip)
```

You get a folder with `flash.bin`, `eeprom.bin` and `options.bin`. It finds the
Cardputer by itself (`--port COM5` if it can't), reads everything twice and only
saves if both passes match. It has no way to write to the chip's flash, EEPROM or
option bytes. `python dump.py --check` only tests the wiring.

<details><summary>With stm8flash instead</summary>

Use the fork with the `espstlink` backend (<https://github.com/rumpeltux/stm8flash>).
It needs Linux, macOS or WSL. Set `-d` to your serial port:

```
stm8flash -c espstlink -d /dev/ttyACM0 -p stm8s003f3 -s flash  -r flash.bin
stm8flash -c espstlink -d /dev/ttyACM0 -p stm8s003f3 -s eeprom -r eeprom.bin
```
</details>

## 6. ⚠️ Read-out protection (don’t brick the dump)

If the STM8’s **ROP** option byte is set, its flash can't be read over SWIM.
`dump.py` checks for that first and stops. The only way to clear ROP triggers a
**full mass-erase**, destroying the firmware you want. So **read only**: never write
option bytes, never “unlock.”

## 7. Tuning (only if reads are flaky)

In `src/swim.cpp`:

```
#define SWIM_CLOCK           30   // one SWIM clock unit
#define SHORT_PERIOD_LENGTH  81   // low-pulse width that encodes a bit
```

Try shorter wires and a 680 Ω pull-up first. If `?` passes but reads still report
damaged bytes (`PARITY` / `READ_BIT_TIMEOUT` in stm8flash), nudge
`SHORT_PERIOD_LENGTH` by ±a few first, then `SWIM_CLOCK`. A logic analyzer on
SWIM is the fast way in. CPU is locked at 240 MHz — keep power scaling off.

## 8. Tests

`test/host/run.sh` (Linux) runs the real firmware code against a simulated STM8, and
`dump.py` against that. GitHub runs it on every push and builds the firmware too.

---

Derived from esp-stlink © 2017 Hagen Fritsch, GPLv3+. This port is GPLv3+.
