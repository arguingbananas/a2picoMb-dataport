"""Put the Apple II programs that the card itself carries into dataport/dp_programs.h (see dpboot.s).

  python3 tools/make_programs.py            writes it: after changing one of them
  python3 tools/make_programs.py --check    ends with status 1 if it isn't up to date (CI)
Needs cc65 (cl65). The header is in git, so that building the firmware doesn't need it.
"""
import os
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "..", "dataport", "dp_programs.h")
BOOT = 0x150                                    # room for dpboot; then the directory (DIR in dpboot.s)
DIRECTORY = 16
# In the order of their numbers in dpmenu.s. The Wi-Fi ones last: other builds leave them out.
PROGRAMS = (("dpmenu", "dpplay.cfg", False), ("dpplay2", "dpplay.cfg", False), ("dpplayd", "mv.cfg", False),
            ("dpsetup", "dpsetup.cfg", True), ("dpinfo", "dpplay.cfg", False),
            ("dpa2kit", "dpplay.cfg", False))


def assemble(name, cfg, slot):
    with tempfile.TemporaryDirectory() as d:
        out = os.path.join(d, "out.bin")
        source = os.path.join(d, name + ".s")          # (a copy: cl65 leaves its .o next to it)
        shutil.copy(os.path.join(HERE, name + ".s"), source)
        subprocess.run(["cl65", "-t", "none", "-C", os.path.join(HERE, cfg), "--asm-define", "SLOT=%d" % slot,
                        "--bin-include-dir", HERE,
                        "-o", out, source], check=True)
        return open(out, "rb").read()


def relocate(name, cfg):
    """The program for slot 0, and the places that depend on the slot: [(offset, add the number itself)]."""
    base, one = assemble(name, cfg, 0), assemble(name, cfg, 1)
    places = []
    for i, (a, b) in enumerate(zip(base, one)):
        if b != a:
            assert b - a in (1, 16), "%s+%d depends on the slot in a way dpboot can't follow" % (name, i)
            places.append((i, b - a == 1))
    for slot in range(1, 8):
        code = bytearray(base)
        for i, number in places:
            code[i] += slot if number else slot * 16
        assert bytes(code) == assemble(name, cfg, slot), "%s for slot %d" % (name, slot)
    return base, places


def image():
    """(everything a build without Wi-Fi has, what Wi-Fi adds)."""
    boot = assemble("dpboot", "dpboot.cfg", 0)
    assert len(boot) <= BOOT
    body, where = [b"", b""], {}
    for wifi in (False, True):
        for number, (name, cfg, w) in enumerate(PROGRAMS):
            if w != wifi:
                continue
            code, places = relocate(name, cfg)
            assert name != "dpmenu" or len(code) <= 0x400
            where[number] = BOOT + DIRECTORY + len(body[0]) + len(body[1])
            body[wifi] += (0x10000 - len(code)).to_bytes(2, "little") + code
            body[wifi] += b"".join((i | add << 15).to_bytes(2, "little") for i, add in places) + b"\xFF\xFF"
    directory = b"".join(where[n].to_bytes(2, "little") for n in range(len(PROGRAMS)))
    return boot.ljust(BOOT, b"\0") + directory.ljust(DIRECTORY, b"\0") + body[0], body[1]


def header():
    base, wifi = image()

    def rows(data):
        return "".join("    " + "".join("0x%02X," % b for b in data[i:i + 20]) + "\n" for i in range(0, len(data), 20))

    return ("// The Apple II programs on the card: made by tools/make_programs.py from tools/*.s (MIT). Don't edit.\n"
            "#define DP_PROGRAMS_BASE %d\n#define DP_PROGRAMS_WIFI %d\n#define DP_PROGRAMS_BYTES \\\n" % (len(base), len(wifi))
            + rows(base).replace("\n", " \\\n") + "\n#define DP_PROGRAMS_WIFI_BYTES \\\n" + rows(wifi).replace("\n", " \\\n") + "\n")


if __name__ == "__main__":
    text = header()
    if sys.argv[1:] == ["--check"]:
        if open(OUT).read() != text:
            sys.exit("dataport/dp_programs.h isn't up to date: run tools/make_programs.py")
    elif sys.argv[1:]:
        sys.exit(__doc__)
    else:
        open(OUT, "w").write(text)
    b, w = image()
    print("programs on the card: %d bytes, %d more with Wi-Fi" % (len(b), len(w)))
