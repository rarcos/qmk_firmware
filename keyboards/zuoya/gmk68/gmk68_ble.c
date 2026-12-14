// Copyright 2026 Ricardo Arcos
// SPDX-License-Identifier: GPL-2.0-or-later

/* Bluetooth LE HID keyboard on the BLE host in the INGCHIPS platform binary
 * (noos_mini v2.3.39), through its documented API (the SDK's headers in
 * lib/chibios-ing916). No closed library is involved.
 *
 * HID over GATT: GAP, Device Information and HID services; one report map
 * with QMK's keyboard (report ID 1, with the LED output report), mouse (2),
 * system control (3) and consumer control (4) reports, plus the boot
 * keyboard reports.
 *
 * Three slots, each its own device to the hosts: a static random address per
 * slot, and the slot's bond (one host). Selecting a slot advertises to its
 * host (not discoverable); pairing advertises to any host (discoverable) for
 * PAIR_TIMEOUT_MS under a new address (so the slot's old host doesn't
 * reconnect meanwhile), and the first host to bond becomes the slot's,
 * replacing the old one and keeping the new address; on a timeout the slot
 * goes back to its address and host. A slot without a host starts pairing
 * when selected. Other hosts are disconnected. One host may be on several
 * slots (slot_set_bond()).
 *
 * Pairing is LE Legacy "Just Works" with bonding: noos_mini has no LE Secure
 * Connections (its SM has no ECC support), and the keyboard has no display.
 * It protects the link once bonded, but someone recording the pairing itself
 * could work out the keys.
 *
 * Threads: the BLE host runs everything here on its own thread: GAP and SM
 * calls, events, and the key-value store holding the bonds. QMK's thread
 * only sets requests (req_*) and queues reports; reconcile() on the host
 * thread brings the state in line, run from events and from a runnable QMK
 * pushes every KICK_MS (also the clock for the timeouts). Bonds are saved to
 * EEPROM by QMK's thread, from the RAM copy the store works on. */

#include <string.h>

#include "ch.h"
#include "eeconfig.h"
#include "platform_api.h"
#include "att_db.h"
#include "att_db_util.h"
#include "bluetooth.h"
#include "btstack_event.h"
#include "btstack_defines.h"
#include "gap.h"
#include "kv_storage.h"
#include "l2cap.h"
#include "le_device_db.h"
#include "sm.h"
#include "gmk68_ble.h"
#include "gmk68_radio.h"

/* The device name, with the slot: "GMK68 BT-1" to "GMK68 BT-3". */
#ifndef GMK68_BLE_NAME
#    define GMK68_BLE_NAME "GMK68"
#endif
#define NAME_SUFFIX " BT-"
#define NAME_LEN (sizeof GMK68_BLE_NAME - 1U + sizeof NAME_SUFFIX - 1U + 1U)

#define PAIR_TIMEOUT_MS 60000U
#define FAST_ADV_MS 30000U      /* fast advertising after a disconnection */
#define RECONNECT_ADV_MS 60000U /* then slow, up to this; then until a key press */

/* HCI disconnection reasons: the host closed the link on purpose (it went to
 * sleep, turned Bluetooth off, shut down). */
#define HCI_REASON_REMOTE_USER 0x13U
#define HCI_REASON_REMOTE_LOW_RESOURCES 0x14U
#define HCI_REASON_REMOTE_POWER_OFF 0x15U
#define ADV_FAST 0x30U       /* 30 ms, in 0.625 ms */
#define ADV_SLOW 0x140U      /* 200 ms */
#define KICK_MS 200U
#define KV_SAVE_DELAY_MS 1000U
#define SECURE_TIMEOUT_MS 10000U /* a connection not encrypted by then is dropped */
#define ADV_DISABLE_WAIT_MS 300U /* if the controller's acknowledgement doesn't come */

/* Requested connection parameters: 15 ms, with a peripheral latency of 20
 * (the keyboard may skip up to 20 connection events while it has nothing to
 * send, which saves power; a key is still sent at the next event, and the
 * host's LED state may take up to 315 ms), 4 s supervision timeout. Within
 * Apple's accessory rules (interval min 15 ms, or min = max = 15 ms; latency
 * up to 30; interval x (latency + 1) up to 2 s; timeout over 3 times that).
 * The first build asked for 7.5-15 ms without latency. */
#ifndef GMK68_BLE_CONN_INTERVAL_MIN
#    define GMK68_BLE_CONN_INTERVAL_MIN 12U /* 1.25 ms units */
#endif
#ifndef GMK68_BLE_CONN_INTERVAL_MAX
#    define GMK68_BLE_CONN_INTERVAL_MAX 12U
#endif
#ifndef GMK68_BLE_CONN_LATENCY
#    define GMK68_BLE_CONN_LATENCY 20U
#endif
#ifndef GMK68_BLE_CONN_TIMEOUT
#    define GMK68_BLE_CONN_TIMEOUT 400U /* 10 ms units */
#endif
#define CONN_INTERVAL_MIN GMK68_BLE_CONN_INTERVAL_MIN
#define CONN_INTERVAL_MAX GMK68_BLE_CONN_INTERVAL_MAX
#define CONN_LATENCY GMK68_BLE_CONN_LATENCY
#define CONN_TIMEOUT GMK68_BLE_CONN_TIMEOUT

#define BATTERY_UNKNOWN 255U

#define HCI_OPCODE_RESET 0x0c03U
#define HCI_OPCODE_LE_SET_EXT_ADV_ENABLE 0x2039U

/* Report characteristics need an encrypted link (key size >= 7). */
#define ATT_ENCRYPTED (6U << 12)

#define QUEUE_LEN 32U
#define REPORT_MAX 8U
#define NUM_IDS 5U

typedef enum { ADV_NONE, ADV_PAIR, ADV_RECONNECT_FAST, ADV_RECONNECT_SLOW } adv_kind_t;

enum { HID_PROTO_BOOT = 0, HID_PROTO_REPORT = 1 };

/*===========================================================================*/
/* State.                                                                    */
/*===========================================================================*/

/* Persistent, loaded by gmk68_ble_init(). key[] is written by the host
 * thread, slot by QMK's. */
static gmk68_ble_store_t ble_store;
static gmk68_kv_item_t   kv_items[GMK68_KV_ITEMS];
static sm_persistent_t   persistent[GMK68_BLE_SLOTS];
static sm_persistent_t   pair_persistent; /* the address a slot pairs under */

/* Requests, set by QMK's thread. */
static volatile bool    req_on;
static volatile uint8_t req_slot;
static volatile uint8_t req_pair_seq, req_unpair_seq;

/* Host thread. */
static uint8_t          cur_slot;
static uint8_t          pair_seq_done, unpair_seq_done;
static bool             pairing;
static bool             auto_pair_done; /* this slot already paired once by itself */
static uint32_t         pair_since_ms;
static uint32_t         disconnected_ms;
static bool             wait_key; /* not advertising to the slot's host until a key press */
static volatile bool    req_wake; /* a key was pressed without a connection */
static volatile uint8_t req_sleep_seq;
static uint8_t          sleep_seq_done;
static volatile uint8_t battery_level = BATTERY_UNKNOWN;
static volatile bool    battery_dirty; /* to notify */
static adv_kind_t       adv_kind;
static volatile bool    adv_disabling;
static volatile systime_t adv_disable_time;
static const sm_persistent_t *identity; /* the one the SM has */
static bool             db_ok;
static volatile hci_con_handle_t conn = HCI_CON_HANDLE_INVALID;
static volatile bool    secure;
static bool             disconnecting;
static bool             params_requested;
static uint32_t         connected_ms;
static uint8_t          peer_addr[6]; /* the connected host's address, as in the event */
static uint8_t          resolved_addr[6];
static bool             resolved;
static uint8_t          conn_key;     /* the connected host's bond, from address resolution */
static uint8_t          conn_new_key; /* a bond the store got during this connection */
static bool             assign_pending;
static uint8_t          protocol_mode = HID_PROTO_REPORT;
static uint16_t         cccd[NUM_IDS];

/* Shared. */
static volatile bool              host_ready;
static volatile gmk68_ble_state_t state = GMK68_BLE_OFF;
static volatile uint8_t           host_leds;
static volatile bool              kick_pending, drain_pending;
static volatile bool              store_dirty, kv_dirty; /* store: addr[] and key[] */
static volatile systime_t         kv_dirty_time;
static systime_t                  last_kick;

/* GATT handles. */
static uint16_t h_name, h_pnp, h_protocol_mode, h_ctrl_point, h_kb_out, h_boot_out, h_boot_in, h_battery;
static uint16_t cccd_battery;
static uint16_t h_input[NUM_IDS]; /* value handles of the input reports, by report ID */

static uint32_t stats[GMK68_BLE_ST_COUNT];

static void reject(uint8_t why);

static uint32_t now_ms(void) {
    return (uint32_t)(platform_get_us_time() / 1000U);
}

/*===========================================================================*/
/* Key-value store (the host's bonds), in RAM, saved by QMK's thread.        */
/*===========================================================================*/

static void kv_mark_dirty(void) {
    kv_dirty_time = chVTGetSystemTimeX();
    kv_dirty      = true;
}

static gmk68_kv_item_t *kv_find(kvkey_t key) {
    for (unsigned i = 0U; i < GMK68_KV_ITEMS; i++) {
        if (kv_items[i].key == key) {
            return &kv_items[i];
        }
    }
    return NULL;
}

static void kv_impl_remove_all(void) {
    memset(kv_items, 0, sizeof kv_items);
    kv_mark_dirty();
}

static void kv_impl_remove(const kvkey_t key) {
    gmk68_kv_item_t *it = key != 0U ? kv_find(key) : NULL;

    if (it != NULL) {
        memset(it, 0, sizeof *it);
        kv_mark_dirty();
    }
}

static int kv_impl_put(const kvkey_t key, const uint8_t *data, int16_t len) {
    gmk68_kv_item_t *it;
    bool             created = false;

    if (key == 0U || len < 0 || len > (int16_t)GMK68_KV_VALUE_MAX) {
        return KV_ERR_OUT_OF_MEM;
    }
    it = kv_find(key);
    if (it == NULL) {
        it = kv_find(0U);
        if (it == NULL) {
            return KV_ERR_OUT_OF_MEM;
        }
        created = true;
    }
    memmove(it->data, data, (size_t)len);
    it->len = (uint8_t)len;
    it->key = key;
    kv_mark_dirty();
    stats[GMK68_BLE_ST_KV_PUTS]++;
    stats[GMK68_BLE_ST_LAST_PUT] = (uint32_t)key << 8 | (uint8_t)len;
    if (created && conn != HCI_CON_HANDLE_INVALID && key >= KV_HOST_KEY_START && key <= KV_HOST_KEY_END && len == (int16_t)sizeof(le_device_memory_db_t)) {
        conn_new_key = key;
    }
    return KV_OK;
}

static uint8_t *kv_impl_get(const kvkey_t key, int16_t *len) {
    gmk68_kv_item_t *it = key != 0U ? kv_find(key) : NULL;

    if (len != NULL) {
        *len = it != NULL ? (int16_t)it->len : 0;
    }
    return it != NULL ? it->data : NULL;
}

static void kv_impl_visit(f_kv_visitor visitor, void *user_data) {
    for (unsigned i = 0U; i < GMK68_KV_ITEMS; i++) {
        if (kv_items[i].key != 0U && visitor(kv_items[i].key, kv_items[i].data, kv_items[i].len, user_data) != KV_OK) {
            break;
        }
    }
}

static void kv_impl_modified(const kvkey_t key) {
    (void)key;
    kv_mark_dirty();
}

static const kv_backend_t kv_backend = {
    .kv_remove_all            = kv_impl_remove_all,
    .kv_remove                = kv_impl_remove,
    .kv_put                   = kv_impl_put,
    .kv_get                   = kv_impl_get,
    .kv_visit                 = kv_impl_visit,
    .kv_value_modified_of_key = kv_impl_modified,
};

/*===========================================================================*/
/* Slots and bonds (host thread).                                            */
/*===========================================================================*/

static bool key_used_by_other(uint8_t key, uint8_t slot) {
    for (uint8_t s = 0U; s < GMK68_BLE_SLOTS; s++) {
        if (s != slot && ble_store.key[s] == key) {
            return true;
        }
    }
    return false;
}

/* Removes the bonds no slot uses (left by failed pairings or replaced): the
 * host's entries in the store, a le_device_memory_db_t each. */
static void bonds_collect(void) {
    uint8_t  unused[GMK68_KV_ITEMS];
    unsigned n = 0U;

    for (unsigned i = 0U; i < GMK68_KV_ITEMS; i++) {
        uint8_t key = kv_items[i].key;
        if (key >= KV_HOST_KEY_START && key <= KV_HOST_KEY_END && kv_items[i].len == sizeof(le_device_memory_db_t) && !key_used_by_other(key, GMK68_BLE_SLOTS)) {
            unused[n++] = key;
        }
    }
    for (unsigned i = 0U; i < n; i++) {
        le_device_db_remove_key(unused[i]);
    }
}

/* The host's bond becomes the slot's. A host has one bond (pairing again
 * updates it), which other slots may share: the same host on two slots
 * (dual boot, say) is two devices to it, each with its own keys. The keyboard
 * derives the keys of LE Legacy pairing from its root keys and the values the
 * host sends when reconnecting, so the bond only identifies the host. */
static void slot_set_bond(uint8_t key) {
    ble_store.key[cur_slot] = key;
    /* The slot keeps the address it paired under. */
    memcpy(ble_store.addr[cur_slot], pair_persistent.identity_addr, 6U);
    memcpy(persistent[cur_slot].identity_addr, pair_persistent.identity_addr, 6U);
    store_dirty = true; /* the SM keeps pair_persistent until the next sm_config() */
    bonds_collect();
}

static bool addr_equal(const uint8_t *a, const uint8_t *b) {
    bool same = true, reversed = true;

    /* The event and the store may keep addresses in either byte order. */
    for (unsigned i = 0U; i < 6U; i++) {
        same     = same && a[i] == b[i];
        reversed = reversed && a[i] == b[5U - i];
    }
    return same || reversed;
}

static bool is_bond_key(int key) {
    const gmk68_kv_item_t *it = key >= KV_HOST_KEY_START && key <= KV_HOST_KEY_END ? kv_find((kvkey_t)key) : NULL;

    return it != NULL && it->len == sizeof(le_device_memory_db_t);
}

/* The connected host's bond: the SM's, else address resolution's, else one
 * the store got during this connection; 0 if none is known. */
static uint8_t host_key(void) {
    int key = conn != HCI_CON_HANDLE_INVALID ? sm_le_device_key(conn) : -1;

    stats[GMK68_BLE_ST_LAST_HOST_KEY] = (uint32_t)key;
    if (is_bond_key(key)) {
        return (uint8_t)key;
    }
    if (is_bond_key(conn_key)) {
        return conn_key;
    }
    return is_bond_key(conn_new_key) ? conn_new_key : 0U;
}

/* Whether the connected (and encrypted) host is the slot's. */
static bool host_is_slot(void) {
    uint8_t                      key = ble_store.key[cur_slot];
    const le_device_memory_db_t *rec;

    if (key == 0U) {
        return false;
    }
    if (host_key() == key) {
        return true;
    }
    rec = le_device_db_from_key(key);
    if (rec == NULL) {
        return false;
    }
    return addr_equal(rec->addr, peer_addr) || (resolved && addr_equal(rec->addr, resolved_addr));
}

/* The slot's new host. */
static void slot_assign_bond(void) {
    uint8_t key = host_key();

    if (key == 0U) {
        assign_pending = true; /* the bond may be stored after the event */
        return;
    }
    assign_pending = false;
    slot_set_bond(key);
}

static void random_bytes(uint8_t *p, unsigned n) {
    for (unsigned i = 0U; i < n; i++) {
        p[i] = (uint8_t)(platform_rand() ^ (int)(platform_get_us_time() >> (i & 7U)));
    }
}

static void random_static_addr(uint8_t *addr) {
    random_bytes(addr, 6U);
    addr[0] |= 0xc0U;
}

static void pairing_start(uint32_t t) {
    pair_persistent = persistent[cur_slot];
    random_static_addr(pair_persistent.identity_addr);
    pairing       = true;
    pair_since_ms = t;
}

/* The SM's identity (the address keys are distributed for): the slot's, or
 * the new one while pairing. Changed only without a connection. Returns true
 * once the SM has it. */
static bool apply_identity(void) {
    const sm_persistent_t *want = pairing ? &pair_persistent : &persistent[cur_slot];

    if (identity == want) {
        return true;
    }
    if (conn == HCI_CON_HANDLE_INVALID) {
        if (sm_config(1, IO_CAPABILITY_NO_INPUT_NO_OUTPUT, 1, want) == 0) {
            identity = want;
            return true;
        }
        stats[GMK68_BLE_ST_SM_CONFIG_FAILS]++;
    }
    return false;
}

/*===========================================================================*/
/* Advertising (host thread).                                                */
/*===========================================================================*/

static uint8_t adv_data[31], scan_data[31];
static uint8_t adv_len, scan_len;

static uint8_t ad_put(uint8_t *buf, uint8_t at, uint8_t type, const void *data, uint8_t len) {
    buf[at]     = (uint8_t)(len + 1U);
    buf[at + 1] = type;
    memcpy(&buf[at + 2], data, len);
    return (uint8_t)(at + 2U + len);
}

static uint8_t slot_name(uint8_t *buf) {
    static const char base[] = GMK68_BLE_NAME NAME_SUFFIX;

    memcpy(buf, base, sizeof base - 1U);
    buf[sizeof base - 1U] = (uint8_t)('1' + cur_slot);
    return (uint8_t)NAME_LEN;
}

static void adv_build(bool discoverable) {
    static const uint8_t appearance[2] = {0xc1, 0x03}; /* keyboard */
    static const uint8_t uuids[2]      = {0x12, 0x18}; /* HID */
    uint8_t              flags         = discoverable ? 0x06U : 0x04U;
    uint8_t              name[NAME_LEN];
    uint8_t              name_len      = slot_name(name);

    adv_len  = ad_put(adv_data, 0U, 0x01, &flags, 1U);
    adv_len  = ad_put(adv_data, adv_len, 0x19, appearance, 2U);
    adv_len  = ad_put(adv_data, adv_len, 0x03, uuids, 2U);
    adv_len  = ad_put(adv_data, adv_len, 0x09, name, name_len);
    scan_len = ad_put(scan_data, 0U, 0x09, name, name_len);
}

static const ext_adv_set_en_t adv_set[1] = {{.handle = 0, .duration = 0, .max_events = 0}};

static void adv_stop(void) {
    if (adv_kind != ADV_NONE) {
        adv_disable_time = chVTGetSystemTimeX();
        adv_disabling    = true;
        (void)gap_set_ext_adv_enable(0, 1, adv_set);
        adv_kind = ADV_NONE;
    }
}

static void adv_start(adv_kind_t kind) {
    uint32_t interval = kind == ADV_RECONNECT_SLOW ? ADV_SLOW : ADV_FAST;

    adv_build(kind == ADV_PAIR);
    (void)gap_set_adv_set_random_addr(0, identity->identity_addr);
    (void)gap_set_ext_adv_para(0, CONNECTABLE_ADV_BIT | SCANNABLE_ADV_BIT | LEGACY_PDU_BIT, interval, interval, PRIMARY_ADV_ALL_CHANNELS, BD_ADDR_TYPE_LE_RANDOM, BD_ADDR_TYPE_LE_PUBLIC, NULL, ADV_FILTER_ALLOW_ALL, 0, PHY_1M, 0, PHY_1M, 0, 0);
    (void)gap_set_ext_adv_data(0, adv_len, adv_data);
    (void)gap_set_ext_scan_response_data(0, scan_len, scan_data);
    (void)gap_set_ext_adv_enable(1, 1, adv_set);
    adv_kind = kind;
    stats[GMK68_BLE_ST_ADV_STARTS]++;
}

/*===========================================================================*/
/* Reports (QMK's thread queues, the host thread sends).                     */
/*===========================================================================*/

typedef struct {
    uint8_t id;
    uint8_t len;
    uint8_t data[REPORT_MAX];
} report_t;

static report_t q[QUEUE_LEN];
static unsigned q_head, q_count;
static report_t last_report[NUM_IDS];

static void queue_last_reports(void) {
    q_count = 0U;
    for (unsigned id = 1U; id < NUM_IDS; id++) {
        if (last_report[id].len != 0U) {
            q[(q_head + q_count) % QUEUE_LEN] = last_report[id];
            q_count++;
        }
    }
}

static void drain(void) {
    report_t r;
    uint16_t h;

    if (conn == HCI_CON_HANDLE_INVALID || !secure) {
        return;
    }
    if (battery_dirty && battery_level != BATTERY_UNKNOWN) {
        uint8_t v = battery_level;

        if (!att_server_can_send_packet_now(conn)) {
            att_server_request_can_send_now_event(conn);
            return;
        }
        battery_dirty = false;
        (void)att_server_notify(conn, h_battery, &v, 1U);
    }
    while (true) {
        chSysLock();
        if (q_count == 0U) {
            chSysUnlock();
            break;
        }
        r = q[q_head];
        chSysUnlock();
        if (!att_server_can_send_packet_now(conn)) {
            att_server_request_can_send_now_event(conn);
            break;
        }
        if (protocol_mode == HID_PROTO_BOOT) {
            h = r.id == GMK68_BLE_KEYBOARD ? h_boot_in : 0U;
        } else {
            h = h_input[r.id];
        }
        if (h != 0U) {
            (void)att_server_notify(conn, h, r.data, r.len);
        }
        chSysLock();
        q_head = (q_head + 1U) % QUEUE_LEN;
        q_count--;
        chSysUnlock();
    }
}

static void run_drain(void *data, uint16_t value) {
    (void)data;
    (void)value;
    drain_pending = false;
    drain();
}

/*===========================================================================*/
/* GATT database.                                                            */
/*===========================================================================*/

/* QMK's keyboard and shared reports, as in tmk_core/protocol/usb_descriptor.c. */
static const uint8_t report_map[] = {
    /* Keyboard, report ID 1 */
    0x05, 0x01, 0x09, 0x06, 0xa1, 0x01, 0x85, GMK68_BLE_KEYBOARD,
    0x05, 0x07, 0x19, 0xe0, 0x29, 0xe7, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x08, 0x81, 0x02,
    0x95, 0x01, 0x75, 0x08, 0x81, 0x01,
    0x05, 0x08, 0x19, 0x01, 0x29, 0x05, 0x95, 0x05, 0x75, 0x01, 0x91, 0x02,
    0x95, 0x01, 0x75, 0x03, 0x91, 0x01,
    0x05, 0x07, 0x19, 0x00, 0x29, 0xff, 0x15, 0x00, 0x26, 0xff, 0x00, 0x95, 0x06, 0x75, 0x08, 0x81, 0x00,
    0xc0,
    /* Mouse, report ID 2 */
    0x05, 0x01, 0x09, 0x02, 0xa1, 0x01, 0x85, GMK68_BLE_MOUSE, 0x09, 0x01, 0xa1, 0x00,
    0x05, 0x09, 0x19, 0x01, 0x29, 0x08, 0x15, 0x00, 0x25, 0x01, 0x95, 0x08, 0x75, 0x01, 0x81, 0x02,
    0x05, 0x01, 0x09, 0x30, 0x09, 0x31, 0x15, 0x81, 0x25, 0x7f, 0x95, 0x02, 0x75, 0x08, 0x81, 0x06,
    0x09, 0x38, 0x15, 0x81, 0x25, 0x7f, 0x95, 0x01, 0x75, 0x08, 0x81, 0x06,
    0x05, 0x0c, 0x0a, 0x38, 0x02, 0x15, 0x81, 0x25, 0x7f, 0x95, 0x01, 0x75, 0x08, 0x81, 0x06,
    0xc0, 0xc0,
    /* System control, report ID 3 */
    0x05, 0x01, 0x09, 0x80, 0xa1, 0x01, 0x85, GMK68_BLE_SYSTEM,
    0x19, 0x01, 0x2a, 0xb7, 0x00, 0x15, 0x01, 0x26, 0xb7, 0x00, 0x95, 0x01, 0x75, 0x10, 0x81, 0x00,
    0xc0,
    /* Consumer control, report ID 4 */
    0x05, 0x0c, 0x09, 0x01, 0xa1, 0x01, 0x85, GMK68_BLE_CONSUMER,
    0x19, 0x01, 0x2a, 0xa0, 0x02, 0x15, 0x01, 0x26, 0xa0, 0x02, 0x95, 0x01, 0x75, 0x10, 0x81, 0x00,
    0xc0,
};

static uint8_t att_db_storage[1024];

static const uint8_t pnp_id[7] = {0x02, 0xb0, 0x36, 0x57, 0x30, 0x01, 0x00}; /* USB VID 36b0, PID 3057 */

static uint16_t add_report(uint8_t id, uint8_t type, uint16_t props, uint8_t len) {
    static const uint8_t zero[REPORT_MAX] = {0};
    uint8_t              ref[2]           = {id, type};
    uint16_t             h;

    h = att_db_util_add_characteristic_uuid16(0x2a4d, props | ATT_ENCRYPTED, zero, len);
    (void)att_db_util_add_descriptor_uuid16(0x2908, ATT_PROPERTY_READ, ref, sizeof ref);
    return h;
}

static bool build_db(void) {
    static const uint8_t appearance[2] = {0xc1, 0x03};
    static const uint8_t ppcp[8]       = {CONN_INTERVAL_MIN, 0, CONN_INTERVAL_MAX, 0, CONN_LATENCY, 0, CONN_TIMEOUT & 0xff, CONN_TIMEOUT >> 8};
    static const char    manufacturer[] = "Zuoya";
    static const uint8_t hid_info[4]   = {0x11, 0x01, 0x00, 0x02};                   /* HID 1.11, normally connectable */
    static const uint8_t zero[REPORT_MAX] = {0};
    const uint16_t       notify = ATT_PROPERTY_READ | ATT_PROPERTY_NOTIFY;
    const uint16_t       out    = ATT_PROPERTY_READ | ATT_PROPERTY_WRITE | ATT_PROPERTY_WRITE_WITHOUT_RESPONSE | ATT_PROPERTY_DYNAMIC;

    att_db_util_init(att_db_storage, (int16_t)sizeof att_db_storage);

    att_db_util_add_service_uuid16(0x1800);
    h_name = att_db_util_add_characteristic_uuid16(0x2a00, ATT_PROPERTY_READ | ATT_PROPERTY_DYNAMIC, (const uint8_t *)(GMK68_BLE_NAME NAME_SUFFIX "1"), (uint16_t)NAME_LEN);
    (void)att_db_util_add_characteristic_uuid16(0x2a01, ATT_PROPERTY_READ, appearance, sizeof appearance);
    (void)att_db_util_add_characteristic_uuid16(0x2a04, ATT_PROPERTY_READ, ppcp, sizeof ppcp);

    att_db_util_add_service_uuid16(0x180a);
    (void)att_db_util_add_characteristic_uuid16(0x2a29, ATT_PROPERTY_READ, (const uint8_t *)manufacturer, (uint16_t)(sizeof manufacturer - 1U));
    h_pnp = att_db_util_add_characteristic_uuid16(0x2a50, ATT_PROPERTY_READ | ATT_PROPERTY_DYNAMIC, pnp_id, sizeof pnp_id);

    att_db_util_add_service_uuid16(0x1812);
    (void)att_db_util_add_characteristic_uuid16(0x2a4a, ATT_PROPERTY_READ, hid_info, sizeof hid_info);
    (void)att_db_util_add_characteristic_uuid16(0x2a4b, ATT_PROPERTY_READ, report_map, sizeof report_map);
    h_ctrl_point    = att_db_util_add_characteristic_uuid16(0x2a4c, ATT_PROPERTY_WRITE_WITHOUT_RESPONSE | ATT_PROPERTY_DYNAMIC, zero, 1U);
    h_protocol_mode = att_db_util_add_characteristic_uuid16(0x2a4e, ATT_PROPERTY_READ | ATT_PROPERTY_WRITE_WITHOUT_RESPONSE | ATT_PROPERTY_DYNAMIC, zero, 1U);

    h_input[GMK68_BLE_KEYBOARD] = add_report(GMK68_BLE_KEYBOARD, 1U, notify, 8U);
    h_kb_out                    = add_report(GMK68_BLE_KEYBOARD, 2U, out, 1U);
    h_input[GMK68_BLE_MOUSE]    = add_report(GMK68_BLE_MOUSE, 1U, notify, 5U);
    h_input[GMK68_BLE_SYSTEM]   = add_report(GMK68_BLE_SYSTEM, 1U, notify, 2U);
    h_input[GMK68_BLE_CONSUMER] = add_report(GMK68_BLE_CONSUMER, 1U, notify, 2U);

    h_boot_in  = att_db_util_add_characteristic_uuid16(0x2a22, notify | ATT_ENCRYPTED, zero, 8U);
    h_boot_out = att_db_util_add_characteristic_uuid16(0x2a32, out | ATT_ENCRYPTED, zero, 1U);

    /* Battery: level, read and notify. Last, so that the handles before it
     * stay as the first builds had them. */
    att_db_util_add_service_uuid16(0x180f);
    h_battery = att_db_util_add_characteristic_uuid16(0x2a19, ATT_PROPERTY_READ | ATT_PROPERTY_NOTIFY | ATT_PROPERTY_DYNAMIC, zero, 1U);

    for (unsigned id = 1U; id < NUM_IDS; id++) {
        if (h_input[id] == 0xffffU) {
            return false;
        }
    }
    return h_boot_in != 0xffffU && h_boot_out != 0xffffU && h_battery != 0xffffU;
}

/* Which input report a CCCD (value handle + 1) belongs to; 0 for boot. */
static int cccd_index(uint16_t handle) {
    for (unsigned id = 1U; id < NUM_IDS; id++) {
        if (handle == h_input[id] + 1U) {
            return (int)id;
        }
    }
    return handle == h_boot_in + 1U ? 0 : -1;
}

static uint16_t att_read(hci_con_handle_t con_handle, uint16_t handle, uint16_t offset, uint8_t *buffer, uint16_t buffer_size) {
    uint8_t  v[NAME_LEN > sizeof pnp_id ? NAME_LEN : sizeof pnp_id];
    int      i;
    uint16_t n = 1U;

    (void)con_handle;
    if (handle == h_battery) {
        v[0] = battery_level == BATTERY_UNKNOWN ? 100U : battery_level;
    } else if (handle == h_battery + 1U) {
        v[0] = (uint8_t)(cccd_battery & 0xffU);
        v[1] = (uint8_t)(cccd_battery >> 8);
        n    = 2U;
    } else if (handle == h_name) {
        n = slot_name(v);
    } else if (handle == h_pnp) {
        memcpy(v, pnp_id, sizeof pnp_id);
        n = sizeof pnp_id;
    } else if (handle == h_protocol_mode) {
        v[0] = protocol_mode;
    } else if (handle == h_kb_out || handle == h_boot_out) {
        v[0] = host_leds;
    } else if ((i = cccd_index(handle)) >= 0) {
        v[0] = (uint8_t)(cccd[i] & 0xffU);
        v[1] = (uint8_t)(cccd[i] >> 8);
        n    = 2U;
    } else {
        stats[GMK68_BLE_ST_ATT_READS_OTHER]++;
        stats[GMK68_BLE_ST_LAST_ATT_READ_OTHER] = handle;
        return 0U;
    }
    if (offset > n) {
        return 0U;
    }
    if (buffer == NULL) {
        return (uint16_t)(n - offset);
    }
    n = (uint16_t)(n - offset);
    if (n > buffer_size) {
        n = buffer_size;
    }
    memcpy(buffer, &v[offset], n);
    return n;
}

static int att_write(hci_con_handle_t con_handle, uint16_t handle, uint16_t transaction_mode, uint16_t offset, const uint8_t *buffer, uint16_t buffer_size) {
    int i;

    (void)con_handle;
    (void)offset;
    if (transaction_mode != ATT_TRANSACTION_MODE_NONE || buffer_size == 0U) {
        return 0;
    }
    if (handle == h_protocol_mode) {
        protocol_mode = buffer[0] == HID_PROTO_BOOT ? HID_PROTO_BOOT : HID_PROTO_REPORT;
    } else if (handle == h_kb_out || handle == h_boot_out) {
        host_leds = buffer[0];
    } else if ((i = cccd_index(handle)) >= 0 && buffer_size >= 2U) {
        cccd[i] = (uint16_t)(buffer[0] | (buffer[1] << 8));
    } else if (handle == h_battery + 1U && buffer_size >= 2U) {
        cccd_battery = (uint16_t)(buffer[0] | (buffer[1] << 8));
    }
    /* h_ctrl_point: suspend / exit suspend, nothing to do. */
    return 0;
}

/*===========================================================================*/
/* Bringing the state in line with the requests (host thread).               */
/*===========================================================================*/

static void disconnect(void) {
    if (conn != HCI_CON_HANDLE_INVALID && !disconnecting) {
        disconnecting = true;
        (void)gap_disconnect(conn);
    }
}

static void reject(uint8_t why) {
    if (conn != HCI_CON_HANDLE_INVALID && !disconnecting) {
        stats[GMK68_BLE_ST_REJECTS]++;
        stats[GMK68_BLE_ST_LAST_REJECT] = why;
    }
    disconnect();
}

static bool was_on; /* req_on as reconcile() last acted on it */

static void reconcile(void) {
    uint32_t    t = now_ms();
    adv_kind_t  want;
    bool        bonded;

    if (!host_ready) {
        state = req_on ? GMK68_BLE_STARTING : GMK68_BLE_OFF;
        return;
    }
    if (!db_ok) {
        state = GMK68_BLE_ERROR;
        return;
    }
    if (assign_pending && conn != HCI_CON_HANDLE_INVALID) {
        slot_assign_bond();
    }
    if (conn != HCI_CON_HANDLE_INVALID && !secure && !pairing && !disconnecting && t - connected_ms >= SECURE_TIMEOUT_MS) {
        reject(GMK68_BLE_REJECT_TIMEOUT);
    }
    if (req_sleep_seq != sleep_seq_done) {
        sleep_seq_done = req_sleep_seq;
        req_wake       = false;
        wait_key       = true; /* back on a key press */
        pairing        = false;
        adv_stop();
        disconnect();
    }
    if ((req_on && !was_on) || req_wake) {
        req_wake        = false;
        wait_key        = false;
        disconnected_ms = t; /* advertise fast first */
    }
    was_on = req_on;
    if (req_slot != cur_slot && req_slot < GMK68_BLE_SLOTS) {
        if (conn != HCI_CON_HANDLE_INVALID) {
            disconnect();
            return; /* again on the disconnection */
        }
        adv_stop();
        cur_slot        = req_slot;
        pairing         = false;
        auto_pair_done  = false;
        wait_key        = false;
        disconnected_ms = t;
    }
    if (req_unpair_seq != unpair_seq_done) {
        unpair_seq_done          = req_unpair_seq;
        ble_store.key[cur_slot]  = 0U;
        store_dirty              = true;
        auto_pair_done           = true; /* forgetting doesn't start pairing */
        pairing                  = false;
        bonds_collect();
        adv_stop();
        disconnect();
    }
    if (req_pair_seq != pair_seq_done) {
        pair_seq_done = req_pair_seq;
        pairing_start(t);
        adv_stop();
        disconnect();
    }
    if (!req_on) {
        pairing        = false;
        auto_pair_done = false;
        adv_stop();
        disconnect();
        state = GMK68_BLE_OFF;
        return;
    }
    bonded = ble_store.key[cur_slot] != 0U;
    if (!bonded && !pairing && !auto_pair_done && conn == HCI_CON_HANDLE_INVALID) {
        pairing_start(t); /* an empty slot pairs when selected */
        auto_pair_done = true;
    }
    if (pairing && t - pair_since_ms >= PAIR_TIMEOUT_MS) {
        pairing         = false;
        wait_key        = false;
        disconnected_ms = t; /* back to the slot's host */
        adv_stop();
        if (!secure) {
            disconnect();
        }
    }
    if (conn != HCI_CON_HANDLE_INVALID) {
        state = secure ? GMK68_BLE_CONNECTED : pairing ? GMK68_BLE_PAIRING : GMK68_BLE_RECONNECTING;
        return;
    }
    if (pairing) {
        want = ADV_PAIR;
    } else if (bonded) {
        /* Not for ever: a host that went to sleep would wake up to it (and
         * the battery would run down). A key press advertises again: that
         * also wakes a sleeping host that lets the keyboard wake it. */
        if (t - disconnected_ms >= RECONNECT_ADV_MS) {
            wait_key = true;
        }
        want = wait_key ? ADV_NONE : t - disconnected_ms < FAST_ADV_MS ? ADV_RECONNECT_FAST : ADV_RECONNECT_SLOW;
    } else {
        want = ADV_NONE;
    }
    if (want != adv_kind) {
        adv_stop();
        if (want != ADV_NONE && apply_identity()) {
            adv_start(want);
        }
    }
    state = pairing ? GMK68_BLE_PAIRING : !bonded ? GMK68_BLE_NO_BOND : wait_key ? GMK68_BLE_WAITING : GMK68_BLE_RECONNECTING;
}

static void run_reconcile(void *data, uint16_t value) {
    (void)data;
    (void)value;
    kick_pending = false;
    reconcile();
}

/* The link is encrypted with the slot's host. */
static void on_secure(void) {
    secure        = true;
    battery_dirty = true;
    if (!params_requested) {
        params_requested = true;
        (void)l2cap_request_connection_parameter_update(conn, CONN_INTERVAL_MIN, CONN_INTERVAL_MAX, CONN_LATENCY, CONN_TIMEOUT);
    }
    chSysLock();
    queue_last_reports(); /* the host may hold keys released meanwhile */
    chSysUnlock();
    reconcile();
    drain();
}

/*===========================================================================*/
/* Events (host thread).                                                     */
/*===========================================================================*/

static void on_connected(const le_meta_event_enh_create_conn_complete_t *c) {
    if (c->status != 0U) {
        adv_kind = ADV_NONE;
        reconcile();
        return;
    }
    if (c->role != 1U) {
        return;
    }
    adv_kind         = ADV_NONE; /* the controller stops advertising */
    conn             = c->handle;
    secure           = false;
    disconnecting    = false;
    params_requested = false;
    conn_key         = 0U;
    conn_new_key     = 0U;
    resolved         = false;
    connected_ms     = now_ms();
    memcpy(peer_addr, c->peer_addr, 6U);
    stats[GMK68_BLE_ST_CONNECTS]++;
    protocol_mode    = HID_PROTO_REPORT;
    memset(cccd, 0, sizeof cccd);
    cccd_battery = 0U;
    att_set_db(conn, att_db_util_get_address());
    if (!req_on || req_slot != cur_slot) {
        reject(GMK68_BLE_REJECT_SLOT);
    }
    reconcile();
}

static void hci_handler(uint8_t packet_type, uint16_t channel, const uint8_t *packet, uint16_t size) {
    (void)channel;
    (void)size;
    if (packet_type != HCI_EVENT_PACKET) {
        return;
    }
    switch (hci_event_packet_get_type(packet)) {
        case BTSTACK_EVENT_STATE:
            if (btstack_event_state_get_state(packet) == HCI_STATE_WORKING) {
                adv_kind   = ADV_NONE;
                host_ready = true;
                gmk68_radio_set_ready();
                reconcile();
            }
            break;
        case HCI_EVENT_COMMAND_COMPLETE:
            switch (hci_event_command_complete_get_command_opcode(packet)) {
                case HCI_OPCODE_RESET: /* after 2.4 GHz: connections and advertising are gone */
                    identity      = NULL; /* set it again, in case */
                    adv_kind      = ADV_NONE;
                    adv_disabling = false;
                    conn          = HCI_CON_HANDLE_INVALID;
                    secure        = false;
                    host_ready    = true;
                    reconcile();
                    break;
                case HCI_OPCODE_LE_SET_EXT_ADV_ENABLE:
                    if (adv_kind == ADV_NONE) {
                        adv_disabling = false;
                    }
                    break;
                default:
                    break;
            }
            break;
        case HCI_EVENT_LE_META:
            switch (hci_event_le_meta_get_subevent_code(packet)) {
                case HCI_SUBEVENT_LE_ENHANCED_CONNECTION_COMPLETE:
                case HCI_SUBEVENT_LE_ENHANCED_CONNECTION_COMPLETE_V2:
                    on_connected(decode_hci_le_meta_event(packet, le_meta_event_enh_create_conn_complete_t));
                    break;
                default:
                    break;
            }
            break;
        case HCI_EVENT_DISCONNECTION_COMPLETE:
            if (decode_hci_event(packet, event_disconn_complete_t)->conn_handle == conn) {
                stats[GMK68_BLE_ST_DISCONNECTS]++;
                stats[GMK68_BLE_ST_LAST_DISC_REASON] = decode_hci_event(packet, event_disconn_complete_t)->reason;
                conn            = HCI_CON_HANDLE_INVALID;
                secure          = false;
                disconnecting   = false;
                host_leds       = 0U;
                disconnected_ms = now_ms();
                switch (stats[GMK68_BLE_ST_LAST_DISC_REASON]) {
                    case HCI_REASON_REMOTE_USER:
                    case HCI_REASON_REMOTE_LOW_RESOURCES:
                    case HCI_REASON_REMOTE_POWER_OFF:
                        wait_key = true; /* the host left: back on a key press */
                        break;
                    default: /* lost (out of range), or closed by the keyboard */
                        break;
                }
                reconcile();
            }
            break;
        case ATT_EVENT_CAN_SEND_NOW:
            drain();
            break;
        default:
            break;
    }
}

static void sm_handler(uint8_t packet_type, uint16_t channel, const uint8_t *packet, uint16_t size) {
    hci_con_handle_t h;

    (void)channel;
    (void)size;
    if (packet_type != HCI_EVENT_PACKET) {
        return;
    }
    switch (hci_event_packet_get_type(packet)) {
        case SM_EVENT_JUST_WORKS_REQUEST:
            h = sm_event_just_works_request_get_handle(packet);
            if (pairing && h == conn) {
                sm_just_works_confirm(h);
            } else {
                sm_bonding_decline(h);
                reject(GMK68_BLE_REJECT_JUST_WORKS);
            }
            break;
        /* Which host it is gets decided once the link is encrypted (only a
         * bonded host can encrypt it without pairing). */
        case SM_EVENT_IDENTITY_RESOLVING_SUCCEEDED:
            if (sm_event_identity_resolving_succeeded_get_handle(packet) == conn) {
                uint16_t idx = sm_event_identity_resolving_succeeded_get_le_device_db_index(packet);

                conn_key = idx <= 0xffU ? (uint8_t)idx : 0U;
                sm_event_identity_resolving_succeeded_get_address(packet, resolved_addr);
                resolved = true;
                stats[GMK68_BLE_ST_RESOLVE_OK]++;
                stats[GMK68_BLE_ST_LAST_RESOLVE] = idx;
            }
            break;
        case SM_EVENT_IDENTITY_RESOLVING_FAILED:
            stats[GMK68_BLE_ST_RESOLVE_FAIL]++;
            break;
        case SM_EVENT_STATE_CHANGED: {
            const sm_event_state_changed_t *e = decode_hci_event(packet, sm_event_state_changed_t);

            if (e->conn_handle != conn) {
                break;
            }
            switch (e->reason) {
                case SM_STARTED:
                    break;
                case SM_FINAL_PAIRED:
                    stats[GMK68_BLE_ST_PAIRED]++;
                    if (pairing) {
                        pairing = false;
                        slot_assign_bond();
                        on_secure();
                    } else {
                        reject(GMK68_BLE_REJECT_PAIRED);
                    }
                    break;
                case SM_FINAL_REESTABLISHED:
                    stats[GMK68_BLE_ST_REESTABLISHED]++;
                    if (pairing) {
                        reject(GMK68_BLE_REJECT_REEST_PAIRING); /* nobody knows the pairing address yet */
                    } else if (host_is_slot()) {
                        on_secure();
                    } else {
                        reject(GMK68_BLE_REJECT_OTHER_HOST);
                    }
                    break;
                default: /* failed */
                    stats[GMK68_BLE_ST_SM_FAILS]++;
                    stats[GMK68_BLE_ST_LAST_SM_FAIL] = e->reason;
                    if (!secure) {
                        reject(GMK68_BLE_REJECT_SM_FAILED);
                    }
                    break;
            }
            break;
        }
        default:
            break;
    }
}

static btstack_packet_callback_registration_t hci_reg = {.callback = hci_handler};
static btstack_packet_callback_registration_t sm_reg  = {.callback = sm_handler};

/* Called by the platform on the host thread as the host starts. */
static uint32_t profile_init(void *data, void *user_data) {
    (void)data;
    (void)user_data;
    db_ok = build_db();
    if (!db_ok) {
        return 0U;
    }
    sm_add_event_handler(&sm_reg);
    att_server_init(att_read, att_write);
    hci_add_event_handler(&hci_reg);
    att_server_register_packet_handler(hci_handler);
    sm_set_authentication_requirements(SM_AUTHREQ_BONDING);
    (void)apply_identity();
    return 0U;
}

/*===========================================================================*/
/* QMK's thread.                                                             */
/*===========================================================================*/

static void kick(void) {
    if (host_ready && !kick_pending) {
        kick_pending = true;
        if (btstack_push_user_runnable(run_reconcile, NULL, 0U) != 0U) {
            kick_pending = false;
        }
    }
    last_kick = chVTGetSystemTimeX();
}

void gmk68_ble_init(void) {
    eeconfig_read_kb_datablock(&ble_store, offsetof(gmk68_store_t, ble), sizeof ble_store);
    eeconfig_read_kb_datablock(kv_items, offsetof(gmk68_store_t, kv), sizeof kv_items);
    if (ble_store.valid != GMK68_BLE_STORE_VALID) {
        memset(&ble_store, 0, sizeof ble_store);
        random_bytes(ble_store.er, sizeof ble_store.er);
        random_bytes(ble_store.ir, sizeof ble_store.ir);
        for (unsigned s = 0U; s < GMK68_BLE_SLOTS; s++) {
            random_static_addr(ble_store.addr[s]);
        }
        ble_store.valid = GMK68_BLE_STORE_VALID;
        memset(kv_items, 0, sizeof kv_items);
        eeconfig_update_kb_datablock(&ble_store, offsetof(gmk68_store_t, ble), sizeof ble_store);
        eeconfig_update_kb_datablock(kv_items, offsetof(gmk68_store_t, kv), sizeof kv_items);
    }
    if (ble_store.slot >= GMK68_BLE_SLOTS) {
        ble_store.slot = 0U;
    }
    for (unsigned i = 0U; i < GMK68_KV_ITEMS; i++) {
        if (kv_items[i].len > GMK68_KV_VALUE_MAX) {
            memset(&kv_items[i], 0, sizeof kv_items[i]);
        }
    }
    for (unsigned s = 0U; s < GMK68_BLE_SLOTS; s++) {
        memcpy(persistent[s].er, ble_store.er, sizeof persistent[s].er);
        memcpy(persistent[s].ir, ble_store.ir, sizeof persistent[s].ir);
        memcpy(persistent[s].identity_addr, ble_store.addr[s], 6U);
        persistent[s].identity_addr_type = BD_ADDR_TYPE_LE_RANDOM;
    }
    req_slot = cur_slot = ble_store.slot;
    kv_init_backend(&kv_backend);
    platform_set_evt_callback(PLATFORM_CB_EVT_PROFILE_INIT, profile_init, NULL);
}

void gmk68_ble_task(void) {
    if (store_dirty) {
        store_dirty = false;
        eeconfig_update_kb_datablock(ble_store.addr, offsetof(gmk68_store_t, ble.addr), sizeof ble_store.addr);
        eeconfig_update_kb_datablock(ble_store.key, offsetof(gmk68_store_t, ble.key), sizeof ble_store.key);
    }
    if (kv_dirty && TIME_I2MS(chVTTimeElapsedSinceX(kv_dirty_time)) >= KV_SAVE_DELAY_MS) {
        kv_dirty = false;
        eeconfig_update_kb_datablock(kv_items, offsetof(gmk68_store_t, kv), sizeof kv_items);
    }
    if ((req_on || state != GMK68_BLE_OFF) && TIME_I2MS(chVTTimeElapsedSinceX(last_kick)) >= KICK_MS) {
        kick();
    }
}

void gmk68_ble_enable(bool on) {
    if (on && !gmk68_radio_start()) {
        state = GMK68_BLE_ERROR;
        return;
    }
    if (on != req_on) {
        req_on = on;
        if (on) {
            state = host_ready ? state : GMK68_BLE_STARTING;
        }
        kick();
    }
}

void gmk68_ble_select(uint8_t slot) {
    if (slot >= GMK68_BLE_SLOTS) {
        return;
    }
    req_slot = slot;
    if (ble_store.slot != slot) {
        ble_store.slot = slot;
        eeconfig_update_kb_datablock(&ble_store.slot, offsetof(gmk68_store_t, ble.slot), sizeof ble_store.slot);
    }
    kick();
}

void gmk68_ble_pair(void) {
    req_pair_seq++;
    kick();
}

void gmk68_ble_unpair(void) {
    req_unpair_seq++;
    kick();
}

uint8_t gmk68_ble_slot(void) {
    return req_slot;
}

bool gmk68_ble_bonded(uint8_t slot) {
    return slot < GMK68_BLE_SLOTS && ble_store.key[slot] != 0U;
}

gmk68_ble_state_t gmk68_ble_state(void) {
    return req_on ? state : GMK68_BLE_OFF;
}

bool gmk68_ble_idle(void) {
    bool disabling = adv_disabling && TIME_I2MS(chVTTimeElapsedSinceX(adv_disable_time)) < ADV_DISABLE_WAIT_MS;

    return !req_on && (!host_ready || (conn == HCI_CON_HANDLE_INVALID && adv_kind == ADV_NONE && !disabling));
}

bool gmk68_ble_quiet(void) {
    bool disabling = adv_disabling && TIME_I2MS(chVTTimeElapsedSinceX(adv_disable_time)) < ADV_DISABLE_WAIT_MS;

    if (!host_ready) {
        return !req_on; /* starting: not quiet until it has settled */
    }
    /* A request reconcile() hasn't acted on yet may start the radio. */
    if (req_on != was_on || req_wake || req_sleep_seq != sleep_seq_done || req_slot != cur_slot || req_pair_seq != pair_seq_done || req_unpair_seq != unpair_seq_done) {
        return false;
    }
    return conn == HCI_CON_HANDLE_INVALID && adv_kind == ADV_NONE && !disabling;
}

uint8_t gmk68_ble_leds(void) {
    return host_leds;
}

void gmk68_ble_send(uint8_t report_id, const uint8_t *data, uint8_t len) {
    report_t r;
    bool     kick_drain;

    if (report_id == 0U || report_id >= NUM_IDS || len > REPORT_MAX) {
        return;
    }
    r.id  = report_id;
    r.len = len;
    memcpy(r.data, data, len);
    chSysLock();
    last_report[report_id] = r;
    if (state == GMK68_BLE_CONNECTED) {
        if (q_count == QUEUE_LEN) {
            queue_last_reports(); /* too far behind: send only the current state */
        } else {
            q[(q_head + q_count) % QUEUE_LEN] = r;
            q_count++;
        }
    }
    if (state != GMK68_BLE_CONNECTED && !req_wake) {
        req_wake = true; /* advertise again (and wake the host, if it lets us) */
        kick();
    }
    kick_drain = state == GMK68_BLE_CONNECTED && !drain_pending;
    if (kick_drain) {
        drain_pending = true;
    }
    chSysUnlock();
    if (kick_drain && btstack_push_user_runnable(run_drain, NULL, 0U) != 0U) {
        drain_pending = false;
    }
}

uint32_t gmk68_ble_stat(uint8_t index) {
    uint32_t v = 0U;

    switch (index) {
        case GMK68_BLE_ST_SLOT_KEYS:
            return ble_store.key[0] | (uint32_t)ble_store.key[1] << 8 | (uint32_t)ble_store.key[2] << 16 | (uint32_t)cur_slot << 24;
        case GMK68_BLE_ST_KV_KEYS_0_3:
        case GMK68_BLE_ST_KV_KEYS_4_7:
            for (unsigned i = 0U; i < 4U; i++) {
                v |= (uint32_t)kv_items[(index == GMK68_BLE_ST_KV_KEYS_4_7 ? 4U : 0U) + i].key << (8U * i);
            }
            return v;
        case GMK68_BLE_ST_STATE:
            return gmk68_ble_state();
        default:
            return index < GMK68_BLE_ST_COUNT ? stats[index] : 0xffffffffU;
    }
}

void gmk68_ble_sleep(void) {
    req_sleep_seq++;
    kick();
}

void gmk68_ble_set_battery(uint8_t level) {
    bool kick_drain;

    if (level == battery_level) {
        return;
    }
    chSysLock();
    battery_level = level;
    battery_dirty = true;
    kick_drain    = state == GMK68_BLE_CONNECTED && !drain_pending;
    if (kick_drain) {
        drain_pending = true;
    }
    chSysUnlock();
    if (kick_drain && btstack_push_user_runnable(run_drain, NULL, 0U) != 0U) {
        drain_pending = false;
    }
}
