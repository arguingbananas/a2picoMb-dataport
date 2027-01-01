"""Simulate dpsetup.bin: type on its keyboard, read its screen, with the firmware's own command code
(dataport/dp_cmd.c, infra/net/wifi_config.c, compiled for this computer) as the card.
Needs py65 and a C compiler: python3 tools/sim_dpsetup.py"""
import ctypes
import os
import subprocess
import sys
import tempfile

from py65.devices.mpu6502 import MPU
from py65.memory import ObservableMemory

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
CODE = open(os.path.join(HERE, "dpsetup.bin"), "rb").read()
SHIM = """
#include "dp_cmd.h"
#include "wifi_config.h"
static wifi_heard_t heard; static wifi_network_t net; static const char *line;
unsigned rd(unsigned r) { return dp_cmd_read(r); }
void wr(unsigned r, unsigned v) { dp_cmd_write(r, v); }
int take(void) { return !dp_cmd_take(&line) ? -1 : line ? (int)wifi_parse_slot(line, &heard, &net) : WIFI_CMD_BAD; }
const char *sent(void) { return line; }
const char *ssid(void) { return net.ssid; }
const char *pass(void) { return net.pass; }
void hear(const char *s, int rssi, int locked) { wifi_heard_add(&heard, (const uint8_t *)s, __builtin_strlen(s), rssi, locked); }
void scan(void) { wifi_heard_text(&heard, dp_cmd_text); dp_cmd_finish(DP_CMD_OK, dp_cmd_text); }
void unhear(void) { heard.n = 0; }
void finish(int ok, const char *s) { dp_cmd_finish(ok ? DP_CMD_OK : DP_CMD_REFUSED, s); }
int clean(void) { for (unsigned i = 0; i < sizeof dp_cmd_line; i++) if (dp_cmd_line[i]) return 0; return 1; }
"""
SET, FORGET, STATUS, SCAN, BAD = 1, 2, 3, 4, 5


def library():
    with tempfile.TemporaryDirectory() as d:
        c, so = os.path.join(d, "shim.c"), os.path.join(d, "shim.so")
        open(c, "w").write(SHIM)
        subprocess.run(["cc", "-shared", "-fPIC", "-O1", "-o", so, c, ROOT + "/dataport/dp_cmd.c", ROOT + "/infra/net/wifi_config.c",
                        "-I" + ROOT + "/tests/host/dp_stubs", "-I" + ROOT + "/dataport", "-I" + ROOT + "/infra/net"], check=True)
        lib = ctypes.CDLL(so)
    for f in (lib.ssid, lib.pass_ if hasattr(lib, "pass_") else getattr(lib, "pass"), lib.sent):
        f.restype = ctypes.c_char_p
    return lib


LIB = library()
LIB_PASS = getattr(LIB, "pass")


class Card:
    """What wifi.c does, as far as the Apple II can tell. 'after' = the states that follow a new network."""
    def __init__(self, slot=5, features=9, version=1, network=b"", state=1, heard=(), after=(4,), error=0, refuse=None, slow=3, dead=False):
        self.slot, self.features, self.version, self.net, self.state = slot, features, version, network, state
        self.heard, self.after, self.error, self.refuse, self.slow, self.dead = heard, list(after), error, refuse, slow, dead
        self.attempts, self.set, self.commands, self.waiting, self.cmd = 0, None, [], 0, None
        LIB.wr(0xD, 3)
        LIB.take()

    def work(self):
        """Core 0's turn: every so many looks at $C0n8."""
        if self.dead:
            return
        if self.cmd is None:
            c = LIB.take()
            if c >= 0:
                self.cmd, self.waiting = c, self.slow * (20 if c == SCAN else 1)
                self.commands.append(c)
            return
        self.waiting -= 1
        if self.waiting > 0:
            return
        c, self.cmd = self.cmd, None
        if c == BAD:
            LIB.finish(0, b"bad command")
        elif c == SCAN and self.refuse:
            LIB.finish(0, self.refuse)
        elif c == STATUS:
            if self.set and self.after:
                self.state = self.after.pop(0)
                self.attempts += self.state == 2
            LIB.finish(1, b"%d\r%d\r%d\r-52\r%s\ra2pico-1234.local\r%s\r" % (
                self.state, self.attempts, self.error, b"192.168.1.50" if self.state == 4 else b"-", self.net))
        elif c == SCAN:
            LIB.unhear()
            for h in self.heard:
                LIB.hear(*h)
            LIB.scan()
        elif c == SET:
            self.set = (LIB.ssid(), LIB_PASS())
            self.net = self.set[0]
            LIB.finish(1, b"")
        elif c == FORGET:
            self.net, self.state = b"", 1
            LIB.finish(1, b"")


class Screen:
    """The text screen as the Monitor's COUT1 writes it; lower case stands for inverse here."""
    def __init__(self, mem):
        self.mem = mem
        self.home()

    def home(self):
        self.rows = [[" "] * 40 for _ in range(24)]
        self.mem[0x24] = self.mem[0x25] = 0

    def out(self, a):
        assert a & 0x80, "a character without its high bit"
        h, v, c = self.mem[0x24], self.mem[0x25], chr(a & 0x7F)
        if c == "\r":
            h, v = 0, v + 1
        elif c >= " ":
            assert c <= "_", "%r isn't on an Apple II+'s screen" % c
            self.rows[v][h] = c if self.mem[0x32] == 0xFF else {" ": "#"}.get(c, c.lower() if c.isalpha() else "<%s>" % c)
            h += 1
            if h == 40:
                h, v = 0, v + 1
        assert v < 24, "the screen scrolls"
        self.mem[0x24], self.mem[0x25] = h, v

    def text(self):
        return "\n".join("".join(r).rstrip() for r in self.rows).rstrip()


def run(card, keys, machine=0xEA, steps=6000000):
    """Type 'keys' (one string per key wait is fine: it types on). Returns the screens, one for each key it waited for."""
    mem = ObservableMemory()
    mem[0x6000:0x6000 + len(CODE)] = list(CODE)
    screen, shots, strays, claimed = Screen(mem), [], [], []
    keys = list(keys)
    mem[0xFBB3] = machine
    cs = card.slot

    def slots(a):
        s, off = (a >> 8) & 7, a & 0xFF
        claimed.append(s)
        if s != cs or not 0x10 <= off < 0x40:
            return (a * 7) & 0xFF
        return (b"A2D3" + bytes([card.version, card.features]) + bytes(42))[off - 0x10]

    def devsel(a):
        r = a & 0xF
        if (a >> 4) - 0xC08 != cs or r not in (8, 9, 0xC, 0xD):
            strays.append(a)
            return 0
        if r in (8, 9):
            card.work()
            return LIB.rd(r)
        return 0xA0                                 # (an indexed store reads first)

    def devsel_write(a, v):
        r = a & 0xF
        if (a >> 4) - 0xC08 != cs or r not in (0xC, 0xD):
            strays.append(a)
        else:
            LIB.wr(r, v)

    mem.subscribe_to_read(range(0xC100, 0xC800), slots)
    mem.subscribe_to_read([0xCFFF], lambda a: claimed.clear() or 0)
    mem.subscribe_to_read(range(0xC080, 0xC100), devsel)
    mem.subscribe_to_write(range(0xC080, 0xC100), devsel_write)
    mem.subscribe_to_write([x for x in range(0x10000) if not (6 <= x < 10 or x in (0x24, 0x25, 0x32) or 0x100 <= x < 0x200
                                                            or 0x6000 <= x < 0x7000 or 0xC080 <= x < 0xC100 or x == 0xC010)],
                           lambda a, v: strays.append(a))
    mpu = MPU(memory=mem, pc=0x6000)
    mpu.stPush(0x02)
    mpu.stPush(0xFF)
    dots = 0
    for _ in range(steps):
        pc = mpu.pc
        if pc == 0x0300:
            break
        if pc == 0x6003:                            # getkey
            shots.append(screen.text())
            assert keys, "it waits for another key:\n" + shots[-1]
            mpu.a = ord(keys.pop(0)) | 0x80
        elif pc == 0x6006:                          # ifkey: '\0' in the keys is one pressed while it waits
            dots += 1
            mpu.p = mpu.p & ~1 | (bool(keys) and keys[0] == "\0")
        elif pc in (0xFB2F, 0xFC22):                # INIT, VTAB
            pass
        elif pc == 0xFC58:
            screen.home()
        elif pc == 0xFDF0:
            if mpu.a != 0x87:
                screen.out(mpu.a)
        elif pc == 0xFCA8:
            mpu.a = 0
        else:
            mpu.step()
            continue
        mpu.inst_0x60()                             # (a routine replaced here returns at once)
    else:
        raise AssertionError("it doesn't end:\n" + screen.text())
    assert not mpu.p & 1, "carry set on return"
    assert not strays, ["$%04X" % s for s in strays[:8]]
    assert not keys, "it ended before %r" % keys
    assert not claimed, "$C800 is still claimed"
    assert not any(mem[0x6F00:0x6F40]), "the password is still in memory"
    assert LIB.clean(), "the card still has the last command"
    assert screen.text() == "", "the screen isn't clear at the end"
    return shots


def check(name, ok, got=""):
    print("  %-66s %s" % (name, "ok" if ok else "FAILED\n%s" % (got,)))
    if not ok:
        sys.exit(1)


def line(text, screen):
    return text in [x.rstrip() for x in screen.split("\n")]


NETS = [(b"HomeNet", -40, 1), (b"cafe_guest", -60, 0), (b"Jo's `{|}~\xC3\xA9", -70, 1)]
CR, ESC, LEFT, CTRL_X = "\r", "\x1b", "\x08", "\x18"

for s in range(1, 8):
    shots = run(Card(slot=s), "4")
    check("a card in slot %d" % s, "NO NETWORK CHOSEN" in shots[0], shots[0])
check("no card", "NO DATA PORT CARD" in run(Card(slot=0), "x")[0])
check("old firmware, and firmware without Wi-Fi", "NO WI-FI SETUP" in run(Card(version=0), "x")[0]
      and "NO WI-FI SETUP" in run(Card(features=7), "x")[0])
shots = run(Card(network=b"HomeNet", state=4), "334")
check("connected: the menu shows it", line("WI-FI    CONNECTED", shots[0]) and line("NETWORK  hOMEnET", shots[0])
      and line("ADDRESS  192.168.1.50", shots[0]) and line("CARD     A2PICO-1234.LOCAL", shots[0])
      and line("SIGNAL   -52 DBM", shots[0]) and shots[0] == shots[2], shots[0])
for error, words in ((-3, "WRONG PASSWORD"), (-2, "NETWORK NOT FOUND"), (-1, "UNABLE TO CONNECT. CHECK THE PASSWORD"), (-23, "UNABLE TO CONNECT. CHECK THE PASSWORD"), (2, "THE ROUTER GAVE NO ADDRESS")):
    check("not connected, error %d" % error, line(words, run(Card(network=b"x", state=2, error=error), "4")[0]))
check("no radio", "NO RADIO" in run(Card(state=0), "4")[0])

c = Card(heard=NETS)
shots = run(c, "1a" + ESC + "SECRET" + ESC + "4" + ESC + "3 1!" + CR + "4")
check("the list", all(line(x, shots[1]) for x in ("A * hOMEnET", "B   CAFE_GUEST", "C * jO'S <4><5><6><7><8>??")), shots[1])
check("a password with a capital, a back quote and an underscore", c.set == (b"HomeNet", b"Secret`_ 1!"), c.set)
check("... as it is shown", "sECRET<4>_ 1!#" in shots[-2], shots[-2])
check("... and then connected", "CONNECTED" in shots[-1] and "hOMEnET" in shots[-1], shots[-1])
check("... with no trace of it on the next screens", "ECRET" not in shots[-1])
c = Card(heard=NETS)
run(c, "1b4")
check("an open network needs no password", c.set == (b"cafe_guest", b""), c.set)
c = Card(heard=NETS)
run(c, "1C" + "PASSWORD" + CR + "4")
check("one with a name the screen can't show", c.set == (NETS[2][0], b"password"), c.set)
c = Card(heard=NETS)
shots = run(c, "1d9@" + ESC + "4")
check("letters that aren't in the list do nothing; ESC goes back", c.set is None and SET not in c.commands)
c = Card(heard=NETS)
shots = run(c, "1aSECRETWORD" + CTRL_X + "4")
check("ctrl-X gives up, and nothing is sent", c.set is None and "ECRET" not in shots[-1])
c = Card(heard=NETS)
shots = run(c, "1aABC" + CR + LEFT * 5 + "ABCDEFG" + CR + "XY" + LEFT + "H" + LEFT + CR + "4")
check("too short isn't taken; the left arrow takes back", c.set == (b"HomeNet", b"abcdefgx"), c.set)
c = Card(heard=NETS)
run(c, "1a" + "0123456789" * 7 + CR + "4")
check("63 characters, and no more", c.set[1] == (b"0123456789" * 7)[:63], c.set)
every = "".join(chr(x) for x in range(32, 127))
for part in (every[:63], every[63:]):                         # all there is, as an Apple II+ has to type it
    typed = "".join(ESC + str(1 + "[\\_`{|}~".index(x)) if x in "[\\_`{|}~" else ESC + x if "A" <= x <= "Z" else x.upper() for x in part)
    c = Card(heard=NETS)
    shots = run(c, "1a" + typed + CR + "4")
    check("every character from %r to %r" % (part[0], part[-1]), c.set[1] == part.encode(), c.set)
    c = Card(heard=NETS)
    run(c, "1a" + part + CR + "4", machine=6)
    check("... as a IIe types them", c.set[1] == part.encode(), c.set)
c = Card(heard=NETS)
run(c, "1a" + ESC + "secret" + ESC + "4xy" + "\x7f" + "zz" + CR + "4", machine=6)
check("ESC and DELETE on a IIe", c.set[1] == b"Secret`xzz", c.set)
check("... whose help leaves out the small letters", "LETTERS ARE SMALL" in shots[2] and "LETTERS ARE SMALL" not in run(Card(heard=NETS), "1a" + CTRL_X + "4", machine=6)[2])

c = Card(heard=[])
shots = run(c, "10" + CR + ESC + "HIDDEN" + CR + "PASSWORD" + CR + "4")
check("a network that doesn't show itself", c.set == (b"Hidden", b"password") and "NO NETWORKS HEARD" in shots[1], c.set)
c = Card()
run(c, "10" + "W" * 33 + CR + "ABC" + CR + LEFT * 3 + CR + "4")
check("... with the longest name, and open; 3 characters are no password", c.set == (b"w" * 32, b""), c.set)
c = Card()
run(c, "10ABC" + CTRL_X + "10ABC" + CR + "DEF" + CTRL_X + "4")
check("... given up at the name, or at the password", c.set is None)
many = [(b"%02d" % i + b"W" * 30, -30 - i, 1) for i in range(20)]
c = Card(heard=many)
shots = run(c, "1p" + "PASSWORD" + CR + "4")
check("the longest list, all on one screen, and its last one", c.set[0] == many[15][0] and shots[1].count("\n") < 24 and "\nP *" in shots[1], shots[1])
long = shots[2]
check("... and the longest name on the password's screen", "CTRL-X" in long, long)

c = Card(heard=NETS, after=(2, 3, 3, 2, 3, 3, 2), error=-3)
c.attempts = -1
shots = run(c, "1aPASSWORD" + CR + "x4")
check("a wrong password is said after both attempts", "WRONG PASSWORD" in shots[-2] and "GOES ON TRYING" in shots[-2] and not c.after, shots[-2])
c = Card(heard=NETS, after=(3,) * 500)
shots = run(c, "1aPASSWORD" + CR + "\0" + "4")
check("a key stops the waiting", "CONNECTING" in shots[-1], shots[-1])
c = Card(heard=NETS, refuse=b"a computer is using the card")
shots = run(c, "1x2y4")
check("the card's reason for a refusal", "REFUSED: A COMPUTER IS USING THE CARD" in shots[1] and FORGET in c.commands, shots[1])
c = Card(network=b"HomeNet", state=4)
shots = run(c, "2n4")
check("forget: only with Y", FORGET not in c.commands and c.net)
run(c, "2Y4")
check("... and then it does", FORGET in c.commands and not c.net)
shots = run(Card(dead=True), "4", steps=80000000)
check("a card that doesn't answer", "DOES NOT ANSWER" in shots[0], shots[0])
print("dpsetup: all checks passed (%d bytes)" % len(CODE))
