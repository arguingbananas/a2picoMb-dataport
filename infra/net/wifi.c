/*
 * The data port over Wi-Fi: see wifi.h. All of it runs in Core 0's main loop (the SDK's polled
 * network stack), between audio blocks; only the USB serial bytes come from an interrupt.
 *
 * Anyone on the same network can send the card a clip: there is no password on port 6502. In a
 * build with update slots (A2PICOMB_OTA) they can also send it newer firmware signed with its key,
 * and restart it into that. The commands that change the network come over USB or from a
 * program on the Apple II (dp_cmd.h), never over the network.
 * SPDX-License-Identifier: MIT
 */
#if A2PICOMB_CRASH_REPORT
#include "crash.h"
#endif
#include "wifi.h"

#include <stdio.h>
#include <string.h>

#include <a2pico.h>
#include <hardware/flash.h>
#include <hardware/sync.h>
#include <lwip/apps/mdns.h>
#include <lwip/dhcp.h>
#include <lwip/netif.h>
#include <lwip/tcp.h>
#include <pico/cyw43_arch.h>
#include <pico/time.h>
#include <pico/unique_id.h>

#include "card_flash.h"
#include "dp_cmd.h"
#include "dp_net.h"
#include "wifi_config.h"

#define WIFI_PORT 6502
#define WIFI_JOIN_MS 20000                  // give up on an attempt to join, and start again
#define WIFI_RETRY_MS 5000
#define WIFI_SILENCE_MS 15000               // the computer has stopped in the middle of an upload
#define WIFI_CLOSE_MS 2000                  // it has the answer, but keeps the connection (and others out)

// One flash sector, just below the two BTstack uses in the Bluetooth build (and the one the SDK
// leaves free at the end on the RP2350). A new .uf2 doesn't touch it, so the network survives updates.
#define WIFI_FLASH_OFFSET (PICO_FLASH_SIZE_BYTES - 4 * FLASH_SECTOR_SIZE)
extern char __flash_binary_end;

static wifi_network_t net;
static bool have_net, radio_on, listening;
static enum { W_OFF, W_WAIT, W_JOINING, W_UP } state;
static uint32_t since;                      // ms: when 'state' was entered
static uint32_t attempts, joins, uploads;
static int last_error;
static char hostname[16];

static uint32_t now_ms(void) { return to_ms_since_boot(get_absolute_time()); }

static void wipe(void *p, size_t n) {       // a password: the compiler may leave out a memset() nobody reads after
    memset(p, 0, n);
    __asm__ volatile("" : : "r"(p) : "memory");
}

static void enter(int s) {
    state = s;
    since = now_ms();
}

// ---- the USB serial port ----

static char line_in[WIFI_LINE_MAX + 1];
static uint32_t line_len;
static volatile bool line_ready;            // the interrupt fills line_in; the main loop empties it
static char line_out[240];            // (the USB port takes a line of up to 256)
static volatile bool line_waiting;          // the other way round

void wifi_usb_byte(uint8_t c) {
    static bool too_long;
    if (line_ready) {
        return;                             // one command at a time
    }
    if (c == '\r' || c == '\n') {
        line_in[line_len] = 0;
        line_ready = line_len > 0 && !too_long;
        line_len = 0;
        too_long = false;
    } else if (line_len < WIFI_LINE_MAX) {
        line_in[line_len++] = (char)c;
    } else {
        too_long = true;
    }
}

const char *wifi_usb_line(void) { return line_waiting ? line_out : ""; }
void wifi_usb_line_sent(void) { line_waiting = false; }

static uint32_t stack_used(void);

static long signal_and_address(char ip[16]) {
    int32_t r = 0;
    strcpy(ip, "-");
    if (state == W_UP) {
        cyw43_wifi_get_rssi(&cyw43_state, &r);
        ip4addr_ntoa_r(netif_ip4_addr(&cyw43_state.netif[CYW43_ITF_STA]), ip, 16);
    }
    return (long)r;
}

static void say_status(const char *what) {
    static const char *const names[] = { "off", "waiting to join", "joining", "connected" };
    char name[WIFI_SSID_MAX + 1];
    if (line_waiting) {
        return;
    }
    wifi_shown(name, net.ssid);
    char ip[16];
    long rssi = signal_and_address(ip);
    snprintf(line_out, sizeof line_out,
             "[WIFI] %s%s ip=%s host=%s.local port=%d rssi=%ld joins=%lu/%lu err=%d clients=%lu stack=%lu net=%s\r\n", what,
             !a2pico_radio() ? "no radio" : names[state], ip, hostname, WIFI_PORT, rssi, (unsigned long)joins,
             (unsigned long)attempts, last_error, (unsigned long)uploads, (unsigned long)stack_used(),
             have_net ? name : "-");
    __dmb();
    line_waiting = true;
}

// ---- the main loop's stack ----

#define STACK_FILL 0xA5A5A5A5u
static uint32_t stack[2048] __attribute__((aligned(8)));    // 8 KB

static uint32_t stack_used(void) {          // the most of it ever used, in bytes
    uint32_t i = 0;
    while (i < count_of(stack) && stack[i] == STACK_FILL) {
        i++;
    }
    return sizeof stack - 4 * i;
}

static void __attribute__((naked, noreturn)) run_on(uint32_t *limit, uint32_t *top, void (*f)(void)) {
    __asm volatile("msr psplim, r0\n"
                   "msr psp, r1\n"
                   "mrs r3, control\n"
                   "orr r3, r3, #2\n"        // thread mode uses PSP, interrupts still MSP
                   "msr control, r3\n"
                   "isb\n"
                   "blx r2\n"
                   "bkpt #0\n");
}

void wifi_run(void (*main_loop)(void)) {
    for (uint32_t i = 0; i < count_of(stack); i++) {
        stack[i] = STACK_FILL;
    }
    run_on(stack, stack + count_of(stack), main_loop);
}

// ---- the network kept in flash ----

#if A2PICOMB_OTA                // the firmware runs from a slot, mapped to XIP_BASE; the record is outside both
#define RECORD_BASE XIP_NOCACHE_NOALLOC_NOTRANSLATE_BASE
#else
#define RECORD_BASE XIP_BASE
#endif
static const uint8_t *flash_record(void) { return (const uint8_t *)(RECORD_BASE + WIFI_FLASH_OFFSET); }

static bool flash_store(const wifi_network_t *n) {
    static uint8_t record[WIFI_RECORD];
    memset(record, 0xFF, sizeof record);
    if (n) {
        wifi_record_make(record, n);
    }
    card_flash_write(WIFI_FLASH_OFFSET, n ? record : NULL, sizeof record);
    bool ok = memcmp(flash_record(), record, sizeof record) == 0;
    wipe(record, sizeof record);
    return ok;
}

// ---- the TCP server: one computer at a time ----

static struct tcp_pcb *client;
static struct pbuf *pending;                // received, not yet taken by dp_net.c
static uint32_t heard_ms;                   // when the computer last sent something, or had its answer
static bool answered;                       // it has been sent its answer
static bool ended;                          // it has closed its sending side, after an endless stream
static uint8_t reply[DPN_HEADER];

static void client_gone(void) {
    if (pending) {
        pbuf_free(pending);
        pending = NULL;
    }
    client = NULL;
    dpn_close();
}

static void client_forget(void) {           // no more callbacks from this connection
    tcp_arg(client, NULL);
    tcp_recv(client, NULL);
    tcp_err(client, NULL);
}

static void client_abort(void) {
    struct tcp_pcb *pcb = client;
    client_forget();
    client_gone();
    tcp_abort(pcb);
}

static err_t client_close(void) {
    struct tcp_pcb *pcb = client;
    client_forget();
    client_gone();
    if (tcp_close(pcb) != ERR_OK) {
        tcp_abort(pcb);
        return ERR_ABRT;
    }
    return ERR_OK;
}

static void on_error(void *arg, err_t err) {  // lwIP has freed the connection
    (void)arg;
    (void)err;
    client_gone();
}

static void hand_over(void) {               // what has come in, to dp_net.c
    while (pending) {
        uint32_t n = dpn_data(pending->payload, pending->len);
        if (n == 0) {
            break;                          // the live buffer is full, or Core 1 is still to begin
        }
        tcp_recved(client, (uint16_t)n);
        pending = pbuf_free_header(pending, (uint16_t)n);
    }
}

// Adds a packet to 'pending', filling up the last buffer there first. The radio's driver has only
// PBUF_POOL_SIZE of them for all that comes in: many small packets, each in one of its own, would use them
// up while the 6502 isn't reading.
static void keep(struct pbuf *p) {
    if (pending) {
        struct pbuf *last = pending;
        while (last->next) {
            last = last->next;
        }
        uint8_t *end = (uint8_t *)last + LWIP_MEM_ALIGN_SIZE(sizeof(struct pbuf)) + LWIP_MEM_ALIGN_SIZE(PBUF_POOL_BUFSIZE);
        uint8_t *to = (uint8_t *)last->payload + last->len;
        bool from_pool = (last->type_internal & PBUF_TYPE_ALLOC_SRC_MASK) == PBUF_TYPE_ALLOC_SRC_MASK_STD_MEMP_PBUF_POOL;
        if (from_pool && last->ref == 1 && p->next == NULL && p->ref == 1 && to < end) {
            uint16_t n = (uint16_t)LWIP_MIN(end - to, p->len);
            memcpy(to, p->payload, n);
            last->len += n;
            for (struct pbuf *q = pending; q; q = q->next) {
                q->tot_len += n;
            }
            p->len -= n;
            p->tot_len -= n;
            if (p->len == 0) {
                pbuf_free(p);
                return;
            }
            memmove(p->payload, (uint8_t *)p->payload + n, p->len);     // (so that this one can be filled too)
        }
        pbuf_cat(pending, p);
    } else {
        pending = p;
    }
}

static err_t on_receive(void *arg, struct tcp_pcb *pcb, struct pbuf *p, err_t err) {
    (void)arg;
    if (p == NULL) {                        // the computer has closed it, or only its sending side
        hand_over();
        ended = dpn_end(!pending);
        return ended ? ERR_OK : client_close();     // (at once: it may connect again before server_task() runs)
    }
    if (err != ERR_OK) {
        pbuf_free(p);
        return err;
    }
    if (!answered) {                        // (afterwards the time runs from the answer, whatever still comes)
        heard_ms = now_ms();
    }
    keep(p);
    return ERR_OK;
}

static err_t on_accept(void *arg, struct tcp_pcb *pcb, err_t err) {
    (void)arg;
    if (err != ERR_OK || pcb == NULL) {
        return ERR_VAL;
    }
    if (client) {                           // busy
        tcp_abort(pcb);
        return ERR_ABRT;
    }
    client = pcb;
    answered = false;
    ended = false;
    uploads++;
    heard_ms = now_ms();
    tcp_nagle_disable(pcb);
    pcb->so_options |= SOF_KEEPALIVE;       // notice a computer that has vanished (12 s)
    pcb->keep_idle = 6000;
    pcb->keep_intvl = 2000;
    pcb->keep_cnt = 3;
    tcp_recv(pcb, on_receive);
    tcp_err(pcb, on_error);
    dpn_open();
    return ERR_OK;
}

static void server_task(void) {
    hand_over();
    if (client && ended && !dpn_end(!pending)) {
        client_close();
    }
    uint8_t event[DPN_EVENT];
    bool answer = dpn_reply(reply);         // (also finishes with a computer that has gone)
    if (!client) {
        return;
    }
    if (answer) {
        if (tcp_write(client, reply, sizeof reply, TCP_WRITE_FLAG_COPY) != ERR_OK || tcp_output(client) != ERR_OK) {
            client_abort();
        }
        answered = true;
        heard_ms = now_ms();
    } else if (answered) {
        bool taken = !client->unsent && !client->unacked;       // (if not, lwIP may still have to send it again)
        if (now_ms() - heard_ms > (taken ? WIFI_CLOSE_MS : WIFI_SILENCE_MS)) {
            client_close();
        }
    } else if (tcp_sndqueuelen(client) < 2 && tcp_sndbuf(client) >= DPN_EVENT && dpn_event(event)) {
        // (two at a time: each takes a quarter of lwIP's memory until it is acknowledged, and the answer at the end
        // must find room. When the network is slow, the newest joystick is better than all of them anyway)
        if (tcp_write(client, event, sizeof event, TCP_WRITE_FLAG_COPY) == ERR_OK) {
            dpn_event_sent();
            tcp_output(client);             // (if this fails, lwIP tries again by itself)
        }
    } else if (dpn_wants_data() && !pending && now_ms() - heard_ms > WIFI_SILENCE_MS) {
        client_abort();
    }
}

static bool server_start(void) {
    struct tcp_pcb *pcb = tcp_new_ip_type(IPADDR_TYPE_V4);
    if (!pcb) {
        return false;
    }
    if (tcp_bind(pcb, IP_ANY_TYPE, WIFI_PORT) != ERR_OK) {
        tcp_close(pcb);
        return false;
    }
    struct tcp_pcb *l = tcp_listen_with_backlog(pcb, 1);
    if (!l) {
        tcp_close(pcb);
        return false;
    }
    tcp_accept(l, on_accept);
    return true;
}

// ---- joining ----

// The radio's driver hands over packets for as long as more keep coming. Sound can't wait for that
// (about 10 ms of it is buffered), so it goes first after every packet.
static netif_input_fn packet_in;

static err_t packet_then_sound(struct pbuf *p, struct netif *n) {
    err_t err = packet_in(p, n);
    usb_audio_top_up();
    return err;
}

#if A2PICOMB_CRASH_REPORT
// The radio's driver waits here, a millisecond at a time and up to a second for each command, when the
// radio doesn't answer (the linker puts this in its place: --wrap in CMakeLists.txt)
void __real_cyw43_await_background_or_timeout_us(uint32_t us);
void __wrap_cyw43_await_background_or_timeout_us(uint32_t us) {
    crash_alive();
    __real_cyw43_await_background_or_timeout_us(us);
}

// Every packet comes through here, also one the driver then drops for want of memory; and packets can
// keep the main loop in the driver for as long as they come.
void __real_cyw43_cb_process_ethernet(void *data, int itf, size_t len, const uint8_t *buf);
void __wrap_cyw43_cb_process_ethernet(void *data, int itf, size_t len, const uint8_t *buf) {
    crash_alive();
    __real_cyw43_cb_process_ethernet(data, itf, len, buf);
}
#endif

static bool radio_start(void) {             // loads the radio's firmware: some 100 ms, once
    if (radio_on) {
        return true;
    }
    last_error = cyw43_arch_init();
    if (last_error) {
        return false;
    }
    cyw43_arch_enable_sta_mode();
    if (!(cyw43_state.itf_state & (1 << CYW43_ITF_STA))) {      // it didn't start: from the beginning again
        cyw43_ll_deinit(&cyw43_state.cyw43_ll);     // cyw43_deinit() leaves out its PIO and DMA at this stage
        cyw43_arch_deinit();
        last_error = CYW43_LINK_FAIL;
        return false;
    }
    struct netif *sta = &cyw43_state.netif[CYW43_ITF_STA];
    if (sta->input != packet_then_sound) {
        packet_in = sta->input;
        sta->input = packet_then_sound;
    }
    netif_set_hostname(&cyw43_state.netif[CYW43_ITF_STA], hostname);
    mdns_resp_init();
    mdns_resp_add_netif(&cyw43_state.netif[CYW43_ITF_STA], hostname);
    radio_on = true;
    return true;
}

static void join(void) {
    // WPA2 first; every other attempt WPA3, for networks that only have that
    uint32_t auth = !net.pass[0] ? CYW43_AUTH_OPEN
                    : attempts & 1 ? CYW43_AUTH_WPA3_WPA2_AES_PSK : CYW43_AUTH_WPA2_AES_PSK;
    attempts++;
    if (!radio_start()) {
        enter(W_WAIT);
        return;
    }
    dhcp_start(&cyw43_state.netif[CYW43_ITF_STA]);    // from the beginning: leave() gave the address up
    cyw43_wifi_pm(&cyw43_state, CYW43_NONE_PM);       // power saving delays what comes in
    last_error = cyw43_arch_wifi_connect_async(net.ssid, net.pass[0] ? net.pass : NULL, auth);
    enter(last_error ? W_WAIT : W_JOINING);
}

static void leave(void) {
    if (client) {
        client_abort();
    }
    if (radio_on) {
        // give the address up too: on another network the old one would look like being connected
        struct netif *sta = &cyw43_state.netif[CYW43_ITF_STA];
        dhcp_release_and_stop(sta);
        cyw43_wifi_leave(&cyw43_state, CYW43_ITF_STA);
    }
}

static bool use_network(const wifi_network_t *n) {      // NULL: none. Returns whether the flash took it
    leave();
    memset(&net, 0, sizeof net);
    have_net = n != NULL;
    if (n) {
        net = *n;
    }
    attempts = joins = 0;
    last_error = 0;
    bool ok = flash_store(n);
    enter(n ? W_WAIT : W_OFF);
    since -= WIFI_RETRY_MS;                 // at once
    return ok;
}

// ---- commands from the Apple II (dp_cmd.h) ----

#define WIFI_SCAN_MS 10000                  // it takes about 3 s
static wifi_heard_t __scratch_x("dp_cmd") heard;   // (see dp_cmd.c)
static bool scanning;
static uint32_t scan_ms;

static int on_heard(void *env, const cyw43_ev_scan_result_t *r) {
    (void)env;
    if (scanning && r) {
        wifi_heard_add(&heard, r->ssid, r->ssid_len, r->rssi, r->auth_mode != 0);
    }
    return 0;
}

static void slot_command(const char *line) {
    _Static_assert(WIFI_HEARD_TEXT <= DP_CMD_ANSWER && WIFI_LINE_MAX <= DP_CMD_MAX, "room for the answers and commands");
    wifi_network_t given;
    wifi_cmd_t cmd = line ? wifi_parse_slot(line, &heard, &given) : WIFI_CMD_BAD;
    if (cmd == WIFI_CMD_STATUS) {
        // lines: 0 no radio, 1 no network, 2 waiting to join, 3 joining, 4 connected; attempts; the last one's error
        // (-2 no such network, -3 wrong password); signal in dBm; address; this card's name; the network's
        char ip[16], name[WIFI_SSID_MAX + 1];
        long rssi = signal_and_address(ip);
        wifi_shown(name, net.ssid);
        snprintf(dp_cmd_text, sizeof dp_cmd_text, "%d\r%lu\r%d\r%ld\r%s\r%s.local\r%s\r", a2pico_radio() ? state + 1 : 0,
                 (unsigned long)attempts, last_error, rssi, ip, hostname, name);
        dp_cmd_finish(DP_CMD_OK, dp_cmd_text);
    } else if (cmd == WIFI_CMD_BAD) {
        dp_cmd_finish(DP_CMD_REFUSED, "bad command");
    } else if (!a2pico_radio()) {
        dp_cmd_finish(DP_CMD_REFUSED, "this card has no radio");
    } else if (client && cmd == WIFI_CMD_SCAN) {     // (not the others: a computer mustn't be able to keep the card here)
        dp_cmd_finish(DP_CMD_REFUSED, "a computer is using the card");
    } else if (cmd == WIFI_CMD_SCAN) {
        static cyw43_wifi_scan_options_t options;
        if (state == W_JOINING) {
            leave();
            enter(W_WAIT);
        }
        heard.n = 0;
        if (!radio_start() || cyw43_wifi_scan(&cyw43_state, &options, NULL, on_heard) != 0) {
            dp_cmd_finish(DP_CMD_REFUSED, "the radio did not answer");
        } else {
            scanning = true;                // scan_task() gives the answer
            scan_ms = now_ms();
        }
    } else {
        bool ok = use_network(cmd == WIFI_CMD_SET ? &given : NULL);
        dp_cmd_finish(ok ? DP_CMD_OK : DP_CMD_REFUSED, ok ? "" : "the card could not save it");
    }
    wipe(&given, sizeof given);
}

static void slot_task(void) {
    const char *line;
    if (scanning && (!cyw43_wifi_scan_active(&cyw43_state) || now_ms() - scan_ms > WIFI_SCAN_MS)) {
        scanning = false;
        wifi_heard_text(&heard, dp_cmd_text);
        dp_cmd_finish(DP_CMD_OK, dp_cmd_text);
    }
    if (dp_cmd_take(&line)) {
        scanning = false;
        slot_command(line);
    }
}

// ---- commands from the USB port ----

static void command(void) {
    wifi_network_t given;
    wifi_cmd_t cmd = wifi_parse(line_in, &given);
    wipe(line_in, sizeof line_in);          // don't leave the password about
    __dmb();
    line_ready = false;
    switch (cmd) {
    case WIFI_CMD_SET:
        bool saved = use_network(&given);
        say_status(saved ? "saved; " : "NOT SAVED (flash error); ");
        break;
    case WIFI_CMD_FORGET:
        bool erased = use_network(NULL);
        say_status(erased ? "forgotten; " : "NOT ERASED (flash error); ");
        break;
    case WIFI_CMD_STATUS:
        say_status("");
        break;
    case WIFI_CMD_BAD:
        if (!line_waiting) {
            snprintf(line_out, sizeof line_out, "[WIFI] bad command\r\n");
            __dmb();
            line_waiting = true;
        }
        break;
    case WIFI_CMD_SCAN:                     // (only from the Apple II)
    case WIFI_CMD_NONE:
        break;
    }
    wipe(&given, sizeof given);
}

void wifi_init(void) {
    char id[2 * PICO_UNIQUE_BOARD_ID_SIZE_BYTES + 1];
    pico_get_unique_board_id_string(id, sizeof id);
    snprintf(hostname, sizeof hostname, "a2pico-%s", id + sizeof id - 5);
    for (char *p = hostname; *p; p++) {
        if (*p >= 'A' && *p <= 'F') {
            *p += 'a' - 'A';
        }
    }
    // (a firmware that has grown over the record would read its own code there: not a valid record)
    have_net = (uintptr_t)&__flash_binary_end <= XIP_BASE + WIFI_FLASH_OFFSET && wifi_record_read(flash_record(), &net);
    if (have_net && a2pico_radio()) {
        enter(W_WAIT);
        since -= WIFI_RETRY_MS;
    }
}

bool wifi_joined(void) { return state == W_UP; }

void wifi_stop(void) {          // (an access point can be slow to take a card back that vanished: 17 s seen)
    leave();
    enter(W_OFF);
}

void wifi_task(void) {
    if (line_ready) {
        command();
    }
    slot_task();
    if (!a2pico_radio()) {
        return;
    }
    if (radio_on) {
        cyw43_arch_poll();
        server_task();
    }
    int link;
    switch (state) {
    case W_OFF:
        break;
    case W_WAIT:
        if (!scanning && now_ms() - since >= WIFI_RETRY_MS) {
            join();
        }
        break;
    case W_JOINING:
        link = cyw43_tcpip_link_status(&cyw43_state, CYW43_ITF_STA);
        if (link == CYW43_LINK_UP) {
            joins++;
            last_error = 0;
            listening = listening || server_start();
            enter(W_UP);
        } else if (link < 0 || now_ms() - since > WIFI_JOIN_MS) {
            last_error = link;              // -1 failed, -2 no such network, -3 wrong password
            leave();
            enter(W_WAIT);
        }
        break;
    case W_UP:
        link = cyw43_tcpip_link_status(&cyw43_state, CYW43_ITF_STA);
        if (link != CYW43_LINK_UP) {
            last_error = link;
            leave();
            enter(W_WAIT);
        }
        break;
    }
}
