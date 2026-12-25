#!/usr/bin/env python3
"""Does the card report its crashes? Crashes the firmware in five ways and reads each report.

Needs a build with -DA2PICOMB_CRASH_REPORT=ON -DA2PICOMB_CRASH_TEST=ON (USB_DEVICE, without
A2PICOMB_WIFI: the test takes its letters from the same USB port). The Apple II may be on; nothing
on it should be using the card.

  python3 tests/hardware/crash_check.py --usb /dev/ttyACM0 build/a2picoMb-USB-DEV-DP_x.elf

P panic, F fault, H main loop hangs, I it hangs with its interrupts off, J the USB interrupt hangs.
Each must bring the card back by itself with a report, whose address must lie in the function that
crashed (except I: only the watchdog sees that one, and it knows no address). Exit status 1 on
failure. Needs: pyserial, and arm-none-eabi-addr2line.

SPDX-License-Identifier: MIT
"""
import argparse, os, re, subprocess, sys, termios, time
import serial

EXPECT = {"P": ("panic", "crash_test_now"), "F": ("fault", "crash_test_now"), "H": ("main loop stopped", "crash_test_now"),
          "I": ("watchdog", None), "J": ("main loop stopped", "crash_test")}


def report(device, seconds=3.0):
    with serial.Serial(device, 115200, timeout=0.2) as port:    # never 1200: that restarts the card for a new .uf2
        text, end = b"", time.monotonic() + seconds
        while time.monotonic() < end:
            text += port.read(4096)
    return [line for line in text.decode("ascii", "replace").splitlines() if "[CRASH]" in line]


def crash(device, letter):
    """Send the letter; returns the seconds until the card is back, or None."""
    port = serial.Serial(device, 115200)
    port.write(letter.encode())
    start, gone = time.monotonic(), False
    time.sleep(0.05)
    try:
        port.close()
    except (OSError, termios.error):    # the card may be gone already
        pass
    while time.monotonic() - start < 25:
        there = os.path.exists(device)
        if gone and there:
            time.sleep(2)
            return time.monotonic() - start - 2
        gone = gone or not there
        time.sleep(0.05)
    return None


def main():
    ap = argparse.ArgumentParser(description="Crash the card in five ways and check its reports.")
    ap.add_argument("elf")
    ap.add_argument("--usb", required=True, metavar="DEVICE")
    a = ap.parse_args()
    bad = 0
    for letter, (kind, function) in EXPECT.items():
        took = crash(a.usb, letter)
        lines = report(a.usb) if took is not None else []
        found = re.search(r"pc=([0-9a-f]{8})", lines[0]) if lines else None
        where = subprocess.run(["arm-none-eabi-addr2line", "-fe", a.elf, found.group(1)], capture_output=True,
                               text=True, check=True).stdout.split()[0] if found else None
        ok = len(lines) == 1 and kind in lines[0] and where == function
        bad += not ok
        print("%s %s: back after %s s, %s, in %s" % ("ok  " if ok else "FAIL", letter,
              "%.1f" % took if took is not None else "-", lines or "no report", where or "-"))
    print("result: %s" % ("FAILED" if bad else "ok"))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
