#!/usr/bin/env python3
"""dump.py (and stm8flash, if STM8FLASH names one) against the firmware and the simulated STM8."""
import os
import random
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
DUMP = os.path.join(HERE, "..", "..", "dump.py")
FAKE = sys.argv[1]

rnd = random.Random(3)
mem = bytearray(rnd.randbytes(0x30000))
mem[0x4800:0x4840] = bytes([0x00, 0x00, 0xFF] + [0x00] * 61)


class Fake:
    def __init__(self, tmp, *flags, option0=0):
        image = os.path.join(tmp, "mem.bin")
        mem[0x4800] = option0
        with open(image, "wb") as f:
            f.write(mem)
        self.p = subprocess.Popen([FAKE, image, *flags], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
        self.port = self.p.stdout.readline().strip()

    def __enter__(self):
        return self

    def __exit__(self, *_):
        self.p.stdin.close()
        self.summary = self.p.stdout.read()
        self.p.wait(5)


def dump(*args):
    r = subprocess.run([sys.executable, DUMP, *args], capture_output=True, text=True, timeout=60)
    return r.returncode, r.stdout + r.stderr


def get(*path):
    with open(os.path.join(*path), "rb") as f:
        return f.read()


with tempfile.TemporaryDirectory() as tmp:
    out = os.path.join(tmp, "a")
    with Fake(tmp) as f:
        code, text = dump("STM8S003F3", "--port", f.port, "-o", out)
        assert code == 0, text
        assert get(out, "flash.bin") == mem[0x8000:0xA000]
        assert get(out, "eeprom.bin") == mem[0x4000:0x4080]
        assert get(out, "options.bin") == mem[0x4800:0x4840]
        code, text = dump("stm8s003f3", "--port", f.port, "-o", out)
        assert code != 0 and "already exists" in text, text
        code, text = dump("--check", "--port", f.port)
        assert code == 0 and "Connected" in text, text
        # someone's program died halfway through a command
        fd = os.open(f.port, os.O_RDWR | os.O_NOCTTY)
        os.write(fd, bytes([2, 200, 0, 0x80]))
        os.close(fd)
        code, text = dump("--check", "--port", f.port)
        assert code == 0, text
    assert "writes to memory: 0" in f.summary, f.summary

    with Fake(tmp, "noisy") as f:
        code, text = dump("stm8s105k4", "--port", f.port, "-o", os.path.join(tmp, "n"))
        assert code == 0, text
        assert get(tmp, "n", "flash.bin") == mem[0x8000:0xC000]

    with Fake(tmp) as f:       # flash past 0xFFFF
        code, text = dump("stm8s207cb", "--port", f.port, "-o", os.path.join(tmp, "b"))
        assert code == 0, text
        assert get(tmp, "b", "flash.bin") == mem[0x8000:0x28000]

    with Fake(tmp, "rop", option0=0xAA) as f:
        code, text = dump("stm8s003f3", "--port", f.port, "-o", os.path.join(tmp, "r"))
        assert code != 0 and "protection is on" in text and not os.path.exists(os.path.join(tmp, "r")), text
    assert "writes to memory: 0" in f.summary, f.summary

    with Fake(tmp, "absent") as f:
        code, text = dump("--check", "--port", f.port)
        assert code != 0 and "pull-up" in text, text

    if os.environ.get("STM8FLASH"):
        with Fake(tmp) as f:
            for area, a, b in (("flash", 0x8000, 0xA000), ("eeprom", 0x4000, 0x4080)):
                bin_ = os.path.join(tmp, area)
                r = subprocess.run([os.environ["STM8FLASH"], "-c", "espstlink", "-d", f.port, "-p", "stm8s003f3",
                                    "-s", area, "-r", bin_], capture_output=True, text=True, timeout=60)
                text = r.stdout + r.stderr
                assert r.returncode == 0 and get(bin_) == mem[a:b], text
                assert "Warning" not in text and "Unexpected" not in text, text
        print("stm8flash: ok")
print("dump.py: ok")
