#!/usr/bin/env python3
"""Checks in the built firmware that Core 1's bus loop never touches flash.

Flash is read through a cache: a miss takes far longer than the Apple II waits for its data, and
while Core 0 writes flash (saving the Wi-Fi network) it can't be read at all. A `static` function
or a `const` table added to the loop lands in flash unless it is marked, and nearly always works.

Starting at board(), this follows every branch, call, jump table and table of functions. Code that
can run more than once (its own address can be reached again) is loop code; so is everything it
calls. Loop code, the constants it loads and the tables it uses must not be in flash. What board()
does once, before its loop, may be.

  python3 tests/timing/ram_check.py build/a2picoMb-USB-DEV_x.elf [--list]

A jump or call it can't follow, or code in a loop function it never came to, is a failure too.

It is a guard against the usual slips, not a proof. It doesn't see:
- an address the firmware works out, or stores in RAM, while it runs;
- interrupt handlers (a2pico's /RESET handler runs on Core 1 from flash; nothing reads the card then);
- a pointer in RAM to flash outside the firmware's own part of it (the saved Wi-Fi network) or to one
  of flash's other addresses: such words are taken for numbers;
- tricks in assembler: a return to an address that isn't the caller's, code without a .type mark.
It can also object to something harmless: a number that looks like a flash address (1 << 28), or an
address that only the set-up before the loop uses. Better that than the other way round.
Exit status 1 on failure. Needs: capstone, pyelftools.

SPDX-License-Identifier: MIT
"""
import argparse, bisect, sys
import capstone
from capstone import arm
from elftools.elf.constants import SH_FLAGS
from elftools.elf.elffile import ELFFile

FLASH = range(0x10000000, 0x20000000)      # all the ways to read it: cached, uncached, untranslated
RAM = range(0x20000000, 0x20082000)


class Firmware:
    def __init__(self, path):
        with open(path, "rb") as f:
            elf = ELFFile(f)
            self.sections = [(s["sh_addr"], s.data()) for s in elf.iter_sections()
                             if s["sh_flags"] & SH_FLAGS.SHF_ALLOC and s["sh_type"] != "SHT_NOBITS" and s["sh_size"]]
            syms = [s for s in elf.get_section_by_name(".symtab").iter_symbols() if s.name]
        self.funcs = {s["st_value"] & ~1: (s.name, s["st_size"]) for s in syms if s["st_info"]["type"] == "STT_FUNC"}
        self.objects = sorted((s["st_value"], s["st_size"], s.name) for s in syms
                              if s["st_info"]["type"] == "STT_OBJECT" and s["st_size"])
        self.starts = sorted(self.funcs)
        self.cs = capstone.Cs(capstone.CS_ARCH_ARM, capstone.CS_MODE_THUMB | capstone.CS_MODE_MCLASS)
        self.cs.detail = True

    def in_flash(self, addr):
        return addr in FLASH

    def in_image(self, addr):
        """In the part of flash the firmware fills: for words that may well be plain numbers."""
        return addr in FLASH and self.read(addr & ~1, 1) is not None

    def read(self, addr, n):
        for base, data in self.sections:
            if base <= addr and addr + n <= base + len(data):
                return data[addr - base:addr - base + n]
        return None

    def word(self, addr):
        b = self.read(addr, 4)
        return None if b is None else int.from_bytes(b, "little")

    def name(self, addr):
        i = bisect.bisect_right(self.starts, addr) - 1
        if i >= 0:
            start = self.starts[i]
            name, size = self.funcs[start]
            if addr < start + max(size, 2):
                return name if addr == start else "%s+0x%x" % (name, addr - start)
        o = self.object(addr)
        return o[2] if o else "0x%08x" % addr

    def initialised(self, addr):
        return addr in RAM and self.read(addr, 4) is not None

    def object(self, addr):
        i = bisect.bisect_right(self.objects, (addr, 1 << 32, "")) - 1
        if i >= 0 and self.objects[i][0] <= addr < self.objects[i][0] + self.objects[i][1]:
            return self.objects[i]
        return None


class Function:
    """The instructions reachable from one entry point, with what each one leads to."""

    def __init__(self, fw, entry):
        self.fw, self.entry = fw, entry
        self.next = {}          # address -> addresses that can run next, in this function
        self.calls = {}         # address -> functions called or jumped to
        self.refs = {}          # address -> constants loaded
        self.reads = {}         # address -> known addresses it loads words from
        self.unknown = {}       # address -> why this can't follow it
        self.data = {}          # address -> bytes there that are constants, not code
        self.size = {}          # address -> bytes of the instruction there
        self.within_it = set()  # instructions made conditional by an IT before them
        name, size = fw.funcs.get(entry, ("?", 0))
        self.lo, self.hi = entry, entry + size
        # What the registers hold is known at an instruction only if it is the same on every path there:
        # go round again whenever a path takes something away.
        state, todo = {}, [(entry, {})]
        while todo:
            addr, regs = todo.pop()
            if addr in state:
                both = {k: self.same(v, regs.get(k)) for k, v in state[addr].items()}
                both = {k: v for k, v in both.items() if v is not None}
                if both == state[addr]:
                    continue
                regs = both
            state[addr] = dict(regs)
            for notes in (self.next, self.calls, self.refs, self.unknown):   # (reads: the first is the one that counts)
                notes.pop(addr, None)
            after = self.step(addr, regs, todo)
            if after is not None:
                todo.append((after, regs))

    def same(self, a, b):
        """What a register holds where two paths meet, or None. (A table's address on one, a later entry on the other: walking it.)"""
        table = [v == "from a table" or isinstance(v, int) and self.fw.initialised(v) for v in (a, b)]
        return a if a == b else "from a table" if all(table) else None

    def step(self, addr, regs, todo):
        code = self.fw.read(addr, 4) or self.fw.read(addr, 2)
        ins = next(self.fw.cs.disasm(code, addr, 1), None) if code else None
        if ins is None:                             # RP2350 coprocessor instructions capstone doesn't know
            size = 4 if code and code[1] >> 3 in (0x1D, 0x1E, 0x1F) else 2
            if not code:
                self.unknown[addr] = "no code here"
                self.next[addr] = []
                return None
            self.size[addr] = size
            self.next[addr] = [addr + size]
            return addr + size
        after, ops = addr + ins.size, ins.operands
        self.size[addr] = ins.size
        if ins.id == arm.ARM_INS_IT:                # each instruction is decoded by itself, so note which
            at = after                              # ones it covers: capstone gives them no condition
            for _ in ins.mnemonic[1:]:
                self.within_it.add(at)
                half = int.from_bytes(self.fw.read(at, 2), "little")
                at += 4 if half >> 11 in (0x1D, 0x1E, 0x1F) else 2
        conditional = ins.cc not in (arm.ARM_CC_AL, arm.ARM_CC_INVALID) or addr in self.within_it
        succ = self.next.setdefault(addr, [])
        jump = None                                 # does this end the straight run?
        base = ins.mnemonic.split(".")[0]
        if base in ("cbz", "cbnz"):
            self.goto(addr, ops[1].imm, succ)
        elif ins.id in (arm.ARM_INS_BL, arm.ARM_INS_BLX):
            if ops[0].type == arm.ARM_OP_IMM:
                self.calls.setdefault(addr, []).append(ops[0].imm & ~1)
            else:
                self.through(ins, ops[0].reg, regs)
        elif ins.id == arm.ARM_INS_B:
            self.goto(addr, ops[0].imm, succ)
            jump = not conditional
        elif ins.id == arm.ARM_INS_BX:
            if ops[0].reg != arm.ARM_REG_LR:
                self.through(ins, ops[0].reg, regs)
            jump = not conditional
        elif ins.id in (arm.ARM_INS_TBB, arm.ARM_INS_TBH):
            self.compact_table(ins, ops[0].mem, regs, succ)
            jump = True
        elif ins.id in (arm.ARM_INS_POP, arm.ARM_INS_LDM) and any(o.type == arm.ARM_OP_REG and o.reg == arm.ARM_REG_PC for o in ops):
            if ins.id == arm.ARM_INS_LDM and ops[0].reg != arm.ARM_REG_SP:
                self.unknown[addr] = "%s %s: a jump this can't follow" % (ins.mnemonic, ins.op_str)
            jump = not conditional
        elif ops and ops[0].type == arm.ARM_OP_REG and ops[0].reg == arm.ARM_REG_PC and ins.id not in (arm.ARM_INS_CMP, arm.ARM_INS_STR):
            if ins.id == arm.ARM_INS_LDR and ops[1].type == arm.ARM_OP_MEM:
                self.table_jump(ins, ops[1].mem, regs, succ)
            elif not (ins.id == arm.ARM_INS_MOV and ops[1].type == arm.ARM_OP_REG and ops[1].reg == arm.ARM_REG_LR):
                self.unknown[addr] = "%s %s: a jump this can't follow" % (ins.mnemonic, ins.op_str)
            jump = not conditional
        self.track(ins, ops, regs, addr, conditional)
        if base == "udf":
            jump = True
        for s in succ:
            todo.append((s, dict(regs)))
        if jump:
            return None
        if self.lo < self.hi <= after or after in self.data:    # the function's code ends here
            call = ins.id in (arm.ARM_INS_BL, arm.ARM_INS_BLX)      # (one that doesn't return)
            if not call and not (base == "nop" and after in self.data):     # (or the padding after it)
                self.unknown[addr] = "runs on past the function's end"
            return None
        succ.append(after)
        return after

    def through(self, ins, reg, regs):
        """A call or jump to the address in a register: a constant, or from a table that is checked."""
        value = regs.get(reg)
        if isinstance(value, int):
            self.calls.setdefault(ins.address, []).append(value & ~1)
        elif value != "from a table":
            self.unknown[ins.address] = "%s %s: a pointer this can't follow" % (ins.mnemonic, ins.op_str)

    def goto(self, addr, target, succ):
        target &= ~1
        if self.lo <= target < max(self.hi, self.lo + 2):
            succ.append(target)
        else:
            self.calls.setdefault(addr, []).append(target)

    def table_jump(self, ins, mem, regs, succ):
        if mem.base == arm.ARM_REG_SP:
            return                                  # a return
        if mem.base == arm.ARM_REG_PC:              # ldr pc, [pc, #n]: a veneer to a far function
            self.data[((ins.address + 4) & ~3) + mem.disp] = 4
            self.calls.setdefault(ins.address, []).append((self.fw.word(((ins.address + 4) & ~3) + mem.disp) or 0) & ~1)
            return
        table = regs.get(mem.base)
        if not isinstance(table, int) or not mem.index:
            self.unknown[ins.address] = "jump table at an unknown address"
            return
        found = 0
        while (w := self.fw.word(table + 4 * found)) is not None and w & 1 and self.lo <= w < self.hi:
            self.data[table + 4 * found] = 4
            succ.append(w & ~1)
            found += 1
        if not found:
            self.unknown[ins.address] = "empty jump table"

    def compact_table(self, ins, mem, regs, succ):
        """tbb/tbh: offsets after the instruction, as many as the compare before it allows."""
        reg, last = regs.get("compared", (None, 0))
        if mem.base != arm.ARM_REG_PC or reg != mem.index:
            self.unknown[ins.address] = "%s: jump table of unknown size" % ins.mnemonic
            return
        size = 2 if ins.id == arm.ARM_INS_TBH else 1
        self.data[ins.address + 4] = size * (last + 1)
        for i in range(last + 1):
            entry = self.fw.read(ins.address + 4 + size * i, size)
            succ.append(ins.address + 4 + 2 * int.from_bytes(entry, "little"))

    def track(self, ins, ops, regs, addr, conditional):
        """Notes the constants loaded, and which registers hold them."""
        value = None
        reg = ops[0].reg if ops and ops[0].type == arm.ARM_OP_REG else None
        if len(ops) > 1 and ops[-1].type == arm.ARM_OP_MEM and ops[-1].mem.base == arm.ARM_REG_PC and not ops[-1].mem.index:
            at = ((addr + 4) & ~3) + ops[-1].mem.disp
            for n in range(self.words(ins)):
                w = self.fw.word(at + 4 * n)
                self.data[at + 4 * n] = 4
                if w is not None and (ins.id != arm.ARM_INS_VLDR or self.fw.in_image(w)):   # (or it's a float)
                    self.refs.setdefault(addr, []).append(w)
                    value = w if n == 0 and ins.id == arm.ARM_INS_LDR else None
            if self.fw.in_flash(at):
                self.refs.setdefault(addr, []).append(at)   # the constant itself is read as data
        elif ins.id == arm.ARM_INS_ADR or (ins.id in (arm.ARM_INS_ADD, arm.ARM_INS_ADDW) and len(ops) == 3 and
                                           ops[1].type == arm.ARM_OP_REG and ops[1].reg == arm.ARM_REG_PC):
            value = ((addr + 4) & ~3) + ops[-1].imm
            self.refs.setdefault(addr, []).append(value)
        elif ins.id == arm.ARM_INS_MOVW or (ins.id == arm.ARM_INS_MOV and len(ops) == 2 and ops[1].type == arm.ARM_OP_IMM):
            value = ops[1].imm & 0xFFFFFFFF
            if self.fw.in_flash(value):
                self.refs.setdefault(addr, []).append(value)
        elif ins.id in (arm.ARM_INS_ADD, arm.ARM_INS_ADDW, arm.ARM_INS_ORR) and ops[-1].type == arm.ARM_OP_IMM and \
                self.fw.in_flash(ops[-1].imm & 0xFFFFFFFF):
            self.refs.setdefault(addr, []).append(ops[-1].imm & 0xFFFFFFFF)     # flash + an index
        elif ins.id == arm.ARM_INS_MOVT:
            if isinstance(regs.get(reg), int):
                value = (regs[reg] & 0xFFFF) | ops[1].imm << 16
                self.refs.setdefault(addr, []).append(value)
            elif self.fw.in_flash(ops[1].imm << 16):
                self.unknown[addr] = "movt: half of a flash address"
        mem = next((o.mem for o in ops if o.type == arm.ARM_OP_MEM), None)
        start = regs.get(mem.base) if mem and mem.base != arm.ARM_REG_PC else None
        load = ins.id in (arm.ARM_INS_LDR, arm.ARM_INS_LDRD, arm.ARM_INS_VLDR)
        if load and isinstance(start, int) and not mem.index:   # the very words: the constant may be a neighbour's
            for n in range(self.words(ins)):                    # address, and a packed field lies anywhere
                self.reads.setdefault(addr, set()).add(start + mem.disp + 4 * n)
                if self.lo <= start + mem.disp < self.hi:
                    self.data[start + mem.disp + 4 * n] = 4
        if ins.id == arm.ARM_INS_LDR and (start == "from a table" or isinstance(start, int) and self.fw.initialised(start)):
            value = "from a table"                          # check() looks through all the constant leads to
        if ins.id == arm.ARM_INS_CMP and ops[1].type == arm.ARM_OP_IMM:
            regs["compared"] = (reg, ops[1].imm)
        _, written = ins.regs_access()
        for r in written:
            regs.pop(r, None)
            if regs.get("compared", (None,))[0] == r:
                del regs["compared"]
        if ins.id in (arm.ARM_INS_BL, arm.ARM_INS_BLX):
            for r in (arm.ARM_REG_R0, arm.ARM_REG_R1, arm.ARM_REG_R2, arm.ARM_REG_R3, arm.ARM_REG_R12):
                regs.pop(r, None)
        if value is not None and reg is not None and not conditional:
            regs[reg] = value
        if value == "from a table" and mem.base in written and mem.base != reg:     # ldr r3, [r4], #4: on to the next
            regs[mem.base] = value

    @staticmethod
    def words(ins):
        return 2 if ins.id == arm.ARM_INS_LDRD or (ins.id == arm.ARM_INS_VLDR and ins.op_str[0] == "d") else 1

    def endless(self, loop):
        """Is there a loop with no way out?"""
        for v in loop:
            reach, todo = set(), [v]
            while todo:
                a = todo.pop()
                if a not in reach:
                    reach.add(a)
                    todo += self.next.get(a, [])
            if reach <= loop:
                return True
        return False

    def unseen(self):
        """Parts of the function that aren't constants, padding or instructions followed."""
        known = set()
        for at, n in list(self.size.items()) + list(self.data.items()):
            known.update(range(at, at + n))
        out = []
        for at in range(self.lo, self.hi, 2):
            half = int.from_bytes(self.fw.read(at, 2) or b"\0\0", "little")
            if at not in known and half not in (0, 0xBF00, 0xDEFF, 0xBE00) and (not out or at != out[-1][1]):
                out.append([at, at + 2])
            elif at not in known and out and at == out[-1][1]:
                out[-1][1] = at + 2
        return out

    def repeated(self):
        """The instructions that can run again within one call: those on a cycle (Tarjan's method)."""
        index, low, stack, on, out, count = {}, {}, [], set(), set(), 0
        for root in self.next:
            if root in index:
                continue
            work = [(root, iter(self.next[root]))]
            index[root] = low[root] = count = count + 1
            stack.append(root)
            on.add(root)
            while work:
                v, it = work[-1]
                for w in it:
                    if w not in self.next:
                        continue
                    if w not in index:
                        index[w] = low[w] = count = count + 1
                        stack.append(w)
                        on.add(w)
                        work.append((w, iter(self.next[w])))
                        break
                    if w in on:
                        low[v] = min(low[v], index[w])
                else:
                    work.pop()
                    if work:
                        low[work[-1][0]] = min(low[work[-1][0]], low[v])
                    if low[v] == index[v]:
                        part = []
                        while True:
                            w = stack.pop()
                            on.discard(w)
                            part.append(w)
                            if w == v:
                                break
                        if len(part) > 1 or v in self.next[v]:
                            out.update(part)
        return out


def check(path, start="board"):
    """Returns (loop functions, problems) for the ELF at path."""
    fw = Firmware(path)
    entry = next((a for a, (n, _) in fw.funcs.items() if n == start), None)
    if entry is None:
        return {}, ["no %s() in this file" % start]
    board = Function(fw, entry)
    loop = board.repeated()
    problems, seen, tables = [], {}, set()
    if not loop:
        return {}, ["%s() has no loop: nothing to check" % start]
    if not board.endless(loop):
        return {}, ["%s() has no endless loop: the bus loop must be in it, not in a function it calls" % start]
    todo = [(board, sorted(loop))]
    for a, targets in board.calls.items():
        for t in targets if a not in loop else []:
            f = Function(fw, t) if fw.read(t, 2) else None
            if f and len(f.next) <= 3 and len(f.calls) == 1 and not f.repeated():        # the linker's jump to a far function
                t = min(min(f.calls.values()))
                f = Function(fw, t) if fw.read(t, 2) else None
            if f and f.endless(f.repeated()) and t in RAM:  # an error trap, or the real bus loop: check it
                todo.append((f, sorted(f.repeated())))
            elif f and f.endless(f.repeated()):
                problems.append("%s calls %s, which has an endless loop: the bus loop must be in %s() itself" % (fw.name(a), fw.name(t), start))
    seen[entry] = "%s (its loop)" % start

    def use(target, by):
        if fw.in_flash(target):
            problems.append("%s runs %s, which is in flash" % (by, fw.name(target)))
        elif target in RAM and target not in seen:
            seen[target] = fw.name(target)
            f = Function(fw, target)
            todo.append((f, sorted(f.next)))
        elif target not in RAM:
            problems.append("%s runs 0x%08x, which is neither in RAM nor in flash" % (by, target))

    def word(at, by, name):
        w = fw.word(at)
        if w is None:
            return
        if w & 1 and (w & ~1) in fw.funcs:
            use(w & ~1, "%s, through %s," % (by, name))
        elif fw.in_image(w):
            problems.append("%s uses %s, which points at %s in flash" % (by, name, fw.name(w)))
        else:
            table(w, "%s, through %s," % (by, name))

    def table(addr, by):
        """Initialised data in RAM: any function or flash address in it counts as used, and other
        such data it points at is looked through too."""
        if not fw.initialised(addr) or any(a <= addr < a + max(n, 2) for a, (_, n) in funcs_at(addr)):
            return
        start, size, name = fw.object(addr) or (addr, None, "0x%08x" % addr)
        if start in tables:
            return
        tables.add(start)
        if size is None:                        # made in assembler: as far as the next thing with a name
            i, j = bisect.bisect_right(fw.starts, addr), bisect.bisect_right(fw.objects, (addr, 1 << 32, ""))
            size = min([a for a in fw.starts[i:i + 1]] + [o[0] for o in fw.objects[j:j + 1]] + [addr + 4096]) - addr
        for at in range(start, start + size - 3):       # at every byte: a struct may be packed
            w = fw.word(at)
            if at % 4 and not (w and starts(w)):        # (but two small numbers side by side look like
                continue                                # flash's first address, or one near it)
            word(at, by, name)

    def starts(w):
        """Is this where a function or an object begins? The image's first bytes don't count."""
        o = fw.object(w)
        return w & 1 and (w & ~1) in fw.funcs or fw.in_image(w) and fw.in_image(w - 1) and o is not None and o[0] == w

    def funcs_at(addr):
        i = bisect.bisect_right(fw.starts, addr) - 1
        return [(fw.starts[i], fw.funcs[fw.starts[i]])] if i >= 0 else []

    # registers set up before the loop are used in it: check those constants too
    for a, refs in board.refs.items():
        if a not in loop:
            for r in refs:
                if fw.in_flash(r):
                    if not any(fw.in_flash(t) for t in board.calls.get(a, [])):
                        problems.append("%s sets up %s at 0x%08x, in flash" % (fw.name(a), fw.name(r & ~1), r))
                elif r & 1 and (r & ~1) in fw.funcs:
                    use(r & ~1, fw.name(a))
                else:
                    table(r, fw.name(a))
    while todo:
        f, addrs = todo.pop()
        live = set(addrs)
        for a in addrs:
            by = fw.name(a)
            if fw.in_flash(a):
                problems.append("%s is in flash" % by)
                break
            for t in f.calls.get(a, []):
                use(t, by)
            for r in f.reads.get(a, []):
                if fw.initialised(r):
                    word(r, by, fw.name(r))
                    table(r, by)
            for r in f.refs.get(a, []):
                if fw.in_flash(r):
                    problems.append("%s uses %s at 0x%08x, in flash" % (by, fw.name(r & ~1), r))
                elif r & 1 and (r & ~1) in fw.funcs:
                    use(r & ~1, by)
                else:
                    table(r, by)
        problems += ["%s: %s" % (fw.name(a), why) for a, why in f.unknown.items() if a in live]
        problems += ["%s to 0x%08x: code this never came to" % (fw.name(a), b) for a, b in f.unseen()]
    return seen, sorted(set(problems))


def main():
    ap = argparse.ArgumentParser(description="Core 1's bus loop must never touch flash.")
    ap.add_argument("elf")
    ap.add_argument("--list", action="store_true", help="name the functions of the loop")
    a = ap.parse_args()
    seen, problems = check(a.elf)
    if a.list:
        for addr, name in sorted(seen.items()):
            print("  0x%08x %s" % (addr, name))
    for p in problems:
        print("  FAIL " + p)
    print("result: %s (%d functions in Core 1's loop)" % ("FAILED" if problems else "ok, none of it in flash", len(seen)))
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
