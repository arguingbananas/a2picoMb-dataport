/*
 * Copyright (c) 2022 Oliver Schmidt (https://a2retro.de/)
 * Copyright (c) 2026 a2picoMb
 *
 * SPDX-License-Identifier: MIT
 */

#include <pico/stdlib.h>
#include <pico/multicore.h>
#include <stdio.h>

#include <a2pico.h>

#include "board.h"
#include "mb_core.h"
#include "audio_sink.h"
#if A2PICOMB_DATAPORT
#include "dataport.h"
#endif
#if A2PICOMB_WIFI
#include "wifi.h"
#endif
#if SSI263_ENABLE_MOCK
#include "ssi263_mock.h"
#endif
#include "phi0_counter.h"
#if A2PICOMB_CRASH_REPORT
#include "crash.h"
#endif
#if A2PICOMB_OTA
#include "ota.h"
#endif

static void main_loop(void) {
#if A2PICOMB_CRASH_REPORT
    crash_watch();
#endif
    while (true) {
#if A2PICOMB_CRASH_REPORT
        crash_task();
#endif
#if A2PICOMB_OTA
        ota_task();
#endif
        audio_sink_task();

#if SSI263_ENABLE_MOCK
        int ch = getchar_timeout_us(0);
        if (ch != PICO_ERROR_TIMEOUT) {
            ssi263_mock_handle_char((char)ch, audio_sink_can_accept_samples(1));
        }
        ssi263_mock_task(time_us_64());
#endif

        if (!audio_sink_handles_core_task()) {
            mb_core_task();
        }

#if A2PICOMB_DATAPORT
        dp_task();
#endif
#if A2PICOMB_WIFI
        wifi_task();
#endif

        if (reset) {
            reset = false;
            printf(" RESET ");
        }
    }
}

int main(void) {
#if A2PICOMB_CRASH_REPORT
    crash_init();
#endif
    stdio_init_all();

    phi0_counter_init();          // before a2pico_init(): board() starts the VIA timers from it
#if A2PICOMB_DMA_WINDOW
    dpw_init();                   // before a2pico_init(): its reset handler restarts the window
#endif
    a2pico_init(board);
#if A2PICOMB_DMA_WINDOW
    dpw_check_board();
#endif

    #if A2PICOMB_DATAPORT
    printf("\n\nA2Pico Mockingboard + data port\n\n");
#else
    printf("\n\nA2Pico Mockingboard\n\n");
#endif

    mb_core_audio_init();
    mb_core_set_time_source(time_us_64);

    if (!audio_sink_init()) {
        printf("[AUDIO] Failed to initialize audio sink backend\n");
    }

#if A2PICOMB_WIFI
    wifi_init();
#endif

#if SSI263_ENABLE_MOCK
    ssi263_mock_print_help();
#endif

#if A2PICOMB_WIFI
    wifi_run(main_loop);          // on a stack of its own, big enough for the network
#else
    main_loop();
#endif

    return 0;
}
