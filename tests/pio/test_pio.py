#!/usr/bin/env python3
"""Tests of the firmware's own PIO programs and DMA (the PHI0 cycle counter and the $C800 DMA window)
against a simulated Apple II bus, with no card.

It loads the built ELF into Unicorn (an emulated Cortex-M33), runs the firmware's own setup
(phi0_counter_init(), dpw_init()) and its bus loop on Core 1 (board()), and connects pio2 and the DMA
controller to piosim.py. So the programs, state machine settings and DMA channels are the built ones.
A simulated Apple II then makes bus accesses on the GPIO pins.

  python3 tests/pio/test_pio.py build/a2picoMb-USB-DEV_x.elf

What it can't show: electrical timing (the DMA's latency here is nominal; tests/hardware/
dpwindow_check.py measures the margin on an Apple II), the a2pico library's own state machines on
pio0 (their FIFOs are stand-ins), or both cores and the PIO running at the same moment: the state
machines stand still while Core 1's code runs.
Exit status 1 on failure. Needs: unicorn, pyelftools (tests/timing/requirements.txt).

SPDX-License-Identifier: MIT
"""
import os, sys
from elftools.elf.elffile import ELFFile
from elftools.elf.constants import SH_FLAGS
from unicorn import Uc, UC_ARCH_ARM, UC_MODE_THUMB, UC_MODE_MCLASS, UC_HOOK_CODE, UcError
from unicorn.arm_const import UC_ARM_REG_SP, UC_ARM_REG_LR, UC_ARM_REG_PC, UC_ARM_REG_R0, UC_CPU_ARM_CORTEX_M33
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from piosim import Pio, Dma

SRAM, PIO0, PIO2, DMA = 0x20000000, 0x50200000, 0x50400000, 0x50000000
STOP_PC = 0x200FF000                     # a 'b .' that called functions return to
SM_ADDR, SM_READ, SM_WRITE = 0, 1, 2     # the a2pico library's state machines on pio0
RW_BIT = 0x100000                        # its address word: a read
PHI0, A0, RW, ENBL = 1, 2, 22, 26        # GPIOs (a2pico2.pio)
CYCLE, HIGH = 220, 110                   # system clocks in a PHI0 cycle at 225 MHz, and its high half


class Firmware:
    def __init__(self, path):
        self.elf = ELFFile(open(path, "rb"))
        self.sym = {s.name: (s["st_value"], s["st_size"])
                    for s in self.elf.get_section_by_name(".symtab").iter_symbols() if s.name}
        self.uc = uc = Uc(UC_ARCH_ARM, UC_MODE_THUMB | UC_MODE_MCLASS)
        uc.ctl_set_cpu_model(UC_CPU_ARM_CORTEX_M33)
        uc.mem_map(0x00000000, 0x10000)
        uc.mem_map(0x10000000, 0x01000000)
        uc.mem_map(SRAM, 0x00100000)
        uc.mem_map(0xE0000000, 0x00100000)
        for sec in self.elf.iter_sections():
            if sec["sh_flags"] & SH_FLAGS.SHF_ALLOC and sec["sh_type"] == "SHT_PROGBITS" and sec["sh_size"]:
                uc.mem_write(sec["sh_addr"], sec.data())
        self.drop_gpio_coprocessor()
        uc.mem_write(STOP_PC, b"\xfe\xe7")
        vec, end = self.sym["__vectors"][0], self.sym["__vectors_end"][0]      # as the SDK's start-up does
        uc.mem_write(self.sym["ram_vector_table"][0], bytes(uc.mem_read(vec, end - vec)))
        uc.mem_write(0xE000ED08, self.sym["ram_vector_table"][0].to_bytes(4, "little"))
        self.pio = Pio()
        self.dma = Dma(self.bus_read, self.bus_write,
                       lambda n: 20 <= n < 24 and bool(self.pio.sm[n - 20].rx))    # DREQ_PIO2_RX0-3
        self.accesses, self.data, self.driven = [], [], []
        self.polls, self.poll_limit = 0, 0
        self.steps = self.inject_at = self.hit = None
        uc.hook_add(UC_HOOK_CODE, self.on_code)      # once, before any code is translated: a hook added
                                                     # later isn't called for blocks already run
        uc.mmio_map(PIO0, 0x4000, self.pio0_read, None, self.pio0_write, None)
        uc.mmio_map(PIO2, 0x4000, lambda u, o, s, d: self.pio.read(o), None, lambda u, o, s, v, d: self.pio.write(o, v), None)
        uc.mmio_map(DMA, 0x4000, lambda u, o, s, d: self.dma.read_reg(o), None, lambda u, o, s, v, d: self.dma.write_reg(o, v), None)
        uc.mmio_map(0xD0000000, 0x1000, lambda u, o, s, d: 1 if 0x100 <= o < 0x180 else 0, None, lambda *a: None, None)
        for lo, hi in ((0x40000000, DMA), (DMA + 0x4000, PIO0), (PIO0 + 0x4000, PIO2), (PIO2 + 0x4000, 0x60000000)):
            uc.mmio_map(lo, hi - lo, lambda *a: 0, None, lambda *a: None, None)

    def drop_gpio_coprocessor(self):
        """GPIO coprocessor instructions (p0: a2pico_irq) aren't in Unicorn: mcrr/mcr p0 -> nop.w."""
        for sec in self.elf.iter_sections():
            if sec["sh_flags"] & SH_FLAGS.SHF_EXECINSTR and sec["sh_type"] == "SHT_PROGBITS":
                a, code = sec["sh_addr"], sec.data()
                i = 0
                while i + 4 <= len(code):
                    h1, h2 = int.from_bytes(code[i:i + 2], "little"), int.from_bytes(code[i + 2:i + 4], "little")
                    wide = h1 >> 11 in (0x1D, 0x1E, 0x1F)
                    if wide and h2 >> 8 & 15 == 0 and (h1 & 0xFFE0 == 0xEC40 or h1 & 0xFF00 == 0xEE00 and h2 & 0x10):
                        self.uc.mem_write(a + i, b"\xaf\xf3\x00\x80")
                    i += 4 if wide else 2

    # --- the bus the DMA sees ---
    def bus_read(self, addr, size):
        if addr >> 12 == PIO2 >> 12:
            return self.pio.read(addr & 0xFFF)
        return int.from_bytes(self.uc.mem_read(addr, size), "little")

    def bus_write(self, addr, size, v):
        if addr >> 12 == DMA >> 12:
            self.dma.write_reg(addr & 0xFFF, v)
        elif addr == PIO0 + 0x10 + 4 * SM_READ:
            self.driven.append((v & 0xFF, "dma"))
        else:
            self.uc.mem_write(addr, v.to_bytes(size, "little"))

    # --- pio0: the a2pico library's FIFOs, as stand-ins ---
    def pio0_read(self, uc, off, size, _):
        off &= 0xFFF
        if off == 0x004:
            if not self.accesses:
                self.polls += 1
                if self.polls > self.poll_limit:
                    uc.emu_stop()
            return 0xF << 24 | (0xF & ~(bool(self.accesses) << SM_ADDR | bool(self.data) << SM_WRITE)) << 8
        if off == 0x020 + 4 * SM_ADDR:
            self.steps = 0
            return self.accesses.pop(0)
        if off == 0x020 + 4 * SM_WRITE:
            return self.data.pop(0) if self.data else 0
        return 0

    def pio0_write(self, uc, off, size, v, _):
        if off & 0xFFF == 0x010 + 4 * SM_READ:
            self.driven.append((v & 0xFF, "core 1"))

    # --- running code ---
    def emulate(self, pc):
        try:
            self.uc.emu_start(pc | 1, STOP_PC)
        except UcError as e:
            sys.exit("emulation error at $%08X: %s" % (self.uc.reg_read(UC_ARM_REG_PC), e))

    def call(self, name, *args):
        """Call a firmware function as an interrupt would: every register is put back afterwards."""
        ctx = self.uc.context_save()
        self.uc.reg_write(UC_ARM_REG_SP, (self.uc.reg_read(UC_ARM_REG_SP) or SRAM + 0x81000) - 0x200 & ~7)
        self.uc.reg_write(UC_ARM_REG_LR, STOP_PC | 1)
        for i, v in enumerate(args):
            self.uc.reg_write(UC_ARM_REG_R0 + i, v)
        self.emulate(self.sym[name][0])
        r0 = self.uc.reg_read(UC_ARM_REG_R0)
        self.uc.context_restore(ctx)
        return r0

    def on_code(self, uc, addr, size, _):
        if self.steps is not None:
            if self.steps == self.inject_at and self.hit is None:
                self.hit = addr
                uc.emu_stop()
            self.steps += 1

    def start_core1(self):
        self.uc.reg_write(UC_ARM_REG_SP, SRAM + 0x82000)
        self.uc.reg_write(UC_ARM_REG_LR, STOP_PC | 1)
        self.polls, self.poll_limit = 0, 100
        self.emulate(self.sym["board"][0])

    def core1(self, inject_at=None, interrupt=None):
        """Let board() take what is waiting and idle until it has done all its work (100 polls of the
        address FIFO). interrupt() runs before the inject_at'th instruction after it took the access.
        Returns the number of instructions from there to the end."""
        self.polls, self.steps = 0, None
        self.inject_at, self.hit = inject_at, None
        self.emulate(self.uc.reg_read(UC_ARM_REG_PC))
        steps, self.inject_at = self.steps, None
        if self.hit is not None:
            interrupt()
            self.polls = 0
            self.emulate(self.hit)
        self.steps = None
        return steps

    def get(self, name, size=None):
        a, n = self.sym[name]
        return int.from_bytes(self.uc.mem_read(a, size or n), "little")

    def put(self, name, v):
        a, n = self.sym[name]
        self.uc.mem_write(a, (v & (1 << 8 * n) - 1).to_bytes(n, "little"))

    # --- the Apple II ---
    def clocks(self, n, gpio):
        self.pio.gpio = gpio
        for _ in range(n):
            self.pio.step()
            self.dma.step()

    def cycle(self, addr=0x0000, read=True, data=0, selected=None, core1=True, ring=False):
        """One 6502 cycle. The card is selected (ENBL low while PHI0 is high) for $C0D0-$C0DF,
        $C500-$C5FF and $C800-$CFFF (slot 5). Returns the bytes the card drove."""
        if selected is None:
            selected = addr & 0xFFF0 == 0xC0D0 or addr >> 8 == 0xC5 or addr >> 11 == 0x19
        self.driven = []
        pins = (addr & 0xFFFF) << A0 | read << RW
        self.clocks(30, pins & ~(0xFFF << A0) | 1 << ENBL)                  # the old cycle's end
        self.clocks(CYCLE - HIGH - 30, pins | 1 << ENBL)
        if ring:                                                             # PHI0 rings as it rises
            for _ in range(3):
                self.clocks(3, pins | 1 << ENBL | 1 << PHI0)
                self.clocks(3, pins | 1 << ENBL)
        self.clocks(8, pins | 1 << ENBL | 1 << PHI0)
        self.clocks(HIGH - 8 - (18 if ring else 0), pins | (not selected) << ENBL | 1 << PHI0)
        if ring:                                                             # and as it falls
            for _ in range(3):
                self.clocks(3, pins | 1 << ENBL)
                self.clocks(3, pins | 1 << ENBL | 1 << PHI0)
        self.clocks(1, pins | 1 << ENBL)
        if selected and core1:
            self.accesses.append(addr & 0xFFF | (RW_BIT if read else 0))
            if not read:
                self.data.append(data)
            self.core1()
        return [b for b, _ in self.driven]


failures = 0


def check(ok, what):
    global failures
    failures += not ok
    print("  %-4s %s" % ("ok" if ok else "FAIL", what))


def test_phi0(fw):
    fw.cycle(), fw.cycle()
    start = fw.get("phi0_mirror")
    for _ in range(300):
        fw.cycle()
    check((start - fw.get("phi0_mirror")) & 0xFFFFFFFF == 300, "the PHI0 counter counts 300 cycles as 300")
    start = fw.get("phi0_mirror")
    for _ in range(99):
        fw.cycle(ring=True)
    fw.cycle()                          # a clean one last, as before the first: the mirror lags by some clocks
    check((start - fw.get("phi0_mirror")) & 0xFFFFFFFF == 100, "and 100 cycles, 99 of them ringing on both edges, as 100")


def fill_ring(fw):
    """Every byte of the ring tells its block and offset apart from its neighbours'."""
    base, n = fw.sym["dp_ring"]
    ring = bytes((i * 7 + (i >> 10) * 29 + (i >> 8)) & 0xFF for i in range(n))
    fw.uc.mem_write(base, ring)
    fw.put("dp_nframes", 100)
    fw.put("dp_ring_wr", 64)
    fw.put("dp_ring_ack", fw.get("dp_ring_req"))
    return ring


def claim(fw):
    fw.cycle(0xC510)


def shows(fw, ring, block, offsets=(0, 1, 2, 255, 256, 511, 512, 1022, 1023)):
    return all(fw.cycle(0xC800 + o) == [ring[block * 1024 + o]] for o in offsets)


def silent(fw):
    return all(fw.cycle(0xC800 + o) == [] for o in (0, 1, 0x155, 0x2AA, 0x3FF))


def test_window(fw, ring):
    check(silent(fw), "$C800 isn't answered before the window is claimed")
    claim(fw)
    check(fw.get("dp_active") == 1 and shows(fw, ring, 0), "a claim ($C510) opens it on block 0")
    check(shows(fw, ring, 0, range(1024)), "all of $C800-$CBFF reads the block, one byte a read")
    check(all(fw.cycle(a, read=False) == [] for a in (0xC800, 0xC955, 0xCBFF)), "writes there drive nothing")
    check(all(fw.cycle(a, selected=False) == [] for a in (0x0800, 0x2955, 0xD800, 0xE8AA)), "nor do reads elsewhere")
    others = all(fw.cycle(a, core1=False, selected=True) == []
                 for page in (0xC000, 0xC400, 0xCC00) for a in range(page, page + 0x400, 37))
    check(others, "the window's state machine leaves $C0xx, $C5xx and $CC00-$CFFF alone")
    ok = True
    for block in range(1, 64):
        fw.cycle(0xC0D0, read=False)
        if block < 63:
            ok &= shows(fw, ring, block, (0, 1023))
    check(ok, "$C0D0 moves to the next block, in time for the very next read (62 blocks)")
    fw.cycle(0xCFFF)
    check(silent(fw), "a read of $CFFF gives it up")
    claim(fw)
    fw.cycle(0xCFFF, read=False)
    check(silent(fw), "so does a write to $CFFF")

    test_programs(fw, ring)


def test_programs(fw, ring):
    """$C53F shows the card's own programs in place of the clip."""
    base, n = fw.sym["dp_programs"]
    programs = bytes(fw.uc.mem_read(base, n))
    check(n % 1024 == 0 and base % 1024 == 0 and programs[:1] == b"\xD8", "the programs: %d whole KB" % (n // 1024))
    claim(fw)
    block = fw.get("dp_rd") % 64
    fw.cycle(0xC53F)
    ok = True
    for kb in range(n // 1024):
        ok &= shows(fw, programs, kb)
        fw.cycle(0xC0D0, read=False)
    check(ok, "after $C53F the window shows all of them, $C0D0 going on")
    fw.cycle(0xC0D1, read=False)
    check(shows(fw, programs, 0), "$C0D1 goes back to the first KB")
    claim(fw)
    check(shows(fw, ring, block), "$C510 shows the clip's block again")
    fw.cycle(0xC53F)
    fw.call("handler", 1)
    fw.call("handler", 0)
    fw.core1()
    check(silent(fw) and not fw.get("dp_programs_shown"), "/RESET ends it")
    fw.cycle(0xC53F)
    fw.cycle(0xCFFF)
    check(silent(fw) and not fw.get("dp_programs_shown"), "so does $CFFF")


def test_reset(fw, ring):
    claim(fw)
    block = fw.get("dp_rd") % 64
    check(shows(fw, ring, block), "claimed again")
    fw.call("handler", 1)
    check(all(fw.cycle(0xC800 + o, core1=False) == [] for o in (0, 1, 1023)), "/RESET low: no answers at once")
    fw.call("handler", 0)
    check(all(fw.cycle(0xC800 + o, core1=False) == [] for o in (0, 1, 1023)), "/RESET high: none before Core 1 has run")
    fw.core1()
    check(silent(fw), "nor after")
    claim(fw)
    check(shows(fw, ring, block), "and a new claim works")


def test_reset_anywhere(fw, ring):
    """A /RESET pulse too short for Core 1 to notice (both edges' handlers back to back), and its falling
    edge alone with the rising one after Core 1 has gone idle, before every instruction of each access
    that moves the window. Whenever it comes, the card must not answer $C800 afterwards."""
    for name, addr, read, claimed in (("a claim", 0xC510, True, False), ("a claim for the programs", 0xC53F, True, False), ("$C0D0", 0xC0D0, False, True),
                                      ("$C0D1", 0xC0D1, False, True), ("$CFFF", 0xCFFF, True, True)):
        for pulse in ("a short pulse", "a long one"):
            def interrupt():
                fw.call("handler", 1)
                if pulse == "a short pulse":
                    fw.call("handler", 0)
            bad, n, at = [], None, 0
            while n is None or at < n:
                fw.cycle(0xCFFF)
                fw.put("dp_rd", 5)
                fw.put("dp_cur", fw.sym["dp_ring"][0] + 5 * 1024)
                fw.put("dp_ring_ack", fw.get("dp_ring_req"))
                if claimed:
                    claim(fw)
                fw.accesses.append(addr & 0xFFF | (RW_BIT if read else 0))
                if not read:
                    fw.data.append(0)
                if n is None:
                    n = fw.core1()                       # how many instructions there are to interrupt
                    continue
                fw.core1(at, interrupt)
                if pulse == "a long one":
                    fw.call("handler", 0)
                    fw.core1()
                # a program that never touches the card's own addresses: $C800 only
                if any(fw.cycle(0xC800 + o) for o in (3, 700)):
                    bad.append(at)
                at += 1
            check(n > 50 and not bad, "%s of /RESET at any of the %d instructions from %s on leaves $C800 alone%s" % (
                pulse, n, name, "" if not bad else ": answered after %d of them (first: %d)" % (len(bad), bad[0])))


def test_no_enbl(fw, ring):
    """A board with neither radio nor SD card (an A2Pico2 Lite without the radio) has no ENBL."""
    fw.call("dpw_check_board")
    if fw.get("dpw_core1_mask") != 0x400:
        return check(False, "dpw_check_board() leaves a board with ENBL as it is")
    fw.put("a2_lite", 1)
    fw.put("a2_radio", 0)
    fw.call("dpw_check_board")
    if fw.get("dpw_core1_mask") != 0x800:
        return check(False, "dpw_check_board() gives the whole window to Core 1")
    claim(fw)
    block, ok = fw.get("dp_rd") % 64, True
    for o in range(0, 1024, 93):
        ok &= fw.cycle(0xC800 + o) == [ring[block * 1024 + o]] and fw.driven[0][1] == "core 1"
    check(ok, "without ENBL, Core 1 alone answers $C800-$CBFF")
    for _ in range(6):
        fw.cycle(0xC0D1, read=False)
    fw.cycle(0xCFFF)
    check(silent(fw), "and $CFFF still gives it up")


def main():
    if len(sys.argv) != 2 or sys.argv[1].startswith("-"):
        sys.exit(__doc__)
    fw = Firmware(sys.argv[1])
    window = "dpw_init" in fw.sym
    print("%s%s" % (os.path.basename(sys.argv[1]), " (DMA window)" if window else ""))
    if "phi0_counter_init" not in fw.sym:
        print("  no PIO programs of ours in this build (USB self-test)")
        return
    fw.call("phi0_counter_init")
    if window:
        fw.call("dpw_init")
    fw.start_core1()
    test_phi0(fw)
    if window:
        ring = fill_ring(fw)
        test_window(fw, ring)
        test_reset(fw, ring)
        test_reset_anywhere(fw, ring)
        test_no_enbl(fw, ring)
    print("result: %s" % ("FAIL: %d checks" % failures if failures else "ok"))
    sys.exit(bool(failures))


if __name__ == "__main__":
    main()
