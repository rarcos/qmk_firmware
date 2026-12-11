// Copyright 2026 Ricardo Arcos
// SPDX-License-Identifier: GPL-2.0-or-later

/* 2.4 GHz link to the GMK68's stock USB dongle (36b0:3002), on INGCHIPS's 2.4G
 * library (BLE_2P4G_Switch.lib, which has no licence: it is linked from a local
 * copy, see post_rules.mk, and is not part of QMK).
 *
 * The protocol is the stock firmware's (wireless.md has the details and how it
 * was tested):
 *
 *  - The keyboard is the master: it sends a frame, the dongle acknowledges it
 *    and its replies ride in the acknowledgement. A frame is a header byte (SN
 *    in bit 1, NESN in bit 2, as in INGCHIPS's reliable_tx example) and a
 *    payload. SN toggles on every acknowledgement; a reply is new when its SN
 *    equals our NESN, which then toggles; a frame that isn't acknowledged is
 *    sent again unchanged.
 *  - Radio: 1M PHY, whitening on (index 0), CRC init 0x123456, frequencies
 *    2405, 2417, 2430, 2445, 2460 and 2469 MHz.
 *  - Pairing, on address 0x1234567a at TX power 8: the dongle listens there
 *    for about 500 ms after it is plugged in, on 2405 MHz. Keyboard a5 01,
 *    dongle a5 01, keyboard a5 02 + new address; once that frame is
 *    acknowledged both sides use the new address; dongle a5 02 + address,
 *    keyboard a5 03, dongle a5 03: bonded. Then TX power 0x3f.
 *  - Connecting to a bonded dongle: keyboard a6 01, dongle a6 03. The dongle
 *    offers a6 01 when it wants the handshake again.
 *  - Reports: payload a0 <type> <report> (gmk68_2p4g_link.h). The dongle's a0
 *    <byte> is the host's keyboard LED state.
 *  - The dongle's receive timeout is 45 ms, and a dongle that hears nothing
 *    moves to another frequency: the keyboard polls at least every 8 ms, and
 *    looks for a lost dongle by sweeping the six frequencies, one frame each.
 */

#include <string.h>

#include "ch.h"
#include "hal.h"
#include "platform_api.h"
#include "ing916_gen_os.h"
#include "ing916_irq.h"
#include "ing_2p4g.h"
#include "gmk68_2p4g_link.h"
#include "gmk68_radio.h"

/*===========================================================================*/
/* Parameters.                                                               */
/*===========================================================================*/

#define PAIR_ADDR 0x1234567aU
#define CRC_INIT 0x123456U
#define TXPOW_PAIR 8U
#define TXPOW_LINK 0x3fU
#define NUM_FREQS 6U

/* Waiting for the library's event (acknowledgement or timeout, ~2 ms). */
#define EVENT_TIMEOUT TIME_MS2I(20)
/* Idle poll while connected: below the dongle's 45 ms receive timeout. */
#define POLL_INTERVAL TIME_MS2I(8)
/* Connected: misses before hopping to the next frequency on every frame, and
 * before treating the dongle as lost (about 1 s of sweeping). */
#define HOP_AFTER_MISSES 5U
#define LOST_AFTER_MISSES 400U
/* Searching: pause after each sweep, short for the first seconds. */
#define SEARCH_FAST_MS 10000U
#define SWEEP_PAUSE_FAST TIME_MS2I(10)
#define SWEEP_PAUSE_SLOW TIME_MS2I(200)
/* Searching, with acknowledgements but no a6 03: ask again. */
#define HANDSHAKE_RETRY_MS 500U
/* Pairing: how long to send pairing frames, and misses before starting over
 * once the dongle had answered. */
#define PAIR_TIMEOUT_MS 60000U
#define PAIR_RESTART_MISSES 300U

/* Frames in a row with no event from the library (or refused): restart the
 * radio (back to BLE mode and into 2.4G again). */
#define RADIO_STUCK_FRAMES 100U

#define MAX_PAYLOAD 33U /* a0 0c + 31 bytes */
#define QUEUE_LEN 32U
#define NUM_TYPES 5U /* 0x0b-0x0f */

#define EVT_REQ EVENT_MASK(0)
#define EVT_DATA EVENT_MASK(1)

/* Not declared in the port's copy of the bundle headers (btstack_event.h). */
typedef void (*f_btstack_user_runnable)(void *data, uint16_t user_value);
uint32_t btstack_push_user_runnable(f_btstack_user_runnable fun, void *data, const uint16_t user_value);

/* The library's interrupt entry. */
extern uint32_t _2P4G_IrqHandler(int irq);

static const uint16_t freqs[NUM_FREQS] = {2405, 2417, 2430, 2445, 2460, 2469};

/*===========================================================================*/
/* State.                                                                    */
/*===========================================================================*/

typedef struct {
    uint8_t len;
    uint8_t data[MAX_PAYLOAD];
} payload_t;

/* Counters, for a debugger (gmk68_2p4g_stats over SWD). */
typedef struct {
    uint32_t frames, acks, misses, no_event, start_errors, replies;
    uint32_t hops, lost, connects, pairings, switch_errors, dropped, restarts;
    uint32_t addr;
    uint8_t  state, freq;
} gmk68_2p4g_stats_t;
volatile gmk68_2p4g_stats_t gmk68_2p4g_stats;
#define STATS gmk68_2p4g_stats

/* Requests from the main thread. */
static thread_t          *link_tp;
static volatile bool      req_on;
static volatile bool      req_pair;
static volatile uint32_t  bond;
static volatile bool      new_bond;
static volatile uint32_t  new_bond_addr;
static volatile uint8_t   state = GMK68_LINK_OFF;
static volatile uint8_t   host_leds;

/* Report queue (main thread -> link thread), under the kernel lock. The last
 * report of each type is kept too, sent again on every (re)connection so the
 * dongle never keeps a key the keyboard has released. */
static payload_t queue[QUEUE_LEN];
static uint8_t   q_head, q_count;
static payload_t last_report[NUM_TYPES];

/* Library event, from its interrupt callback. */
static binary_semaphore_t ev_sem;
static ING2P4G_RxPacket   ev_pkt;
static volatile uint8_t   ev_status;

/* Session, link thread only. */
static ING2P4G_Config_t cfg;
static uint8_t          sn, nesn;
static payload_t        pending;
static bool             has_pending;
static uint8_t          freq_idx;
static uint8_t          tx_buf[1U + MAX_PAYLOAD];
static unsigned         radio_fails;
static bool             radio_stuck;

static void set_state(gmk68_link_state_t s) {
    state       = (uint8_t)s;
    STATS.state = (uint8_t)s;
}

/*===========================================================================*/
/* What the library imports and GCC doesn't provide.                         */
/*===========================================================================*/

/* Arm Compiler's printf entry and format markers (only its version print
 * uses them), the SDK's pin function select (only its debug pins) and a
 * delay. */
int __2printf(const char *fmt, ...) {
    (void)fmt;
    return 0;
}
const int _printf_d = 0, _printf_int_dec = 0, _printf_percent = 0, _printf_s = 0, _printf_str = 0;

void SetGPIOFuncSel(uint8_t io, uint8_t func) {
    (void)io;
    (void)func;
}

void DelayMS(uint32_t ms) {
    uint64_t end = platform_get_us_time() + (uint64_t)ms * 1000U;
    while (platform_get_us_time() < end) {
    }
}

/*===========================================================================*/
/* Interrupt table.                                                          */
/*===========================================================================*/

/* The library takes the link layer's interrupt (exception 28, IRQ 12) in 2.4G
 * mode. ing2p4g_init_dual_mode() points VTOR at __Vectors. The platform's
 * table is wherever VTOR points when the app runs (in RAM on the GMK68; the
 * flash at 0x02002000 holds only the platform's stack pointer and reset
 * address), so it is copied here with exception 28 wrapped. */
#define VEC_MAX_LINES 64U

__attribute__((aligned(512))) uint32_t __Vectors[16U + VEC_MAX_LINES];
static uint32_t                        old_irq12;

static void irq12_wrapper(void) {
    if (_2P4G_IrqHandler(28) == 0U) {
        ((void (*)(void))old_irq12)();
    }
}

static void vectors_install(void) {
    const uint32_t *old   = (const uint32_t *)SCB->VTOR;
    uint32_t        lines = ((SCnSCB->ICTR & 0xFU) + 1U) * 32U;
    uint32_t        n     = 16U + (lines > VEC_MAX_LINES ? VEC_MAX_LINES : lines);

    chSysLock();
    for (uint32_t i = 0U; i < n; i++) {
        __Vectors[i] = old[i];
    }
    old_irq12     = __Vectors[28];
    __Vectors[28] = (uint32_t)irq12_wrapper;
    __DSB();
    ing2p4g_init_dual_mode();
    __DSB();
    __ISB();
    chSysUnlock();
}

/*===========================================================================*/
/* Radio start and mode switches.                                            */
/*===========================================================================*/

static bool             radio_ready;
static volatile bool    switch_done;
static volatile int     switch_result;

/* Mode switches run on the BLE host thread, as in INGCHIPS's example. */
static void do_switch(void *data, uint16_t to_2g4) {
    (void)data;
    if (to_2g4 != 0U) {
        platform_config(PLATFORM_CFG_LL_DBG_FLAGS, 0x20);
        switch_result = (int)ing2p4g_switch_to_2G4(&cfg);
    } else {
        platform_config(PLATFORM_CFG_LL_DBG_FLAGS, 0x10);
        switch_result = (int)ing2p4g_switch_to_BLE();
    }
    switch_done = true;
}

static bool radio_switch(bool to_2g4) {
    switch_done = false;
    if (btstack_push_user_runnable(do_switch, NULL, to_2g4 ? 1U : 0U) != 0U) {
        STATS.switch_errors++;
        return false;
    }
    for (unsigned i = 0U; i < 100U && !switch_done; i++) {
        chThdSleepMilliseconds(10);
    }
    if (!switch_done || switch_result != 0) {
        STATS.switch_errors++;
        return false;
    }
    return true;
}

/* The library needs the platform's BLE host thread (mode switches run on it,
 * its allocations need the controller) and the interrupt table. Bluetooth
 * may have started the host already. */
static bool radio_init(void) {
    if (radio_ready) {
        return true;
    }
    if (!gmk68_radio_start()) {
        return false;
    }
    for (unsigned i = 0U; i < 300U && !gmk68_radio_ready(); i++) {
        chThdSleepMilliseconds(10);
    }
    if (!gmk68_radio_ready()) {
        return false;
    }
    vectors_install();
    radio_ready = true;
    return true;
}

static void on_event(void) {
    bool entered;

    ing2p4g_clear_event_int();
    ev_status = (uint8_t)ing2p4g_get_rx_data(&ev_pkt);
    /* Not a ChibiOS ISR: the library calls this from exception 28. */
    entered = ing916ForeignIsrEnter();
    chSysLockFromISR();
    chBSemSignalI(&ev_sem);
    chSysUnlockFromISR();
    ing916ForeignIsrLeave(entered);
    ing916RequestReschedule();
}

static void set_freq(uint8_t idx) {
    freq_idx   = idx;
    STATS.freq = idx;
    (void)ing2p4g_set_channel(freqs[idx]);
}

static void next_freq(void) {
    set_freq((uint8_t)((freq_idx + 1U) % NUM_FREQS));
}

static void set_addr(uint32_t addr, uint8_t txpow) {
    cfg.AccAddr = addr;
    cfg.TXPOW   = txpow;
    STATS.addr  = addr;
    (void)ing2p4g_set_access_address(addr);
    (void)ing2p4g_set_tx_power(txpow);
}

/*===========================================================================*/
/* Frames.                                                                   */
/*===========================================================================*/

static void set_pending(const uint8_t *p, uint8_t n) {
    memcpy(pending.data, p, n);
    pending.len = n;
    has_pending = true;
}

static void reset_sequence(void) {
    sn = nesn   = 0U;
    has_pending = false;
}

static void queue_clear(void) {
    chSysLock();
    STATS.dropped += q_count;
    q_count = 0U;
    chSysUnlock();
}

/* Takes the next queued report as the pending payload. */
static bool queue_take(void) {
    bool got = false;

    chSysLock();
    if (q_count != 0U) {
        pending = queue[q_head];
        q_head  = (uint8_t)((q_head + 1U) % QUEUE_LEN);
        q_count--;
        got = true;
    }
    chSysUnlock();
    if (got) {
        has_pending = true;
    }
    return got;
}

static bool queue_empty(void) {
    return q_count == 0U;
}

/* On (re)connection: queue the last report of each type. */
static void queue_resend_last(void) {
    chSysLock();
    q_count = 0U;
    for (unsigned t = 0U; t < NUM_TYPES; t++) {
        if (last_report[t].len != 0U && q_count < QUEUE_LEN) {
            queue[(q_head + q_count) % QUEUE_LEN] = last_report[t];
            q_count++;
        }
    }
    chSysUnlock();
}

/* One frame: the pending payload, or an empty one. Returns true if the
 * dongle acknowledged it; *rxn is the length of a new reply in rx, or 0. */
static bool exchange(uint8_t *rx, uint8_t *rxn) {
    uint8_t n = 1U;

    *rxn      = 0U;
    tx_buf[0] = (uint8_t)((sn << 1) | (nesn << 2));
    if (has_pending) {
        memcpy(&tx_buf[1], pending.data, pending.len);
        n = (uint8_t)(n + pending.len);
    }
    STATS.frames++;
    chBSemReset(&ev_sem, true);
    if (ing2p4g_start_2p4g_tx(n, tx_buf) != ING2P4G_SUCCESS) {
        STATS.start_errors++;
        if (++radio_fails >= RADIO_STUCK_FRAMES) {
            radio_stuck = true;
        }
        chThdSleepMilliseconds(1);
        return false;
    }
    if (chBSemWaitTimeout(&ev_sem, EVENT_TIMEOUT) != MSG_OK) {
        STATS.no_event++;
        if (++radio_fails >= RADIO_STUCK_FRAMES) {
            radio_stuck = true;
        }
        return false;
    }
    radio_fails = 0U;
    if (ev_status != (uint8_t)ING2P4G_SUCCESS) {
        STATS.misses++;
        return false;
    }
    STATS.acks++;
    sn ^= 1U;
    has_pending = false;
    if (ev_pkt.DataLen > 1U && nesn == ((ev_pkt.Data[0] >> 1) & 1U)) {
        uint8_t len = (uint8_t)(ev_pkt.DataLen - 1U);
        nesn ^= 1U;
        if (len > MAX_PAYLOAD) {
            len = MAX_PAYLOAD;
        }
        memcpy(rx, &ev_pkt.Data[1], len);
        *rxn = len;
        STATS.replies++;
    }
    return true;
}

/* Waits up to timeout for a request or (if data) a queued report. */
static void wait_events(sysinterval_t timeout, bool data) {
    (void)chEvtWaitAnyTimeout(EVT_REQ | (data ? EVT_DATA : 0U), timeout);
}

static bool interrupted(void) {
    return !req_on || req_pair || radio_stuck;
}

/*===========================================================================*/
/* Session states.                                                           */
/*===========================================================================*/

typedef enum { S_NO_BOND, S_SEARCH, S_CONNECTED, S_PAIR, S_END } session_t;

static session_t run_no_bond(void) {
    set_state(GMK68_LINK_NO_BOND);
    while (!interrupted()) {
        queue_clear();
        if (bond != 0U) {
            return S_SEARCH;
        }
        wait_events(TIME_MS2I(500), false);
    }
    return S_END;
}

/* Looks for the bonded dongle and shakes hands (a6 01 / a6 03). */
static session_t run_search(void) {
    static const uint8_t a6_01[2] = {0xa6, 0x01};
    uint8_t              rx[MAX_PAYLOAD], rxn;
    systime_t            start     = chVTGetSystemTimeX();
    systime_t            last_ask  = start;
    bool                 locked    = false;
    unsigned             misses    = 0U;
    uint8_t              swept     = 0U;

    set_state(GMK68_LINK_SEARCHING);
    set_addr(bond, TXPOW_LINK);
    reset_sequence();
    set_pending(a6_01, sizeof a6_01);
    set_freq(0U);
    while (!interrupted()) {
        if (bond != cfg.AccAddr) {
            return bond != 0U ? S_SEARCH : S_NO_BOND;
        }
        queue_clear();
        if (!exchange(rx, &rxn)) {
            if (locked && ++misses >= HOP_AFTER_MISSES) {
                locked = false;
            }
            if (!locked) {
                next_freq();
                if (++swept >= NUM_FREQS) {
                    swept = 0U;
                    wait_events(TIME_I2MS(chVTTimeElapsedSinceX(start)) < SEARCH_FAST_MS ? SWEEP_PAUSE_FAST : SWEEP_PAUSE_SLOW, false);
                }
            }
            continue;
        }
        misses = 0U;
        swept  = 0U;
        locked = true;
        if (rxn >= 2U && rx[0] == 0xa6) {
            if (rx[1] == 0x03) {
                return S_CONNECTED;
            }
            if (rx[1] == 0x01 && !has_pending) {
                set_pending(a6_01, sizeof a6_01);
                last_ask = chVTGetSystemTimeX();
            }
        }
        if (!has_pending && TIME_I2MS(chVTTimeElapsedSinceX(last_ask)) >= HANDSHAKE_RETRY_MS) {
            set_pending(a6_01, sizeof a6_01);
            last_ask = chVTGetSystemTimeX();
        }
    }
    return S_END;
}

static session_t run_connected(void) {
    static const uint8_t a6_01[2] = {0xa6, 0x01};
    uint8_t              rx[MAX_PAYLOAD], rxn;
    unsigned             misses = 0U;
    bool                 more   = true;

    set_state(GMK68_LINK_CONNECTED);
    STATS.connects++;
    queue_resend_last();
    while (!interrupted()) {
        if (bond != cfg.AccAddr) {
            return bond != 0U ? S_SEARCH : S_NO_BOND;
        }
        if (!has_pending) {
            (void)queue_take();
        }
        if (!has_pending && !more) {
            wait_events(POLL_INTERVAL, true);
            if (interrupted()) {
                break;
            }
            (void)queue_take();
        }
        if (exchange(rx, &rxn)) {
            misses = 0U;
            more   = rxn != 0U || !queue_empty();
            if (rxn >= 2U && rx[0] == 0xa0) {
                host_leds = rx[1];
            } else if (rxn >= 2U && rx[0] == 0xa6 && rx[1] == 0x01) {
                /* The dongle lost the link on its side and offers the
                 * handshake: answer it, then send the current state. */
                set_pending(a6_01, sizeof a6_01);
            } else if (rxn >= 2U && rx[0] == 0xa6 && rx[1] == 0x03) {
                queue_resend_last();
            }
            continue;
        }
        more = true;
        if (++misses >= HOP_AFTER_MISSES) {
            next_freq();
            STATS.hops++;
        }
        if (misses >= LOST_AFTER_MISSES) {
            STATS.lost++;
            return S_SEARCH;
        }
    }
    return S_END;
}

static uint32_t random_addr(void) {
    uint32_t a;

    do {
        a = ((uint32_t)platform_rand() << 16) ^ (uint32_t)platform_rand() ^ (uint32_t)platform_get_us_time();
    } while (a == 0U || a == 0xffffffffU || a == PAIR_ADDR || a == bond);
    return a;
}

/* The stock keyboard's pairing (wireless.md). */
static session_t run_pair(void) {
    static const uint8_t a5_01[2] = {0xa5, 0x01};
    static const uint8_t a5_03[2] = {0xa5, 0x03};
    uint8_t              rx[MAX_PAYLOAD], rxn, msg[6];
    systime_t            start  = chVTGetSystemTimeX();
    uint32_t             addr   = random_addr();
    unsigned             step   = 1U;
    unsigned             misses = 0U;
    bool                 locked = false;

    req_pair = false;
    set_state(GMK68_LINK_PAIRING);
    set_addr(PAIR_ADDR, TXPOW_PAIR);
    reset_sequence();
    set_pending(a5_01, sizeof a5_01);
    set_freq(0U);
    while (req_on && !req_pair && !radio_stuck && TIME_I2MS(chVTTimeElapsedSinceX(start)) < PAIR_TIMEOUT_MS) {
        bool sending_a5_02 = step == 2U && has_pending;
        bool acked;

        queue_clear();
        acked = exchange(rx, &rxn);
        if (acked && sending_a5_02) {
            /* As the stock keyboard: both sides move to the new address as
             * soon as a5 02 is acknowledged. */
            set_addr(addr, TXPOW_PAIR);
        }
        if (!acked) {
            if (!locked) {
                next_freq();
            } else if (++misses >= PAIR_RESTART_MISSES) {
                locked = false;
                misses = 0U;
                step   = 1U;
                set_addr(PAIR_ADDR, TXPOW_PAIR);
                reset_sequence();
                set_pending(a5_01, sizeof a5_01);
            }
            continue;
        }
        misses = 0U;
        locked = true;
        if (rxn < 2U || rx[0] != 0xa5) {
            continue;
        }
        if (step == 1U && rx[1] == 0x01) {
            msg[0] = 0xa5;
            msg[1] = 0x02;
            memcpy(&msg[2], &addr, 4);
            set_pending(msg, sizeof msg);
            step = 2U;
        } else if (step == 2U && rx[1] == 0x02 && rxn >= 6U && memcmp(&rx[2], &addr, 4) == 0) {
            set_pending(a5_03, sizeof a5_03);
            step = 3U;
        } else if (step == 3U && rx[1] == 0x03) {
            bond          = addr;
            new_bond_addr = addr;
            new_bond      = true;
            STATS.pairings++;
            set_addr(addr, TXPOW_LINK);
            return S_CONNECTED;
        }
    }
    if (req_pair) {
        return S_PAIR;
    }
    if (radio_stuck) {
        return S_END;
    }
    return bond != 0U ? S_SEARCH : S_NO_BOND;
}

static void run_session(void) {
    session_t s = bond != 0U ? S_SEARCH : S_NO_BOND;

    while (req_on && !radio_stuck) {
        if (req_pair) {
            s = S_PAIR;
        }
        switch (s) {
            case S_NO_BOND:
                s = run_no_bond();
                break;
            case S_SEARCH:
                s = run_search();
                break;
            case S_CONNECTED:
                s = run_connected();
                break;
            case S_PAIR:
                s = run_pair();
                break;
            default:
                s = bond != 0U ? S_SEARCH : S_NO_BOND;
                break;
        }
    }
}

static THD_WORKING_AREA(wa_link, 1024);

static THD_FUNCTION(link_thread, arg) {
    (void)arg;
    chRegSetThreadName("2p4g");
    while (true) {
        set_state(GMK68_LINK_OFF);
        while (!req_on) {
            (void)chEvtWaitAny(EVT_REQ);
        }
        set_state(GMK68_LINK_STARTING);
        queue_clear();
        if (!radio_init()) {
            set_state(GMK68_LINK_ERROR);
            wait_events(TIME_MS2I(2000), false);
            continue;
        }
        ing2p4g_set_irq_callback(ING2P4G_CB_EVENT, on_event);
        cfg = (ING2P4G_Config_t){
            .Mode          = MODE_MASTER,
            .AccAddr       = bond != 0U ? bond : PAIR_ADDR,
            .PHY           = LLE_PHY_1M,
            .Channel       = freqs[0],
            .TXPOW         = bond != 0U ? TXPOW_LINK : TXPOW_PAIR,
            .WhiteEn       = 1,
            .WhiteIdx      = 0,
            .CRCInit       = CRC_INIT,
            .TimeOut       = 60,
            .RxPktIntEn    = 0,
            .TxPktIntEn    = 0,
            .AccMatchIntEn = 0,
            .RxSyncWindow  = 0,
        };
        if (!radio_switch(true)) {
            set_state(GMK68_LINK_ERROR);
            wait_events(TIME_MS2I(2000), false);
            continue;
        }
        freq_idx    = 0U;
        radio_fails = 0U;
        radio_stuck = false;
        run_session();
        queue_clear();
        (void)radio_switch(false);
        if (radio_stuck) {
            STATS.restarts++;
            radio_stuck = false;
        } else {
            host_leds = 0U;
        }
    }
}

/*===========================================================================*/
/* Interface.                                                                */
/*===========================================================================*/

void gmk68_link_init(void) {
    if (link_tp != NULL) {
        return;
    }
    chBSemObjectInit(&ev_sem, true);
    link_tp = chThdCreateStatic(wa_link, sizeof(wa_link), NORMALPRIO + 1, link_thread, NULL);
}

void gmk68_link_enable(bool on) {
    if (req_on == on || link_tp == NULL) {
        return;
    }
    req_on = on;
    chEvtSignal(link_tp, EVT_REQ);
}

void gmk68_link_pair(void) {
    if (link_tp == NULL) {
        return;
    }
    req_pair = true;
    chEvtSignal(link_tp, EVT_REQ);
}

void gmk68_link_set_bond(uint32_t addr) {
    bond = addr;
    if (link_tp != NULL) {
        chEvtSignal(link_tp, EVT_REQ);
    }
}

bool gmk68_link_take_new_bond(uint32_t *addr) {
    if (!new_bond) {
        return false;
    }
    new_bond = false;
    *addr    = new_bond_addr;
    return true;
}

void gmk68_link_send(uint8_t type, const uint8_t *data, uint8_t len) {
    payload_t p;

    if (type < GMK68_LINK_KEYBOARD || type > GMK68_LINK_SYSTEM || len > MAX_PAYLOAD - 2U || link_tp == NULL) {
        return;
    }
    p.data[0] = 0xa0;
    p.data[1] = type;
    memcpy(&p.data[2], data, len);
    p.len = (uint8_t)(len + 2U);

    chSysLock();
    /* The keyboard report types replace each other in the cache. */
    if (type == GMK68_LINK_KEYBOARD || type == GMK68_LINK_NKRO) {
        last_report[GMK68_LINK_KEYBOARD - GMK68_LINK_KEYBOARD].len = 0U;
        last_report[GMK68_LINK_NKRO - GMK68_LINK_KEYBOARD].len     = 0U;
    }
    last_report[type - GMK68_LINK_KEYBOARD] = p;
    if (type == GMK68_LINK_MOUSE) {
        /* Keep the buttons only: movement isn't state. */
        memset(&last_report[type - GMK68_LINK_KEYBOARD].data[3], 0, p.len - 3U);
    }
    if (state == GMK68_LINK_CONNECTED) {
        if (q_count < QUEUE_LEN) {
            queue[(q_head + q_count) % QUEUE_LEN] = p;
            q_count++;
        } else {
            STATS.dropped++;
        }
    }
    chSysUnlock();
    chEvtSignal(link_tp, EVT_DATA);
}

uint8_t gmk68_link_leds(void) {
    return host_leds;
}

gmk68_link_state_t gmk68_link_state(void) {
    return (gmk68_link_state_t)state;
}
