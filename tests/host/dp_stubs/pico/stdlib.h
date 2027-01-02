// Host stand-in for the Pico SDK, for test_dataport.c. SPDX-License-Identifier: MIT
#ifndef PICO_STDLIB_HOST_STUB_H
#define PICO_STDLIB_HOST_STUB_H
#define __not_in_flash(group)
#define __not_in_flash_func(f) f
#define __scratch_x(group)
#define __noinline __attribute__((noinline))
#define printf(...) ((void)0)    // dataport.c's log lines would only clutter the test output
#endif
