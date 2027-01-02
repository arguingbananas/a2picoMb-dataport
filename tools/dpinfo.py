"""Ask the data port card what it is: its slot, its firmware and what that can do.

Runs dpinfo.bin (make -C tools) on the Apple II through the a2kit receiver; it finds the card's slot itself.
  (from an a2kit checkout) python3 PATH/tools/dpinfo.py --port /dev/ttyS0 [--show]
--show leaves the list on the Apple II's screen until a key is pressed there.
Ends with status 1 if there is no data port card.
"""
import argparse
import os
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
CODE, WAIT, RES = 0x6000, 3, 0x6400
FEATURES = ((1, "Wi-Fi uploads and live streams"), (2, "firmware updates over Wi-Fi"), (4, "crash report"),
            (8, "Wi-Fi setup from the Apple II (dpsetup)"),
            (16, "keys and joystick to the computer over Wi-Fi (dpinput.py)"))


def describe(slot, card):
    """The lines to print for a card's 48 bytes at $Cn10."""
    lines = ["slot %d" % slot]
    if not card[4]:
        return lines + ["firmware 2026-12-11-dp4 or older (it has no list of what it can do)"]
    lines.append("firmware %s" % card[0x10:].split(b"\0")[0].decode("ascii", "replace"))
    lines.append("clips up to %d KB" % (card[6] | card[7] << 8))
    for bit, name in FEATURES:
        lines.append("%s: %s" % (name, "yes" if card[5] & bit else "no"))
    if card[5] & 2:
        lines.append("update version %d" % (card[8] | card[9] << 8))
    return lines


def main():
    sys.path.insert(0, os.path.join(os.getcwd(), "tools"))
    import send
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port", required=True, help="a2kit receiver's serial port")
    ap.add_argument("--show", action="store_true", help="leave it on the Apple II's screen until a key is pressed")
    a = ap.parse_args()
    code = bytearray(open(os.path.join(HERE, "dpinfo.bin"), "rb").read())
    code[WAIT] = 0
    port = send.open_port(a.port, 115200)

    def run(code):
        s = send.Sender(port, retries=5)
        s.send_blob(bytes(2), RES)              # no old answer
        s.send_blob(bytes(code), CODE)
        s.finish(CODE)

    run(code)
    for _ in range(20):
        time.sleep(0.1)
        try:
            r = send.read_memory(port, RES, 0x40, 2)
        except IOError:
            continue
        if r[1] == 0xA5:
            break
    else:
        sys.exit("dpinfo didn't finish on the Apple II")
    print("\n".join(describe(r[0], r[0x10:])) if r[0] else "no data port card in any slot")
    if a.show:
        code[WAIT] = 1
        run(code)
        print("on the Apple II's screen until a key is pressed there")
    sys.exit(0 if r[0] else 1)


if __name__ == "__main__":
    main()
