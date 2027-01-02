/*
 * Copyright (c) 2022 Oliver Schmidt (https://a2retro.de/)
 * Copyright (c) 2026 a2picoMb
 *
 * SPDX-License-Identifier: MIT
 */

#include "a2pico2.pio.h"
#include <a2pico.h>
#include <stddef.h>

#include "board.h"
#include "mb_core.h"
#if A2PICOMB_DATAPORT
#include "dataport.h"
#endif
#if A2PICOMB_PHI0_TESTREGS
#include "phi0_counter.h"
#endif

volatile bool reset;

#define ADDR_FIFO_EMPTY() (A2_PIO->fstat & (1u << (PIO_FSTAT_RXEMPTY_LSB + SM_ADDR)))

// The Apple II allows ~350 ns (79 cycles at 225 MHz) from the select edge to read data on the
// bus. Between bus accesses Core 1 does the work that has fallen due (timer time-outs, the SSI-263
// strobe, the IRQ line) one small step at a time, and only while no access is waiting, so a read
// never waits for more than one step. The timers need nothing on the cycles in between: they are
// worked out from the hardware PHI0 cycle count (infra/phi0). See tests/timing/read_latency.py.
static __always_inline void tick_steps(uint32_t now) {
  int irq_level = mb_core_tick_all(now);
  if (irq_level >= 0) {
    a2pico_irq(irq_level);
  }
}

// In the Wi-Fi build a time-out step may have raised the IRQ line itself (mb_core_timeout_irq).
static __always_inline bool timeout_step(bool did, const int *irq_level) {
#if A2PICOMB_WIFI
  if (*irq_level >= 0) {
    a2pico_irq(*irq_level);
  }
#else
  (void)irq_level;
#endif
  return did;
}

// Wait for the next bus access, doing the work due meanwhile in small pieces with a look at the
// address FIFO between each, so an access waits for one piece at most.
static __always_inline uint32_t mb_getaddr(void) {
  while (ADDR_FIFO_EMPTY()) {
    int irq_level = -1;
    if (mb_core_step_irq(&irq_level)) {
      if (irq_level >= 0) {
        a2pico_irq(irq_level);
      }
      continue;
    }
    uint32_t now = mb_cycles();
    if (!ADDR_FIFO_EMPTY() || timeout_step(mb_core_step_t1(0, now, &irq_level), &irq_level)) continue;
    if (!ADDR_FIFO_EMPTY() || timeout_step(mb_core_step_t1(1, now, &irq_level), &irq_level)) continue;
    if (!ADDR_FIFO_EMPTY() || timeout_step(mb_core_step_t2(0, now, &irq_level), &irq_level)) continue;
    if (!ADDR_FIFO_EMPTY() || timeout_step(mb_core_step_t2(1, now, &irq_level), &irq_level)) continue;
#if A2PICOMB_WIFI
    // the network begins or ends an upload (here, not last: the last piece also jumps back to the top)
    if (!ADDR_FIFO_EMPTY() || dp_net_step()) continue;
#endif
    if (!ADDR_FIFO_EMPTY() || mb_core_step_ssi()) continue;
    if (!ADDR_FIFO_EMPTY()) continue;       // without this poll the idle read's worst case is 48, not 46
    if (mb_core_step_reset(&irq_level)) {   // a Ctrl-Reset, asked for by handler() below
      a2pico_irq(irq_level);
#if A2PICOMB_DATAPORT
      dp_active = false;
      dp_programs_shown = false;
      dp_window_sync();
#endif
      continue;
    }
    tight_loop_contents();
  }
  return A2_PIO->rxf[SM_ADDR];
}

static void __time_critical_func(handler)(bool asserted) {
  if (asserted) {
    a2pico_irq(false);
    mb_core_request_reset();   // Core 1 resets the Mockingboard between steps (mb_getaddr)
#if A2PICOMB_DATAPORT
    dp_active = false;
    dp_programs_shown = false;
#endif
#if A2PICOMB_DMA_WINDOW
    dpw_reset(true);
#endif
  } else {
#if A2PICOMB_DMA_WINDOW
    dpw_reset(false);
#endif
    reset = true;
#if A2PICOMB_WIFI
    dp_cmd_cancel();            // (wipes a half-typed password)
#endif
  }
}

void __time_critical_func(board)(void) {
  mb_core_init();

  a2pico_resethandler(&handler);

  while (true) {
    uint32_t pico = mb_getaddr();

    uint32_t addr = pico & 0x0FFF;
    uint32_t io = pico & 0x0F00;   // IOSTRB or IOSEL
    uint32_t strb = pico & 0x0800; // IOSTRB
    uint32_t read = pico & RW_BIT; // R/W

    // IOSEL ($Cn00-$CnFF, where n = slot)
    if (io && !strb) {
      uint8_t offset = addr & 0xFF;

      // Addresses with bits 4-6 (0x70) set are outside the VIA register
      // windows. Handled on this cold side so the VIA hot path below gains
      // no extra instructions.
      if ((offset & 0x70) != 0) {
        // SSI-263A window ($Cn40-$Cn7F): A7:A6 == 01
        if ((offset & 0xC0) == 0x40) {
          if (read) {
            a2pico_putdata(ssi263_bus_read(offset));
          } else {
            tick_steps(mb_cycles());
            ssi263_bus_write(offset, (uint8_t)a2pico_getdata());
          }
          continue;
        }
#if A2PICOMB_DATAPORT
        // Data port ID, and the claim on $C800 ($Cn10-$Cn3F): A7:A6 == 00
        if ((offset & 0xC0) == 0) {
          dp_id_access(offset, read);
          continue;
        }
#endif
#if A2PICOMB_PHI0_TESTREGS
        // Test registers: a read of $Cn90 latches the PHI0 cycle count and returns its low byte;
        // $Cn91-$Cn93 return the next bytes of that snapshot.
        if (read && (offset & 0xFC) == 0x90) {
          static uint32_t phi0_snap;
          if (offset == 0x90) {
            phi0_snap = phi0_ticks();
          }
          a2pico_putdata((phi0_snap >> (8 * (offset & 3))) & 0xFF);
          continue;
        }
#if A2PICOMB_DMA_WINDOW
        // $Cn94 write: hold DMA window reads back by that many PIO clocks (dpw_test_delay)
        if (!read && offset == 0x94) {
          dpw_test_delay(a2pico_getdata() & 0xFF);
          continue;
        }
#endif
#endif
        // Unmapped ($Cn10-$Cn3F, $Cn90-$CFFE)
        if (!read) {
          // Drain and discard write data to prevent PIO RX FIFO deadlock
          a2pico_getdata();
        }
        continue;
      }

      // IOSEL Read
      if (read) {
        uint8_t val = mb_core_bus_read(offset);
        a2pico_putdata(val);

        mb_core_bus_read_post(offset);
        tick_steps(mb_cycles());
        if (mb_core_update_irq()) {
          a2pico_irq(mb_diag.irq_line_asserted);
        }
      }
      // IOSEL Write
      else {
        uint32_t now = mb_cycles();         // the write's own cycle: its data comes at the end of it
        tick_steps(now);
        uint32_t data = a2pico_getdata();
        mb_core_bus_write(offset, data, now);
        if (mb_core_update_irq()) {
          a2pico_irq(mb_diag.irq_line_asserted);
        }
      }
    }
#if A2PICOMB_DATAPORT
    // DEVSEL ($C0n0-$C0nF) or IOSTRB ($C800-$CFFF): the data port. Its address decoding stays in
    // this branch (the empty asm stops the compiler hoisting it above the IOSEL test), so the
    // Mockingboard path gains no instructions.
    else {
      uint32_t p = pico;
      __asm__ volatile("" : "+r"(p));
      uint32_t a = p & 0x0FFF;
      if (p & RW_BIT) {
        if (p & 0x0800) {                 // $C800-$CFFE: the window; $CFFF releases it
          if (a != 0x0FFF) {
            dp_window_read(a);
          } else {
            dp_active = false;
            dp_programs_shown = false;
            dp_window_sync();
          }
        } else {                          // $C0n0-$C0nF: the registers
          dp_devsel_read(a & 0xF);
        }
      } else {
        uint32_t data = a2pico_getdata();
        if (!(p & 0x0800)) {
          dp_devsel_write(a & 0xF, data);
        } else if (a == 0x0FFF) {
          dp_active = false;
          dp_programs_shown = false;
        }
        dp_window_sync();                 // $C0n0, $C0n1 and $C0n9 move the window; $CFFF drops it
      }
    }
#else
    // DEVSEL ($C080-$C0FF) or IOSTRB ($C800-$CFFE) Read
    else if (read) {
      ;
    }
    // DEVSEL or IOSTRB Write
    else {
      a2pico_getdata();
    }
#endif
  }
}
