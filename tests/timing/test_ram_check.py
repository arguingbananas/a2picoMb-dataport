#!/usr/bin/env python3
"""Tests ram_check.py on small programs: each reaches flash in a way of its own and must be caught.

  python3 tests/timing/test_ram_check.py        (needs arm-none-eabi-gcc, capstone, pyelftools)

SPDX-License-Identifier: MIT
"""
import os, subprocess, sys, tempfile
import ram_check

LINK = """MEMORY { F (rx) : ORIGIN = 0x10000000, LENGTH = 1M  R (rwx) : ORIGIN = 0x20000000, LENGTH = 256K }
SECTIONS { .text : { *(.text*) *(.rodata*) } > F  .data : { *(.ram*) *(.data*) } > R  .bss (NOLOAD) : { *(.bss*) *(COMMON) } > R }
"""
HEAD = """#include <stdint.h>
#define RAM __attribute__((noinline, section(".ram.text")))
#define NAKED __attribute__((naked, noinline, section(".ram.text")))
volatile int io;
__attribute__((noinline)) void flashf(void) { io = 7; }
__attribute__((noinline)) int flashi(int i) { return io + i; }
RAM void ramf(void) { io = 1; }
RAM void ramg(void) { flashf(); io = 2; }
"""
LOOP = "RAM void board(void) { %s while (1) { %s } }\n"

# name, code before board(), what board() does once, its loop, and what the check must say ("" if all is well)
CASES = [
    ("nothing in flash", "", "", "ramf();", ""),
    ("flash only before the loop", "", "flashf();", "ramf();", ""),
    ("a table of RAM functions", "void (*tab[2])(void) = {ramf, ramf};", "", "tab[io & 1]();", ""),
    ("a switch", "", "", "switch (io) { case 0: ramf(); break; case 1: io = 3; break; case 2: io = 9; break; case 3: io = 1; break;"
     " case 4: ramf(); io = 5; break; case 5: io = 77; break; }", ""),
    ("numbers in RAM", "uint32_t n[3] = {1, 0x50200000, 0x20000001};", "", "io = n[io & 1];", ""),
    ("a call", "", "", "flashf();", "runs flashf"),
    ("a call further down", "", "", "ramg();", "runs flashf"),
    ("a constant table", "const uint8_t t[4] = {1, 2, 3, 4};", "", "io = t[io & 3];", " t at 0x1"),
    ("a table of functions", "void (*tab[2])(void) = {ramf, flashf};", "", "tab[io & 1]();", "through tab, runs flashf"),
    ("a table in flash", "void (*const tab[2])(void) = {ramf, ramf};", "", "tab[io & 1]();", " tab at 0x1"),
    ("a constant set up before the loop", "const uint8_t t[4] = {1, 2, 3, 4};", "const uint8_t *volatile p = t;", "io = p[io & 3];", "sets up t at 0x1"),
    ("after bxeq lr", 'NAKED void f(void) { __asm volatile("cmp r0, #0\\n it eq\\n bxeq lr\\n push {r3, lr}\\n bl flashf\\n pop {r3, pc}"); }', "", "f();", "runs flashf"),
    ("after a beq in an IT", 'NAKED void f(void) { __asm volatile("push {r3, lr}\\n cmp r0, #0\\n it eq\\n beq.n 1f\\n bl flashf\\n 1: pop {r3, pc}"); }', "", "f();", "runs flashf"),
    ("after popeq", 'NAKED void f(void) { __asm volatile("push {r3, lr}\\n cmp r0, #0\\n it eq\\n popeq {r3, pc}\\n bl flashf\\n pop {r3, pc}"); }', "", "f();", "runs flashf"),
    ("the saved network's flash", "", "", "io = *(volatile uint32_t *)0x101fc000;", "0x101fc000"),
    ("the uncached alias", "", "", "io = *(volatile uint32_t *)0x14000104;", "0x1400"),
    ("a function pointer from before the loop", "", "void (*volatile cb)(void) = ramg;", "cb();", "runs flashf"),
    ("a table of tables", "struct o { void (*f)(void); } o1 = {flashf}; struct o *tab[2] = {&o1, &o1};", "", "tab[io & 1]->f();", "through o1, runs flashf"),
    ("strings", 'const char *names[2] = {"hello", "world"};', "", "io = names[io & 1][io & 3];", "uses names, which points at"),
    ("an address in one instruction", "", "", "io = *(volatile uint32_t *)0x10000000;", "0x10000000"),
    ("add pc", 'NAKED void f(int i) { __asm volatile("lsls r0, #2\\n add pc, r0\\n nop\\n b.w flashf\\n b.w flashf"); }', "", "f(io & 1);", "a jump this can't follow"),
    ("mov pc", 'NAKED void f(int i) { __asm volatile("mov pc, r0\\n bx lr"); }', "", "f(io);", "a jump this can't follow"),
    ("a pointer set while it runs", "struct o { int (*f)(int); }; struct o *volatile p;", "", "io = p->f(1);", "a pointer this can't follow"),
    ("a table made in assembler", '__asm(".section .data\\n .balign 4\\n .global atab\\natab: .word flashf + 1, flashf + 1\\n .text");'
     " extern void (*atab[2])(void);", "", "atab[io & 1]();", "runs flashf"),
    ("code nothing leads to", 'NAKED void f(void) { __asm volatile("bx lr\\n movs r0, #1\\n bx lr"); }', "", "f();", "code this never came to"),
    ("the loop in a function it calls", "__attribute__((noreturn, noinline)) void core(void) { while (1) flashf(); }", "while (!io) { } core();", None,
     "no endless loop"),
    ("no loop", "", "ramf();", None, "no loop"),
    ("a pointer known on one path only", "struct n { void (*f)(void); } first = {ramf}; struct n *volatile nx;",
     "struct n *n = &first;", "n->f(); n = nx;", "a pointer this can't follow"),
    ("a pointer kept by an IT", 'NAKED void f(void *p) { __asm volatile("ldr r3, [r0]\\n cmp r3, #0\\n it eq\\n ldreq r3, =ramf + 1\\n bx r3\\n .ltorg"); }',
     "", "f((void *)&io);", "a pointer this can't follow"),
    ("reached from a neighbour's address", '__attribute__((section(".data.x"))) int first = 1; __attribute__((section(".data.x"))) const char *volatile p = "hello";'
     ' __attribute__((section(".data.x"))) int third = 3;', "", "first++; third++; io = p[io & 3];", "which points at"),
    ("a packed field", "struct __attribute__((packed)) { char c; void (*f)(void); } s = {1, flashf};", "", "s.f();", "runs flashf"),
    ("ldm with pc", 'NAKED void f(void *p) { __asm volatile("ldm r0, {r2, pc}"); }', "", "f((void *)&io);", "a jump this can't follow"),
    ("through a float register", 'const uint8_t t[4] = {1, 2, 3, 4}; NAKED int f(void) { __asm volatile("vldr s0, 1f\\n vmov r3, s0\\n ldrb r0, [r3]\\n bx lr\\n'
     ' .balign 4\\n 1: .word t"); }', "", "f();", " t at 0x1"),
    ("a call into the boot ROM", "", "", "((void (*)(void))0x101)();", "neither in RAM nor in flash"),
    ("movw and movt", 'const uint8_t t[4] = {1, 2, 3, 4}; NAKED int f(void) { __asm volatile("movw r3, #:lower16:t\\n movt r3, #:upper16:t\\n ldrb r0, [r3]\\n bx lr"); }',
     "", "f();", " t at 0x1"),
    ("a table used further down", "void (*tab[2])(void) = {ramf, flashf}; RAM void f(void) { tab[io & 1](); io = 3; }", "", "f();", "runs flashf"),
    ("a pointer a call may change", 'NAKED void f(void) { __asm volatile("push {r4, lr}\\n ldr r3, =ramf + 1\\n bl ramf\\n blx r3\\n pop {r4, pc}\\n .ltorg"); }',
     "", "f();", "a pointer this can't follow"),
    ("a pointer worked out", 'NAKED void f(int i) { __asm volatile("ldr r3, =ramf + 1\\n adds r3, r0\\n bx r3\\n .ltorg"); }', "", "f(io);",
     "a pointer this can't follow"),
    ("a table walked backwards", "int (*t[12])(int) = {[0 ... 11] = flashi}; RAM int f(int c) { int i = 12; while (i--) if (t[i](c)) return i; return -1; }",
     "", "f(io);", "runs flashi"),
    ("flash and an index", "", "", "io = ((volatile uint8_t *)0x10000000)[io];", "0x10000000"),
    ("a trap beside the real loop", "RAM __attribute__((noreturn)) void core(void) { while (1) flashf(); }",
     'if (io != 5) for (;;) __asm volatile("bkpt 0"); core();', None, "runs flashf"),
    ("the same, all in flash", "__attribute__((noreturn, noinline)) void core(void) { while (1) flashf(); }",
     'if (io != 5) for (;;) __asm volatile("bkpt 0"); core();', None, "which has an endless loop"),
    ("a trap in the set-up", "RAM void init(void) { io = 4; if (io == 9) for (;;) io = 3; }", "init();", "ramf();", ""),
    ("small numbers side by side", "uint32_t n[4] = {4, 8, 16, 32}; uint32_t m[4] = {0x1234, 16, 0x2020, 0x10};", "", "io = n[io & 3] + m[io & 3];", ""),
    ("a table of packed structs", "const uint8_t k[4] = {1, 2, 3, 4}; struct __attribute__((packed)) { uint8_t op; const uint8_t *t; } tab[3] = {{1, k}, {2, k}, {3, k}};",
     "", "io = tab[io % 3].t[io & 1];", "which points at k"),
    ("falling off the end", 'NAKED void f(void) { __asm volatile("nop"); }', "", "f();", "past the function's end"),
    ("numbers like flash addresses", "uint8_t n[8] = {1, 2, 3, 0x14, 5, 6, 7, 8};", "", "io = n[io & 7];", ""),
    ("a clean table of tables", "struct o { void (*f)(void); } o1 = {ramf}; struct o *tab[2] = {&o1, &o1};", "", "tab[io & 1]->f();", ""),
    ("walking a table", "void (*tab[3])(void) = {ramf, ramf, ramf};", "", "for (void (**p)(void) = tab; p < tab + 3; p++) (*p)();", ""),
    ("64-bit numbers", "volatile uint64_t q; volatile double y;", "", "q = 0x123456789abcull; y = 3.14159;", ""),
    ("a call that never returns", "RAM __attribute__((noreturn)) void hang(void) { while (1) io = 1; } RAM void g(void) { io = 5; hang(); } RAM void after(void) { flashf(); }"
     " RAM void h(void) { if (io) g(); io = 3; }", "", "h();", ""),
]


def main():
    failed = 0
    with tempfile.TemporaryDirectory() as d:
        script, src, elf = (os.path.join(d, n) for n in ("l.ld", "t.c", "t.elf"))
        open(script, "w").write(LINK)
        for name, code, once, loop, want in CASES:
            open(src, "w").write(HEAD + code + "\n" + (LOOP % (once, loop) if loop else "RAM void board(void) { %s }\n" % once))
            for opt in ("-O2", "-Os", "-O3"):
                subprocess.run(["arm-none-eabi-gcc", "-mcpu=cortex-m33", "-mthumb", "-mfloat-abi=softfp", "-mfpu=fpv5-sp-d16", "-ffreestanding", "-nostdlib", "-w", opt, "-e", "board",
                                "-T", script, "-o", elf, src], check=True, stderr=subprocess.DEVNULL)
                _, problems = ram_check.check(elf)
                if not any(want in p for p in problems) if want else problems:
                    failed += 1
                    print("  FAIL %s (%s): %s" % (name, opt, problems or "not caught: " + want))
    print("ram_check tests: %d programs, 3 ways each, %d failed" % (len(CASES), failed))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
