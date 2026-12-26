#!/usr/bin/env python3
"""The data port over Wi-Fi: set the card's network, and send it clips and live data.

Needs the Wi-Fi firmware (a2picoMb-USB-DEV-DP-WIFI) on a card with the radio.

  dpwifi.py set --usb /dev/ttyACM0 "My network"   the network to join; asks for the password
  dpwifi.py status --usb /dev/ttyACM0             is it connected, and at which address?
  dpwifi.py forget --usb /dev/ttyACM0             erase the network from the card
  dpwifi.py status --host a2pico-1234.local       what is on the card
  dpwifi.py send --host a2pico-1234.local CLIP    put an .a2pc or .a2pd clip on the card
  dpwifi.py stream --host a2pico-1234.local FILE  feed the byte stream ($C0nE) live, any length
  PROGRAM | dpwifi.py stream --host ... -         the same from a program, as it comes, until it ends

The network is set over the card's USB cable, and only that way. The card keeps the password in its
flash, not encrypted: `forget` erases it. Anyone on the same network can send the card clips; that is
all they can do. Setting the network needs pyserial (in a2kit's requirements); the rest nothing.
"""
import argparse
import getpass
import os
import select
import socket
import struct
import sys
import time

PORT = 6502
CLIP_MAX = 320 * 1024
REPLY = struct.Struct("<4sBBBBII")
RESULT = {0: "OK", 1: "the card says the clip is bad", 2: "the Apple II began an upload of its own",
          3: "too big for the card", 4: "the card didn't understand (another version?)"}
STATE = {0: "no clip", 1: "receiving from the Apple II", 2: "checking", 3: "clip OK", 4: "clip bad",
         5: "upload too big", 6: "receiving over Wi-Fi", 7: "live stream", 8: "live stream, all received"}


def usb_command(device, command, timeout=10.0):
    """Send one command line to the card's USB serial port; returns its [WIFI] answer."""
    import serial
    with serial.Serial(device, 115200, timeout=0.2) as port:    # never 1200: that restarts the card for a new .uf2
        port.reset_input_buffer()
        end, again, text = time.monotonic() + timeout, 0.0, b""
        while time.monotonic() < end:
            if time.monotonic() >= again:       # sent again after 3 s: just after the card restarts,
                port.write(b"\n" + command.encode("ascii") + b"\n")       # the first can be lost
                again = time.monotonic() + 3
            text += port.read(256)
            for line in text.split(b"\n")[:-1]:
                if b"[WIFI] " in line:
                    return line[line.index(b"[WIFI] ") + 7:].decode("ascii", "replace").strip()
    raise SystemExit("no answer from the card on %s: is the Wi-Fi firmware on it?" % device)


def set_command(ssid, password):
    name, key = ssid.encode(), password.encode()
    if not 1 <= len(name) <= 32:
        raise SystemExit("a network's name is 1 to 32 bytes long")
    if key and not 8 <= len(key) <= 63:
        raise SystemExit("a Wi-Fi password is 8 to 63 characters long")
    if b"\0" in name + key:
        raise SystemExit("a zero byte can't be used")
    return "wifi set %s %s" % (name.hex(), key.hex() or "-")


def receive(sock, n):
    data = b""
    while len(data) < n:
        part = sock.recv(n - len(data))
        if not part:
            raise SystemExit("the card closed the connection: it is busy with another computer, or was restarted")
        data += part
    return data


def request(host, command, length, chunks, timeout=20.0, connected=None):
    """One request to the card. Returns (result, state, bytes, frames). connected() is called once the
    card has taken the connection and the header. length None: until the chunks end (live data only)."""
    try:
        sock = socket.create_connection((host, PORT), timeout=10)
    except OSError as e:
        raise SystemExit("can't reach the card at %s: %s" % (host, e))
    with sock:
        sock.settimeout(timeout)
        # Until the card has answered, stopping (Ctrl-C, an error, the program's end) resets the connection.
        # A normal close waits behind the data the card has no room for, and it would stay busy for minutes.
        sock.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER, struct.pack("ii", 1, 0))
        try:
            sock.sendall(struct.pack("<4sB1sHII", b"A2DN", 1, command, 0, length or 0, 0))
            if connected:
                connected()
            for chunk in chunks:
                if select.select([sock], [], [], 0)[0]:
                    break                               # answered early (the 6502 took the card over, or an error)
                try:
                    sock.sendall(chunk)
                except ConnectionError:
                    break                               # closed, but the answer may have come first
            if length is None:
                try:
                    sock.shutdown(socket.SHUT_WR)       # that was all
                except OSError:
                    pass                                # closed, but the answer may have come first
            answer = receive(sock, REPLY.size)
            sock.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER, struct.pack("ii", 0, 0))
        except TimeoutError:
            raise SystemExit("the card stopped answering")
        except OSError:
            raise SystemExit("the card dropped the connection: it is busy with another computer, or was restarted")
        magic, version, result, state, _, count, frames = REPLY.unpack(answer)
    if magic != b"A2DN" or version != 1:
        raise SystemExit("that isn't a data port card's answer")
    return result, state, count, frames


def send_clip(host, blob):
    if blob[:4] != b"A2PC":
        raise SystemExit("not an .a2pc or .a2pd clip")
    if len(blob) > CLIP_MAX:
        raise SystemExit("the clip is %d bytes; the card holds %d" % (len(blob), CLIP_MAX))
    return request(host, b"U", len(blob), [blob])


def stream(host, source, length, connected=None):
    """'length' bytes from a file, as fast as the 6502 reads them (it may pause for minutes). length None:
    until the file ends, each part sent as soon as it can be read (a pipe, or an object whose read() ends).
    A card with firmware from before that answers result 4."""
    def chunks():
        if length is None:
            read = getattr(source, "read1", source.read)
            while part := read(16384):
                yield part
            return
        left = length
        while left:
            part = source.read(min(left, 16384))
            if not part:
                raise SystemExit("the file ended early")
            left -= len(part)
            yield part
    if length and length >> 32:
        length = None                       # more than the header can say: it goes as one without an end
    return request(host, b"L", length, chunks(), timeout=None, connected=connected)


def report(result, state, count, frames):
    print("%s; the card: %s, %d bytes, %d frames" % (RESULT.get(result, result), STATE.get(state, state), count, frames))
    return 0 if result == 0 else 1


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="command", required=True)
    p = sub.add_parser("set", help="set the network the card joins")
    p.add_argument("--usb", required=True, metavar="DEVICE")
    p.add_argument("network")
    p.add_argument("--password-file", help="read the password from this file instead of asking ('-': standard input)")
    p = sub.add_parser("forget", help="erase the network from the card")
    p.add_argument("--usb", required=True, metavar="DEVICE")
    p = sub.add_parser("status", help="the network (--usb) or the clip (--host)")
    where = p.add_mutually_exclusive_group(required=True)
    where.add_argument("--usb", metavar="DEVICE")
    where.add_argument("--host")
    for name, what in (("send", "put a clip on the card"), ("stream", "feed the byte stream live")):
        p = sub.add_parser(name, help=what)
        p.add_argument("--host", required=True)
        p.add_argument("file")
    a = ap.parse_args()

    if a.command == "set":
        if a.password_file:
            with (sys.stdin if a.password_file == "-" else open(a.password_file)) as f:
                password = f.readline().rstrip("\r\n")
        else:
            password = getpass.getpass("Password for %s (empty for an open network): " % a.network)
        answer = usb_command(a.usb, set_command(a.network, password))
        print(answer)
        if not answer.startswith("saved"):
            return 1
        for _ in range(45):
            time.sleep(1)
            answer = usb_command(a.usb, "wifi status")
            if answer.startswith("connected"):
                print(answer)
                return 0
        print("%s\nstill not connected (err -2: no such network; -3: wrong password); the card keeps trying" % answer)
        return 1
    if a.command == "forget":
        answer = usb_command(a.usb, "wifi forget")
        print(answer)
        return 0 if answer.startswith("forgotten") else 1
    if a.command == "status":
        if a.usb:
            print(usb_command(a.usb, "wifi status"))
            return 0
        return report(*request(a.host, b"S", 0, []))
    if a.command == "send":
        with open(a.file, "rb") as f:
            blob = f.read()
        start = time.monotonic()
        answer = send_clip(a.host, blob)
        took = time.monotonic() - start
        print("%d bytes in %.2f s (%.0f KB/s)" % (len(blob), took, len(blob) / took / 1000))
        return report(*answer)
    if a.file == "-":
        return report(*stream(a.host, sys.stdin.buffer, None))
    with open(a.file, "rb") as f:               # (a named pipe has no length; nor does an empty file need one)
        return report(*stream(a.host, f, os.path.getsize(a.file) or None))


if __name__ == "__main__":
    sys.exit(main())
