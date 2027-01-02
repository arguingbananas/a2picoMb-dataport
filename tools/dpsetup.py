"""Start the card's Wi-Fi setup on the Apple II: choose the network and type its password there.

Sends dpsetup.bin (make -C tools) through the a2kit receiver and runs it; the rest happens at the Apple II's
keyboard. The password never comes to this computer.
  (from an a2kit checkout) python3 PATH/tools/dpsetup.py --port /dev/ttyS0
"""
import argparse
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
CODE = 0x6000


def main():
    sys.path.insert(0, os.path.join(os.getcwd(), "tools"))
    import send
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port", required=True, help="a2kit receiver's serial port")
    a = ap.parse_args()
    s = send.Sender(send.open_port(a.port, 115200), retries=5)
    s.send_blob(open(os.path.join(HERE, "dpsetup.bin"), "rb").read(), CODE)
    s.finish(CODE)
    print("go on at the Apple II")


if __name__ == "__main__":
    main()
