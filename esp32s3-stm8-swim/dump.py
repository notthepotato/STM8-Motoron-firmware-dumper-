#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Save an STM8's flash, EEPROM and option bytes to files, through the Cardputer.

    python dump.py stm8s003f3                 everything, into stm8s003f3-<date>/
    python dump.py stm8s003f3 --port COM5     if it can't find the Cardputer by itself
    python dump.py --check                    only test the wiring

It only reads: nothing in this program can write to the chip's flash, EEPROM or option bytes.
Every part is read twice and has to match. Needs Python 3.8+ and pyserial (pip install pyserial).
"""
import argparse
import datetime
import hashlib
import os
import re
import sys
import time

try:
    import serial
    from serial.tools import list_ports
except ImportError:
    sys.exit("pyserial is missing. Install it with:  python -m pip install pyserial")

SRST, READ, WRITE, RESET, SWIM_ENTRY, VERSION = 0x00, 0x01, 0x02, 0xFD, 0xFE, 0xFF
SWIM_CSR, DM_CSR2 = 0x7F80, 0x7F99      # debug registers, the only two addresses ever written

ERRORS = {
    1: "the chip stopped answering in the middle of a transfer",
    2: "the chip answered with something that isn't SWIM",
    3: "a byte arrived damaged",
    4: "the chip refused a command",
    5: "no answer from the chip. Check the 1k pull-up from SWIM to 3.3 V, the chip's power, ground, "
       "and that this really is the SWIM pad",
    6: "the SWIM line stays low. Is it shorted to ground, or is the pull-up missing?",
}

# The last character of an STM8 part number gives the flash size.
FLASH_KB = {"1": 2, "2": 4, "3": 8, "4": 16, "6": 32, "8": 64, "b": 128}
# EEPROM sizes, first match wins. Anything else: use --eeprom-size.
EEPROM_SIZE = [
    (r"stm8s00", 128), (r"stm8s[19]03", 640), (r"stm8s105", 1024),
    (r"stm8s207(k.|.6)", 1024), (r"stm8s207([crs]8|sb)", 1536), (r"stm8s208s6", 1536), (r"stm8s20", 2048),
    (r"stm8l05", 256), (r"stm8l001|stm8l101", 0), (r"stm8l15..[23]", 256), (r"stm8l15..[46]", 1024),
    (r"stm8l1[56]..8", 2048),
]


class DumpError(Exception):
    pass


class Link:
    """The esp-stlink serial protocol."""

    def __init__(self, port):
        try:
            self.port = serial.Serial(port, 921600, timeout=1, write_timeout=2)
        except (serial.SerialException, OSError) as e:
            raise DumpError(f"Can't open {port}: {e}\nIs the serial monitor still open?")
        # Whatever is left over from a serial monitor or an interrupted run
        time.sleep(0.7)
        self.port.reset_input_buffer()

    def command(self, cmd, args=b"", reply=0):
        try:
            self.port.write(bytes([cmd]) + args)
            head = self.port.read(2)
            if len(head) < 2:
                raise DumpError("The Cardputer doesn't answer. Is this firmware on it, and is this the right port?")
            if head[0] != cmd:
                raise DumpError(f"Unexpected answer {head.hex()} from {self.port.port}. Is this the right port?")
            if head[1] == 0xFF:
                code = int.from_bytes(self.port.read(2), "big")
                raise SwimError(code)
            data = self.port.read(reply) if reply else b""
        except serial.SerialException as e:
            raise DumpError(f"Lost the Cardputer: {e}")
        if len(data) != reply:
            raise DumpError("The Cardputer's answer was cut short.")
        return data

    def read(self, addr, size):
        where = bytes([size]) + addr.to_bytes(3, "big")
        data = self.command(READ, where, 4 + size)
        if data[:4] != where:
            raise DumpError("The Cardputer answered for a different address.")
        return data[4:]

    def write_register(self, addr, value):
        assert addr in (SWIM_CSR, DM_CSR2)
        self.command(WRITE, bytes([1]) + addr.to_bytes(3, "big") + bytes([value]), 4)

    def connect(self):
        """Take the chip over with its own program stopped."""
        self.command(RESET, b"\x01")
        time.sleep(0.005)
        try:
            self.command(SWIM_ENTRY, reply=2)
            self.write_register(SWIM_CSR, 0xA0)     # allow access to all of the memory
        finally:
            self.command(RESET, b"\xff")
        time.sleep(0.005)
        self.write_register(DM_CSR2, self.read(DM_CSR2, 1)[0] | 0x08)   # stop the CPU

    def let_go(self):
        """Restart the chip, so that it runs its own program again."""
        self.command(RESET, b"\x01")
        time.sleep(0.005)
        self.command(RESET, b"\xff")


class SwimError(DumpError):
    def __init__(self, code):
        super().__init__(ERRORS.get(code, f"the chip stopped answering in the middle of a byte ({code})"))


def find_port():
    # 303A:1001 is the ESP32-S3's built-in USB
    ports = [p.device for p in list_ports.comports() if p.vid == 0x303A]
    if len(ports) == 1:
        return ports[0]
    found = ", ".join(p.device for p in list_ports.comports()) or "none"
    raise DumpError(("Found more than one ESP32" if ports else "Can't find the Cardputer") +
                    f". Choose the port with --port. Ports here: {found}")


def read_area(link, name, start, size):
    """Read twice and compare. Returns the bytes."""
    copies = []
    for turn in (1, 2):
        data = bytearray()
        while len(data) < size:
            n = min(128, size - len(data))
            for attempt in range(6):
                try:
                    data += link.read(start + len(data), n)
                    break
                except SwimError as e:
                    if attempt == 5:
                        raise DumpError(f"\n{name}: giving up at 0x{start + len(data):04X}: {e}")
                    try:
                        link.connect()
                    except SwimError:
                        time.sleep(0.05)
            print(f"\r{name}: pass {turn} of 2, {100 * len(data) // size}%   ", end="", flush=True)
        copies.append(bytes(data))
    print()
    if copies[0] != copies[1]:
        bad = [i for i in range(size) if copies[0][i] != copies[1][i]]
        raise DumpError(f"{name}: the two passes differ in {len(bad)} bytes, first at 0x{start + bad[0]:04X}. "
                        "Nothing was saved. Shorter wires or a stronger pull-up (680 ohm) usually fix this.")
    return copies[0]


def areas(args):
    part = args.part.lower()
    if not re.match(r"stm8[a-z]+\d", part):
        raise DumpError(f"'{args.part}' doesn't look like an STM8 part number, such as stm8s003f3.")
    low_power = part.startswith(("stm8l", "stm8al"))
    m = re.match(r"stm8[sl]\d{3}[a-z]([1-468b])", part)
    flash = args.flash_size or (FLASH_KB[m.group(1)] * 1024 if m else None)
    eeprom = args.eeprom_size
    if eeprom is None:
        eeprom = next((n for pattern, n in EEPROM_SIZE if re.match(pattern, part)), None)
    if flash is None or eeprom is None:
        raise DumpError(f"Don't know the memory sizes of {part}. Look them up in its datasheet and add "
                        "--flash-size and --eeprom-size (in bytes).")
    return low_power, [("options", 0x4800, 64), ("eeprom", 0x1000 if low_power else 0x4000, eeprom),
                       ("flash", 0x8000, flash)]


def looks_protected(option0, low_power):
    # The read-out protection byte works the other way round on the STM8L.
    return option0 != 0xAA if low_power else option0 == 0xAA


def run(args):
    if not args.check:
        if not args.part:
            args.part = input("Which STM8 is it? (printed on the chip, for example stm8s003f3): ").strip()
        low_power, todo = areas(args)
    link = Link(args.port or find_port())
    link.command(VERSION, reply=2)
    try:
        link.connect()
    except SwimError as e:
        raise DumpError(f"Can't connect: {e}.")
    print("Connected to the STM8.")
    if args.check:
        link.let_go()
        return

    out = args.output or f"{args.part.lower()}-{datetime.datetime.now():%Y-%m-%d-%H%M%S}"
    saved = {}
    try:
        for name, start, size in todo:
            if size:
                saved[name] = read_area(link, name, start, size)
            if name == "options" and looks_protected(saved[name][0], low_power):
                raise DumpError(
                    "This chip's read-out protection is on, so its flash and EEPROM can't be read. "
                    "Turning the protection off would erase the chip. Nothing was changed.")
    finally:
        try:
            link.let_go()
        except DumpError:
            pass

    if len(set(saved["flash"])) == 1:
        print(f"Careful: every byte of the flash reads as 0x{saved['flash'][0]:02X}. "
              "The chip is empty, or something is blocking the read.")
    os.makedirs(out, exist_ok=True)
    for name, data in saved.items():
        path = os.path.join(out, name + ".bin")
        with open(path, "xb") as f:      # never over an older dump
            f.write(data)
        print(f"{path}  {len(data)} bytes  sha256 {hashlib.sha256(data).hexdigest()[:16]}")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("part", nargs="?", help="part number printed on the chip, such as stm8s003f3")
    ap.add_argument("--port", help="serial port, such as COM5 or /dev/ttyACM0")
    ap.add_argument("--check", action="store_true", help="only test the connection")
    ap.add_argument("-o", "--output", help="folder to save into")
    ap.add_argument("--flash-size", type=int, help="in bytes, for parts it doesn't know")
    ap.add_argument("--eeprom-size", type=int, help="in bytes, for parts it doesn't know")
    try:
        run(ap.parse_args())
    except DumpError as e:
        sys.exit(str(e))
    except FileExistsError as e:
        sys.exit(f"{e.filename} already exists. Choose another folder with -o.")
    except KeyboardInterrupt:
        sys.exit("\nStopped. Nothing was saved.")


if __name__ == "__main__":
    main()
