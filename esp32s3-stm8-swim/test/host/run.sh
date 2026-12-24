#!/bin/sh
# Tests the firmware and dump.py on a Linux PC, no hardware needed. Needs g++, Python 3.9+ and pyserial.
set -e
cd "$(dirname "$0")"
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
flags="-O2 -Wall -Wextra -Werror -Ishim -I. -I../../src"
g++ $flags test_swim.cpp hal.cpp ../../src/swim.cpp -o "$out/test_swim"
g++ $flags fake_cardputer.cpp hal.cpp ../../src/swim.cpp ../../src/main.cpp -o "$out/fake_cardputer"
"$out/test_swim"
python3 test_dump.py "$out/fake_cardputer"
