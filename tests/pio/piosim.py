"""A small simulator of one RP2350 PIO block and the DMA channels fed by it, for test_pio.py.

It is driven through the same registers the firmware writes (instruction memory, SMx_EXECCTRL,
SMx_SHIFTCTRL, SMx_PINCTRL, SMx_INSTR, CTRL, the FIFOs and the DMA channel registers), so the test
runs the programs and the settings of the built firmware, not a copy of them. Written from the
RP2350 datasheet (chapters 11, PIO, and 12.6, DMA).

Simulated: the state machines clock by clock (JMP, WAIT GPIO/PIN, IN, OUT, PUSH, PULL, MOV, SET of X
and Y, delays, wrap, autopush, MOV STATUS, forced instructions, the 2-clock input synchronizers),
FIFOs, and DMA transfers paced by an RX FIFO or started by a write to a trigger register.
Anything else (side-set, autopull, output pins, PIO IRQs, clock dividers, chained DMA) raises
NotImplementedError rather than being guessed at. DMA_CLOCKS is nominal, so times that include DMA
are for comparison only, not a measurement of the bus.

SPDX-License-Identifier: MIT
"""
M32 = 0xFFFFFFFF
DMA_CLOCKS = 4                          # nominal: from a transfer's request to its write


class StateMachine:
    def __init__(self, pio, n):
        self.pio, self.n = pio, n
        self.clkdiv, self.execctrl, self.shiftctrl, self.pinctrl = 0x10000, 0x1F000, 0xC0000, 0x14000000
        self.enabled = False
        self.pc = self.x = self.y = self.isr = self.osr = 0
        self.isr_count, self.osr_count = 0, 32
        self.delay, self.forced = 0, None
        self.tx, self.rx = [], []

    def restart(self):                  # CTRL.SM_RESTART: X, Y, the OSR's value and the PC are kept
        self.isr = self.isr_count = self.delay = 0
        self.osr_count, self.forced = 32, None

    def depth(self, rx):
        join_tx, join_rx = self.shiftctrl >> 30 & 1, self.shiftctrl >> 31 & 1
        return (8 if join_rx else 0 if join_tx else 4) if rx else (8 if join_tx else 0 if join_rx else 4)

    def set_shiftctrl(self, v):
        if v & 0x2C000:
            raise NotImplementedError("autopull or RX FIFO put/get")
        if (v ^ self.shiftctrl) >> 30:   # changing a join bit empties both FIFOs
            self.tx, self.rx = [], []
        self.shiftctrl = v

    def pins(self):
        base, count = self.pinctrl >> 15 & 31, self.shiftctrl & 31
        v = self.pio.inputs >> base | self.pio.inputs << (32 - base) & M32
        return v & ((1 << count) - 1 if count else M32)

    def step(self):
        if self.delay:
            self.delay -= 1
            return
        op = self.forced if self.forced is not None else self.pio.mem[self.pc]
        was_forced = self.forced is not None
        target = self.execute(op)
        if target is False:              # stalled: the same instruction again on the next clock
            return
        self.forced = None
        if not was_forced:
            top, bottom = self.execctrl >> 12 & 31, self.execctrl >> 7 & 31
            self.pc = bottom if self.pc == top else (self.pc + 1) & 31
            self.delay = op >> 8 & 31
        if target is not None:
            self.pc = target

    def push(self):
        if len(self.rx) >= self.depth(True):
            return False
        self.rx.append(self.isr)
        self.isr = self.isr_count = 0
        return True

    def execute(self, op):
        """Returns False if the instruction stalls, a program address after a taken jump, else None."""
        if self.pinctrl >> 29 or self.execctrl >> 30 & 1:
            raise NotImplementedError("side-set")
        kind, arg = op >> 13, op & 31
        sel = op >> 5 & 7
        if kind == 0:                                             # JMP
            if sel == 0: taken = True
            elif sel == 1: taken = self.x == 0
            elif sel == 2: taken, self.x = self.x != 0, (self.x - 1) & M32
            elif sel == 3: taken = self.y == 0
            elif sel == 4: taken, self.y = self.y != 0, (self.y - 1) & M32
            elif sel == 5: taken = self.x != self.y
            elif sel == 6: taken = bool(self.pio.inputs >> (self.execctrl >> 24 & 31) & 1)
            else: taken = self.osr_count < ((self.shiftctrl >> 25 & 31) or 32)
            return arg if taken else None
        if kind == 1:                                             # WAIT
            if sel & 3 == 0: pin = arg
            elif sel & 3 == 1: pin = ((self.pinctrl >> 15 & 31) + arg) & 31
            else: raise NotImplementedError("WAIT IRQ/JMPPIN")
            return None if self.pio.inputs >> pin & 1 == sel >> 2 else False
        n = arg or 32
        if kind == 2:                                             # IN
            thresh = (self.shiftctrl >> 20 & 31) or 32
            auto = self.shiftctrl >> 16 & 1
            if auto and self.isr_count + n >= thresh and len(self.rx) >= self.depth(True):
                return False
            v = self.source(sel, in_=True) & ((1 << n) - 1)
            if self.shiftctrl >> 18 & 1:
                self.isr = (self.isr >> n | v << (32 - n)) & M32
            else:
                self.isr = (self.isr << n | v) & M32
            self.isr_count = min(32, self.isr_count + n)
            if auto and self.isr_count >= thresh:
                self.push()
            return None
        if kind == 3:                                             # OUT
            if self.shiftctrl >> 19 & 1:
                v, self.osr = self.osr & ((1 << n) - 1), self.osr >> n
            else:
                v, self.osr = self.osr >> (32 - n), self.osr << n & M32
            self.osr_count = min(32, self.osr_count + n)
            if sel == 1: self.x = v
            elif sel == 2: self.y = v
            elif sel == 5: return v & 31
            elif sel == 6: self.isr, self.isr_count = v, n
            elif sel != 3: raise NotImplementedError("OUT to pins or EXEC")
            return None
        if kind == 4:                                             # PUSH, PULL
            if op & 0x10: raise NotImplementedError("MOV RXFIFO")
            block = op >> 5 & 1
            if op & 0x80:
                if op & 0x40 and self.osr_count < ((self.shiftctrl >> 25 & 31) or 32):
                    return None
                if self.tx: self.osr = self.tx.pop(0)
                elif block: return False
                else: self.osr = self.x
                self.osr_count = 0
                return None
            if op & 0x40 and self.isr_count < ((self.shiftctrl >> 20 & 31) or 32):
                return None
            if not self.push():
                if block: return False
                self.isr = self.isr_count = 0
            return None
        if kind == 5:                                             # MOV
            v = self.source(op & 7)
            how = op >> 3 & 3
            if how == 1: v = ~v & M32
            elif how == 2: v = int("{:032b}".format(v)[::-1], 2)
            if sel == 1: self.x = v
            elif sel == 2: self.y = v
            elif sel == 5: return v & 31
            elif sel == 6: self.isr, self.isr_count = v, 0
            elif sel == 7: self.osr, self.osr_count = v, 0
            else: raise NotImplementedError("MOV to pins or EXEC")
            return None
        if kind == 7:                                             # SET
            if sel == 1: self.x = arg
            elif sel == 2: self.y = arg
            else: raise NotImplementedError("SET pins")
            return None
        raise NotImplementedError("PIO IRQ")

    def source(self, s, in_=False):
        if s == 0: return self.pins()
        if s == 1: return self.x
        if s == 2: return self.y
        if s == 3: return 0
        if s == 5 and not in_:                                    # STATUS: FIFO level < N
            sel, n = self.execctrl >> 5 & 3, self.execctrl & 31
            if sel > 1: raise NotImplementedError("STATUS from IRQ")
            return M32 if len(self.rx if sel else self.tx) < n else 0
        if s == 6: return self.isr
        if s == 7: return self.osr
        raise NotImplementedError("source %d" % s)


class Pio:
    """One PIO block: read() and write() take register offsets, with the XOR/SET/CLR aliases."""
    def __init__(self):
        self.mem = [0] * 32
        self.sm = [StateMachine(self, n) for n in range(4)]
        self.gpio = self.sync1 = self.inputs = 0

    def read(self, off):
        off &= 0xFFF
        if off == 0x000: return sum(1 << s.n for s in self.sm if s.enabled)
        if off == 0x004:
            return sum((len(s.rx) >= s.depth(True)) << s.n | (not s.rx) << (8 + s.n) |
                       (len(s.tx) >= s.depth(False)) << (16 + s.n) | (not s.tx) << (24 + s.n) for s in self.sm)
        if 0x020 <= off < 0x030:
            s = self.sm[(off - 0x20) // 4]
            return s.rx.pop(0) if s.rx else 0
        if 0x0C8 <= off < 0x128:
            s, r = self.sm[(off - 0xC8) // 0x18], (off - 0xC8) % 0x18
            return {0: s.clkdiv, 4: s.execctrl, 8: s.shiftctrl, 12: s.pc, 16: self.mem[s.pc], 20: s.pinctrl}[r]
        return 0                                                  # GPIOBASE 0, FDEBUG, IRQ

    def write(self, off, v):
        alias, off = off >> 12 & 3, off & 0xFFF
        if off == 0x000:                                          # the restart bits read as 0
            v = [v, self.read(0) ^ v, self.read(0) | v, self.read(0) & ~v][alias]
            for s in self.sm:
                s.enabled = bool(v >> s.n & 1)
                if v >> (4 + s.n) & 1: s.restart()
            return
        if 0x010 <= off < 0x020:
            s = self.sm[(off - 0x10) // 4]
            if len(s.tx) < s.depth(False): s.tx.append(v)         # a full FIFO drops the write
            return
        if alias and off >= 0x048:
            old = self.read(off)
            v = [v, old ^ v, old | v, old & ~v][alias]
        if 0x048 <= off < 0x0C8:
            self.mem[(off - 0x48) // 4] = v & 0xFFFF
        elif 0x0C8 <= off < 0x128:
            s, r = self.sm[(off - 0xC8) // 0x18], (off - 0xC8) % 0x18
            if r == 0: s.clkdiv = v
            elif r == 4: s.execctrl = v & 0x7FFFFFFF
            elif r == 8: s.set_shiftctrl(v)
            elif r == 20: s.pinctrl = v
            elif r == 16:                                         # SMx_INSTR runs at once
                s.forced = None
                target = s.execute(v & 0xFFFF)
                if target is False: s.forced = v & 0xFFFF
                elif target is not None: s.pc = target

    def step(self):
        self.inputs, self.sync1 = self.sync1, self.gpio
        for s in self.sm:
            if s.enabled:
                if s.clkdiv >> 8 != 0x100: raise NotImplementedError("clock divider")
                s.step()


class Dma:
    """The DMA channels. mem_read(addr, size) and mem_write(addr, size, value) reach everything else;
    dreq(n) says whether transfer request n is up."""
    # register -> meaning, for each of a channel's four aliases
    REGS = ["read", "write", "count", "ctrl!", "ctrl", "read", "write", "count!",
            "ctrl", "count", "read", "write!", "ctrl", "write", "count", "read!"]

    def __init__(self, mem_read, mem_write, dreq):
        self.mem_read, self.mem_write, self.dreq = mem_read, mem_write, dreq
        self.ch = [dict(read=0, write=0, count=0, ctrl=0, left=0, busy=False) for _ in range(16)]
        self.flight = []                 # [clocks left, channel, value]

    def read_reg(self, off):
        c, r = self.ch[(off & 0x3FF) // 0x40], self.REGS[(off & 0x3F) // 4].rstrip("!")
        if off & 0xFFF >= 0x400: return 0
        return c["left"] if r == "count" else c[r] | (c["busy"] << 26 if r == "ctrl" else 0)

    def write_reg(self, off, v):
        if off & 0xFFF >= 0x400: return
        if off >> 12 & 3: raise NotImplementedError("DMA register alias")
        c, r = self.ch[(off & 0x3FF) // 0x40], self.REGS[(off & 0x3F) // 4]
        c[r.rstrip("!")] = v
        if r.endswith("!") and v and c["ctrl"] & 1 and not c["busy"]:
            c["busy"], c["left"] = True, c["count"]

    def step(self):
        for f in self.flight:
            f[0] -= 1
        while self.flight and self.flight[0][0] <= 0:
            _, c, v, size = self.flight.pop(0)
            self.mem_write(c["write"], size, v)
        for i, c in enumerate(self.ch):
            if not c["busy"] or any(f[1] is c for f in self.flight):
                continue
            ctrl = c["ctrl"]
            if ctrl & 0xFF0: raise NotImplementedError("incrementing or ring DMA")
            if ctrl >> 13 & 15 != i: raise NotImplementedError("chained DMA")
            treq = ctrl >> 17 & 63
            if treq != 0x3F and not self.dreq(treq):
                continue
            size = 1 << (ctrl >> 2 & 3)
            self.flight.append([DMA_CLOCKS, c, self.mem_read(c["read"], size), size])
            if c["left"] >> 28 != 0xF:                            # 0xF: endless
                c["left"] -= 1
                c["busy"] = c["left"] & 0x0FFFFFFF != 0
