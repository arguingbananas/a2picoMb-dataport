#!/usr/bin/env python3
"""Worst-case Apple II read latency of the built firmware, measured in an emulated Cortex-M33.

The Apple II gives a card about 350 ns (79 cycles at 225 MHz; it was 70 at 200) from the
select edge to put read data on the bus. On Core 1, board() polls the PIO address FIFO and, while
it waits, does the work that has fallen due one step at a time: a timer time-out (the timers are
worked out from the PHI0 cycle count, phi0_mirror, so there is no work on the cycles in between),
the IRQ line. A read that arrives just after a step has started waits for that step. This test
loads the firmware ELF into Unicorn, emulates the PIO0 registers board() uses (FSTAT, RXF, TXF,
IRQ) and the SIO, runs board() to its idle loop, then for each timer state (timers due now or not)
drops a read of $Cn02 into the address FIFO d cycles later, for every d, and measures the cycles
until the data is pushed to the read state machine's TX FIFO. It then does the same for the timer
registers ($Cn04, $Cn05, $Cn08, $Cn0D), whose reads work out the count and catch up a time-out
that falls in their own cycle.
In a data port build (A2PICOMB_DATAPORT) it then does the same for the data port's reads: the $C0nE
byte stream, the $C800 window, the $Cn10 ID and the $C0n2/$C0nA status registers.
A build with A2PICOMB_DMA_WINDOW answers $C800-$CBFF by DMA, not Core 1: there it checks that Core 1
answers no $C800 read and measures the window row at $CC00, which Core 1 still serves.

Cycles are estimated from the instructions executed, with a simple Cortex-M33 model (see COST):
the same model for every build, so builds compare fairly; absolute numbers are estimates.

  python3 tests/timing/read_latency.py build/a2picoMb-USB-DEV_x.elf [--limit 96] [--budget 79] [--trace]

Pass/fail: every read's worst case, with or without timer events, must be within --limit cycles
(default 96: the slowest read of release 2026-12-11-dp2 by this same model, its IFR read, which
runs fine on the Apple II, at 200 MHz; that release ticked the timers on every cycle). Comparing with a
release measured by the same model holds whatever the model's absolute calibration. Each read
must also stay within --slack cycles (default 4) of its BASELINE entry below, so a regression
fails even while it is under --limit. What a timer
event adds over no timer due is reported, and how each data port read compares with the slowest
Mockingboard read. The absolute --budget (79 cycles at 225 MHz) is reported against the
estimate; add --strict to fail on it too. Exit status 1 on failure. Needs: unicorn, capstone, pyelftools (and a host C
compiler, to read the VIA struct offsets from mb_core/include).

SPDX-License-Identifier: MIT
"""
import argparse, os, subprocess, sys, tempfile
from elftools.elf.elffile import ELFFile
from elftools.elf.constants import SH_FLAGS
import capstone
from unicorn import Uc, UC_ARCH_ARM, UC_MODE_THUMB, UC_MODE_MCLASS, UC_HOOK_CODE, UC_HOOK_MEM_UNMAPPED, UcError
from unicorn.arm_const import UC_ARM_REG_SP, UC_ARM_REG_LR, UC_ARM_REG_PC, UC_CPU_ARM_CORTEX_M33

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
FLASH, SRAM, SRAM_SIZE = 0x10000000, 0x20000000, 0x00100000
PIO0, SIO = 0x50200000, 0xD0000000
SM_ADDR, SM_READ, SM_WRITE = 0, 1, 2
RW_BIT = 0x100000                      # a2pico.h, A2Pico2
READ_WORD = 0x502 | RW_BIT             # IOSEL read of $Cn02 (DDRB), offset 2 of the left VIA
STOP_PC = 0x200FF000                   # a 'b .' where board() would return to (it never does)

# Cortex-M33 cycle estimates per instruction class (ARM DDI 0553 / TRM orders of magnitude):
# data processing 1; load 2 (+2 for an APB/AHB peripheral like PIO, SIO is single-cycle);
# store 1 (+1 peripheral); push/pop/ldm/stm 1 + registers; taken branch +1 (pipeline refill).
COST = {"load": 2, "store": 1, "periph_load": 2, "periph_store": 1, "branch_taken": 1, "div": 6}


def via_offsets():
    src = ("#include <stdio.h>\n#include <stddef.h>\n#include \"mb_core.h\"\n"
           "#define F(f) printf(\"%s %zu\\n\", #f, offsetof(via6522_t, f));\n"
           "int main(void){printf(\"size %zu\\n\", sizeof(via6522_t));F(acr)F(ifr)F(ier)F(t1_due)"
           "F(t1_run)F(t1_latch)F(t1_flag)F(t1_underflowed)F(t2_due)F(t2_armed)return 0;}\n")
    with tempfile.TemporaryDirectory() as d:
        c, exe = os.path.join(d, "o.c"), os.path.join(d, "o")
        open(c, "w").write(src)
        subprocess.run(["cc", "-std=c11", "-I", os.path.join(ROOT, "mb_core/include"), "-o", exe, c], check=True)
        out = subprocess.run([exe], capture_output=True, text=True, check=True).stdout
    return {k: int(v) for k, v in (line.split() for line in out.splitlines())}


class Board:
    def __init__(self, elf_path):
        self.elf = ELFFile(open(elf_path, "rb"))
        syms = self.elf.get_section_by_name(".symtab")
        self.sym = {s.name: (s["st_value"], s["st_size"]) for s in syms.iter_symbols() if s.name}
        self.uc = uc = Uc(UC_ARCH_ARM, UC_MODE_THUMB | UC_MODE_MCLASS)
        uc.ctl_set_cpu_model(UC_CPU_ARM_CORTEX_M33)
        uc.mem_map(0x00000000, 0x10000)                       # boot ROM (unused, zeros)
        uc.mem_map(FLASH, 0x01000000)
        uc.mem_map(SRAM, SRAM_SIZE)
        uc.mem_map(0xE0000000, 0x00100000)                    # PPB: SCB, NVIC (plain RAM here)
        for sec in self.elf.iter_sections():
            if sec["sh_flags"] & SH_FLAGS.SHF_ALLOC and sec["sh_type"] == "SHT_PROGBITS" and sec["sh_size"]:
                uc.mem_write(sec["sh_addr"], sec.data())      # load at the run address (VMA)
        uc.mem_write(STOP_PC, b"\xfe\xe7")                     # b .
        self.patched = self.patch_gpio_coprocessor()
        # peripherals
        uc.mmio_map(PIO0, 0x4000, self.pio_read, None, self.pio_write, None)   # incl. XOR/SET/CLR aliases
        uc.mmio_map(SIO, 0x1000, self.sio_read, None, self.sio_write, None)
        for base, size in ((0x40000000, 0x10200000), (0x50204000, 0x0FDFC000)):
            uc.mmio_map(base, size, lambda *a: 0, None, lambda *a: None, None)
        uc.hook_add(UC_HOOK_CODE, self.on_code)
        uc.hook_add(UC_HOOK_MEM_UNMAPPED, self.on_unmapped)
        self.cs = capstone.Cs(capstone.CS_ARCH_ARM, capstone.CS_MODE_THUMB)
        self.cs.detail = True
        self.costs = {}
        self.board_lo = self.sym["board"][0] & ~1
        self.board_hi = self.board_lo + max(self.sym["board"][1], 2)
        # dynamic state
        self.cycles = 0
        self.prev_end = None
        self.addr_ready = False
        self.irq0 = False
        self.arrive_at = None
        self.arrived = None
        self.pushed = None
        self.idle_reached = False
        self.trace = None
        self.limit = None
        self.read_word = READ_WORD

    def patch_gpio_coprocessor(self):
        """The RP2350's GPIO coprocessor (p0: gpio_set_dir, gpio_put and friends in the fast
        path) isn't in Unicorn. Replace each such 4-byte instruction in executable sections with
        nop.w (also 1 cycle): writes have no effect here, and a read leaves its register as is."""
        cs = capstone.Cs(capstone.CS_ARCH_ARM, capstone.CS_MODE_THUMB)
        cs.skipdata = True
        n = 0
        from elftools.elf.constants import SH_FLAGS
        regions = [(sec["sh_addr"], sec["sh_size"]) for sec in self.elf.iter_sections()
                   if (sec["sh_flags"] & SH_FLAGS.SHF_EXECINSTR) and sec["sh_size"]]
        for start, size in sorted(regions):            # scan all executable sections
            try:
                code = bytes(self.uc.mem_read(start, size))
            except UcError:
                continue
            for ins in cs.disasm(code, start):
                if ins.mnemonic in ("mcr", "mcrr", "mrc", "mrrc", "mcr2", "mrc2") and ins.op_str.startswith(("p0,", "0,")):
                    self.uc.mem_write(ins.address, b"\xaf\xf3\x00\x80")   # nop.w
                    n += 1
        return n

    # --- cost model ---
    def cost(self, addr, size):
        c = self.costs.get(addr)
        if c is None:
            code = bytes(self.uc.mem_read(addr, size))
            ins = next(self.cs.disasm(code, addr), None)
            c = (1, "?") if ins is None else (self.classify(ins), "%s %s" % (ins.mnemonic, ins.op_str))
            self.costs[addr] = c
        return c

    def classify(self, ins):
        m = ins.mnemonic.split(".")[0]
        if m in ("push", "pop", "ldm", "stm", "ldmia", "stmia", "ldmdb", "stmdb"):
            return 1 + len([o for o in ins.operands if o.type == capstone.arm.ARM_OP_REG])
        if m.startswith("ld"):
            return COST["load"]
        if m.startswith("st"):
            return COST["store"]
        if m in ("sdiv", "udiv"):
            return COST["div"]
        return 1

    def on_code(self, uc, addr, size, _):
        # a taken branch: this instruction doesn't follow the last one
        if self.prev_end is not None and addr != self.prev_end:
            self.cycles += COST["branch_taken"]
        c, text = self.cost(addr, size)
        if self.arrive_at is not None and self.arrived is None and self.cycles >= self.arrive_at:
            self.addr_ready, self.arrived = True, self.cycles
        self.cycles += c
        self.prev_end = addr + size
        if self.trace is not None:
            self.trace.append((self.cycles, addr, text))
        if self.limit is not None and self.cycles > self.limit:
            uc.emu_stop()

    def on_unmapped(self, uc, access, addr, size, value, _):
        page = addr & ~0xFFF
        uc.mem_map(page, 0x1000)
        return True

    # --- PIO0 and SIO ---
    def pio_read(self, uc, off, size, _):
        off &= 0xFFF
        if off == 0x004:                                       # FSTAT
            pc = uc.reg_read(UC_ARM_REG_PC)
            if not self.idle_reached and self.board_lo <= pc < self.board_hi:
                self.idle_reached = True
                uc.emu_stop()
            rxempty = 0xF & ~((1 << SM_ADDR) if self.addr_ready else 0)
            return (0xF << 24) | (rxempty << 8)                # all TX FIFOs empty
        if off == 0x020 + 4 * SM_ADDR:
            self.addr_ready = False
            return self.read_word
        if off == 0x030:                                       # IRQ
            return 1 if self.irq0 else 0
        return 0

    def pio_write(self, uc, off, size, value, _):
        off &= 0xFFF
        if off == 0x030 and value & 1:
            self.irq0 = False
        elif off == 0x010 + 4 * SM_READ and self.pushed is None:
            self.pushed = self.cycles
            uc.emu_stop()

    def sio_read(self, uc, off, size, _):
        if 0x100 <= off < 0x180:                               # spin locks: always ours
            return 1
        return 0                                               # GPIO_IN: ENBL (and all) low

    def sio_write(self, uc, off, size, value, _):
        pass

    # --- running ---
    def run(self, begin, max_cycles):
        self.limit = self.cycles + max_cycles
        try:
            self.uc.emu_start(begin | 1, STOP_PC, count=0)
        except UcError as e:
            pc = self.uc.reg_read(UC_ARM_REG_PC)
            detail = ""
            try:
                raw = bytes(self.uc.mem_read(pc, 4))
                ins = next(self.cs.disasm(raw, pc), None)
                asm = "%s %s" % (ins.mnemonic, ins.op_str) if ins else "?"
                detail = " [%s: %s]" % (raw.hex(), asm)
            except UcError:
                pass
            raise SystemExit("emulation error at $%08X%s: %s" % (pc, detail, e))
        self.limit = None

    def init_vector_table(self):
        """Copy the flash vector table to ram_vector_table and point SCB->VTOR at it,
        matching Pico SDK runtime_init so irq_set_exclusive_handler() sees __unhandled_user_irq."""
        if "ram_vector_table" in self.sym and "__vectors" in self.sym and "__vectors_end" in self.sym:
            vec_start = self.sym["__vectors"][0]
            vec_end = self.sym["__vectors_end"][0]
            ram_vec = self.sym["ram_vector_table"][0]
            self.uc.mem_write(ram_vec, bytes(self.uc.mem_read(vec_start, vec_end - vec_start)))
            self.uc.mem_write(0xE000ED08, ram_vec.to_bytes(4, "little"))

    def boot_to_idle(self):
        uc = self.uc
        self.init_vector_table()
        uc.reg_write(UC_ARM_REG_SP, SRAM + 0x82000)
        uc.reg_write(UC_ARM_REG_LR, STOP_PC | 1)
        self.run(self.sym["board"][0], 2_000_000)
        if not self.idle_reached:
            raise SystemExit("board() never reached its idle loop")
        self.ctx = uc.context_save()
        self.ram = bytes(uc.mem_read(SRAM, SRAM_SIZE))

    def restore(self):
        self.uc.context_restore(self.ctx)
        self.uc.mem_write(SRAM, self.ram)
        self.cycles, self.prev_end = 0, None
        self.addr_ready = self.irq0 = False
        self.arrive_at = self.arrived = self.pushed = None


NOW = 100000                           # the PHI0 cycle count during the test (phi0_mirror = -NOW)


def set_state(b, off, state):
    vias = b.sym["mb_vias"][0]
    def put(via, field, val, width=1):
        b.uc.mem_write(vias + via * off["size"] + off[field], (val & ((1 << 8 * width) - 1)).to_bytes(width, "little"))
    b.uc.mem_write(b.sym["phi0_mirror"][0], ((-NOW) & 0xFFFFFFFF).to_bytes(4, "little"))
    for via in (0, 1):                                         # nothing due: time-outs far off
        put(via, "t1_due", NOW + 0x8000, 4)
        put(via, "t1_run", 0xFFFF, 2)
        put(via, "t2_due", NOW + 0x8000, 4)
        put(via, "t2_armed", 0)
    for via, timer in state["underflow"]:                      # due in this very cycle
        if timer == 1:
            put(via, "t1_due", NOW, 4)
            put(via, "t1_underflowed", 0)
            put(via, "t1_flag", 0x40)
        else:
            put(via, "t2_due", NOW, 4)
            put(via, "t2_armed", 0x20)
    if "t1_behind" in state:                                   # VIA 0's T1 periods overdue
        put(0, "t1_latch", state["t1_latch"], 2)
        put(0, "t1_run", state["t1_latch"], 2)
        put(0, "t1_due", NOW - state["t1_behind"], 4)
        put(0, "t1_underflowed", 0)
        put(0, "t1_flag", 0x40)
    for via in (0, 1):
        put(via, "acr", state.get("acr", 0))
        put(via, "ier", state.get("ier", 0))


# Data port reads (slot 5): the address word's low 12 bits are A0-A11, as for $Cn02 above.
DP_READS = [
    ("$C0nE stream byte", 0x0DE | RW_BIT, {}),
    ("$C800 window", 0x800 | RW_BIT, {"dp_active": 1}),
    ("$Cn10 ID", 0x510 | RW_BIT, {}),
    ("$C0n2 block ready", 0x0D2 | RW_BIT, {}),
    ("$C0nA upload status", 0x0DA | RW_BIT, {}),
]

# Commands from the Apple II (dataport/dp_cmd.h), in Wi-Fi builds only
CMD_READS = [
    ("$C0n8 command status", 0x0D8 | RW_BIT, {}),
    ("$C0n9 answer", 0x0D9 | RW_BIT, {"dp_cmd_text": 0x41}),
]

STATES = [
    {"name": "no timer due", "underflow": []},
    {"name": "T2 one-shot fires (VIA 0)", "underflow": [(0, 2)]},
    {"name": "T1 one-shot fires (VIA 0)", "underflow": [(0, 1)]},
    {"name": "T1 free-run, IRQ enabled", "underflow": [(0, 1)], "acr": 0x40, "ier": 0x40},
    {"name": "all four timers due, IRQ on", "underflow": [(0, 1), (1, 1), (0, 2), (1, 2)],
     "acr": 0x40, "ier": 0x60},
    # A tiny free-run period (4 cycles) with Core 1 more than a period behind: a T1 read then takes
    # via6522_t1_value's rare path. (Two or more periods behind adds a division, about 10 cycles,
    # and needs a latch under a few cycles or a stall of Core 1; not covered here.)
    {"name": "T1 latch 2, a period overdue", "underflow": [], "t1_behind": 5, "t1_latch": 2,
     "acr": 0x40, "ier": 0x40},
]

# Timer register reads (slot 5, left VIA): they work out the count, and catch up a time-out due
# in their own cycle that Core 1's idle loop hasn't reached yet.
# Each read's worst case by this model when the timers moved to the PHI0 cycle counter (the same on
# the USB, data port and Bluetooth builds; tests/README.md). A read more than --slack cycles slower
# than this fails, so a regression shows even while it is under --limit; after a change that is
# meant to cost cycles, update the number here and say why in the PR.
BASELINE = {
    "no timer due": 44, "T2 one-shot fires (VIA 0)": 60, "T1 one-shot fires (VIA 0)": 69,
    "T1 free-run, IRQ enabled": 69, "all four timers due, IRQ on": 69, "T1 latch 2, a period overdue": 69,
    "$Cn04 T1C-L": 92, "$Cn05 T1C-H": 89, "$Cn08 T2C-L": 78, "$Cn0D IFR": 96,
    "$C0nE stream byte": 70, "$C800 window": 72, "$Cn10 ID": 70, "$C0n2 block ready": 73,
    "$C0nA upload status": 70,
    # A2PICOMB_DMA_WINDOW: $C800-$CBFF is DMA's; Core 1 still answers $CC00-$CFFE (the same block,
    # which players don't read), 6 cycles slower than the window above for its board check
    # (dpw_core1_mask: Core 1 serves the whole window again on a Lite without the radio).
    "$CC00 window (Core 1)": 78,
}

# The Wi-Fi build (A2PICOMB_WIFI): its own code layout and Core 1 steps (mb_core_timeout_irq, and the
# pieces of a network upload below), so its own numbers.
WIFI_LIMIT = 108
WIFI_BASELINE = {
    "no timer due": 47, "T2 one-shot fires (VIA 0)": 53, "T1 one-shot fires (VIA 0)": 72,
    "T1 free-run, IRQ enabled": 69, "all four timers due, IRQ on": 69, "T1 latch 2, a period overdue": 69,
    "$Cn04 T1C-L": 92, "$Cn05 T1C-H": 89, "$Cn08 T2C-L": 81, "$Cn0D IFR": 99,
    "$C0nE stream byte": 74, "$C800 window": 76, "$Cn10 ID": 71, "$C0n2 block ready": 77,
    "$C0nA upload status": 74, "$CC00 window (Core 1)": 82,
    "$C0n8 command status": 88, "$C0n9 answer": 97,
}

# Every piece of beginning and ending a network upload (dp_net_req, by dataport.h's DP_REQ_*), with
# the $C800 window claimed and on another block, so its base has to be sent too.
NET_REQS = ["begin", "commit", "abort", "begin 2", "begin 3", "begin 4", "begin 5", "live", "live 2", "commit 2"]
NET_READS = [("$Cn02 (network request)", READ_WORD), ("$Cn0D IFR (network request)", 0x50D | RW_BIT),
             ("$C0nE (network request)", 0x0DE | RW_BIT), ("$C0n7 pages (network request)", 0x0D7 | RW_BIT)]

TIMER_READS = [
    ("$Cn04 T1C-L", 0x504 | RW_BIT),
    ("$Cn05 T1C-H", 0x505 | RW_BIT),
    ("$Cn08 T2C-L", 0x508 | RW_BIT),
    ("$Cn0D IFR", 0x50D | RW_BIT),
]


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("elf")
    ap.add_argument("--budget", type=int, default=79, help="cycles allowed (79 at 225 MHz); reported, fails only with --strict")
    ap.add_argument("--limit", type=int, help="slowest read allowed (default 96: release 2026-12-11-dp2's slowest, by this model; %d for a Wi-Fi build)" % WIFI_LIMIT)
    ap.add_argument("--slack", type=int, default=4, help="cycles a read may be slower than its BASELINE entry (default 4)")
    ap.add_argument("--strict", action="store_true", help="also fail when an estimate is over --budget")
    ap.add_argument("--max-delay", type=int, default=160, help="latest arrival after a timer falls due to try")
    ap.add_argument("--trace", action="store_true", help="print the instructions of each worst case")
    a = ap.parse_args()
    def too_slow(name, worst):          # over the absolute limit, or slower than this read used to be
        return worst > a.limit or worst > baseline[name] + a.slack
    off = via_offsets()
    b = Board(a.elf)
    b.boot_to_idle()
    wifi = "dp_net_req" in b.sym
    baseline = WIFI_BASELINE if wifi else BASELINE
    if a.limit is None:
        a.limit = WIFI_LIMIT if wifi else 96
    print("%s: board() at $%08X, idle loop reached; budget %d cycles (%d GPIO coprocessor instructions stubbed)" % (
        os.path.basename(a.elf), b.board_lo, a.budget, b.patched))
    # the read alone, with no tick anywhere near
    b.restore()
    set_state(b, off, STATES[0])
    b.arrive_at = 0
    b.run(b.uc.reg_read(UC_ARM_REG_PC), 5000)
    base = b.pushed - b.arrived
    print("  %-30s %4d cycles" % ("read, nothing due", base))
    over = extra_fail = False
    ordinary = None
    max_extra_seen = 0
    for st in STATES:
        worst, worst_d, worst_trace, worst_arr = -1, None, None, 0
        for d in range(0, a.max_delay + 1):
            b.restore()
            set_state(b, off, st)
            b.arrive_at = d
            b.trace = [] if a.trace else None
            b.run(b.uc.reg_read(UC_ARM_REG_PC), 20000)
            if b.pushed is None or b.arrived is None:
                raise SystemExit("%s, d=%d: the read was never answered" % (st["name"], d))
            lat = b.pushed - b.arrived
            if lat > worst:
                worst, worst_d, worst_trace, worst_arr = lat, d, b.trace, b.arrived
        if ordinary is None:
            ordinary = worst
        extra = worst - ordinary
        max_extra_seen = max(max_extra_seen, extra)
        bad = too_slow(st["name"], worst)
        extra_fail |= bad
        over |= worst > a.budget
        print("  %-30s %4d cycles worst (read arriving %3d after it fell due), %+4d vs no timer due  %s%s" % (
            st["name"], worst, worst_d, extra, "FAIL" if bad else "ok", "  (over %d estimate)" % a.budget if worst > a.budget else ""))
        if a.trace and worst_trace:
            print("      (cycle, address, instruction; the read arrives at cycle %d)" % worst_arr)
            for cyc, pc, text in worst_trace:
                print("      %6d  %08X  %s%s" % (cyc, pc, text, "   <- read arrives" if cyc - 2 < worst_arr <= cyc else ""))
    def worst_read(word, st, pokes={}):
        worst = -1
        for d in range(0, a.max_delay + 1):
            b.restore()
            set_state(b, off, st)
            for sym, val in pokes.items():
                b.uc.mem_write(b.sym[sym][0], val.to_bytes(b.sym[sym][1] or 1, "little"))
            b.read_word = word
            b.arrive_at = d
            b.run(b.uc.reg_read(UC_ARM_REG_PC), 20000)
            if b.pushed is None or b.arrived is None:
                raise SystemExit("$%X, d=%d: the read was never answered" % (word & 0xFFF, d))
            worst = max(worst, b.pushed - b.arrived)
        b.read_word = READ_WORD
        return worst
    timer_fail = False
    print("  timer register reads: worst with no timer due, then with any timer due (the same --limit):")
    for name, word in TIMER_READS:
        per_state = [worst_read(word, st) for st in STATES]
        plain, worst = per_state[0], max(per_state)
        bad = too_slow(name, worst)
        timer_fail |= bad
        print("  %-30s %4d cycles with no timer due, %4d worst (%+d)  %s%s" % (
            name, plain, worst, worst - plain, "FAIL" if bad else "ok",
            "  (over %d estimate)" % a.budget if worst > a.budget else ""))
        over |= worst > a.budget
    if wifi:
        print("  while Core 1 begins or ends a network upload (the slowest of its %d pieces):" % len(NET_REQS))
        for name, word in NET_READS:
            worst, piece = max((worst_read(word, STATES[0], {"dp_net_req": i + 1, "dp_active": 1, "dp_cur": b.sym["dp_ring"][0] + 1024}), r)
                               for i, r in enumerate(NET_REQS))
            bad = worst > a.limit
            timer_fail |= bad
            print("  %-30s %4d cycles worst (%s)  %s" % (name, worst, piece, "FAIL" if bad else "ok"))
    if timer_fail:
        print("result: FAIL: a timer register read takes more than %d cycles, or %d more than its baseline" % (a.limit, a.slack))
    dp_fail = False
    if "dp_active" in b.sym:
        via_worst = ordinary + max(0, max_extra_seen)
        print("  data port reads: worst with no timer due, then with any timer due (the same --limit),")
        print("  and against the slowest Mockingboard read above (%d, reported only):" % via_worst)
        for name, word, pokes in DP_READS + (CMD_READS if wifi else []):
            label = name
            if name == "$C800 window" and "dpw_init" in b.sym:
                # A2PICOMB_DMA_WINDOW: DMA answers $C800-$CBFF, so Core 1 must push nothing for it,
                # and still answers $CC00-$CFFE (the same block), which is what is measured here.
                pokes = dict(pokes, dpw_core1_mask=0x400)
                b.restore()
                for sym, val in pokes.items():
                    b.uc.mem_write(b.sym[sym][0], val.to_bytes(b.sym[sym][1] or 1, "little"))
                b.read_word, b.arrive_at = word, 0
                b.run(b.uc.reg_read(UC_ARM_REG_PC), 2000)
                b.read_word = READ_WORD
                if b.pushed is not None:
                    print("  %-30s FAIL: Core 1 answered a read that DMA answers" % "$C800 (DMA window)")
                    dp_fail = True
                word, label = 0xC00 | RW_BIT, "$CC00 window (Core 1)"
            per_state = [worst_read(word, st, pokes) for st in STATES]
            plain, worst = per_state[0], max(per_state)
            bad = too_slow(label, worst)
            dp_fail |= bad
            print("  %-30s %4d cycles with no timer due, %4d worst (%+d), %+d vs the Mockingboard read  %s" % (
                label, plain, worst, worst - plain, worst - via_worst, "FAIL" if bad else "ok"))
        if dp_fail:
            print("result: FAIL: a data port read takes more than %d cycles, or %d more than its baseline" % (a.limit, a.slack))
    fail = extra_fail or timer_fail or dp_fail or (a.strict and over)
    if extra_fail:
        print("result: FAIL: a Mockingboard read takes more than %d cycles, or %d more than its baseline" % (a.limit, a.slack))
    elif timer_fail or dp_fail:
        pass                            # already reported above
    elif over:
        print("result: ok (every read within %d cycles); estimates above %d cycles: %s" % (
            a.limit, a.budget, "FAIL (--strict)" if a.strict else "reported only, see --strict"))
    else:
        print("result: ok, every case within %d cycles" % a.budget)
    sys.exit(1 if fail else 0)


if __name__ == "__main__":
    main()
