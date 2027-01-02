#include "app_link.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "host/ble_hs.h"
#include "host/util/util.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"
#include <stdatomic.h>
#include <string.h>

// The radio side of PROTOCOL.md. Compiled for the board but not yet run on one:
// the simulator has no radio.
static const char *TAG = "ble";
#define PHONES CONFIG_BT_NIMBLE_MAX_CONNECTIONS
#define STRANGER_MS 30000 // to pair or go away, so nobody can keep the phones out

static struct { atomic_int conn; atomic_bool known, in, listening; struct ble_npl_callout timer; } s_phone[PHONES];
static atomic_bool s_open; // pairing
static uint16_t s_out; // handle of the characteristic that notifies
static uint8_t s_addr_type;
void ble_store_config_init(void);
static void advertise(void);

#define UUID(n) BLE_UUID128_INIT(0x01, 0x00, 0x70, 0x1f, 0xd2, 0x10, 0x52, 0x9c, 0x7a, 0x4b, 0x0e, 0x5d, n, 0x00, 0x1c, 0x7a)
static const ble_uuid128_t k_service = UUID(1), k_in = UUID(2), k_out = UUID(3), k_block = UUID(4);

static int find(int conn)
{
    for (int i = 0; i < PHONES; i++) if (atomic_load(&s_phone[i].conn) == conn) return i;
    return -1;
}

static int on_write(uint16_t conn, uint16_t attr, struct ble_gatt_access_ctxt *c, void *arg)
{
    static uint8_t b[512];
    uint16_t n;
    (void)attr;
    int i = find(conn);
    if (i < 0 || !atomic_load(&s_phone[i].in)) return BLE_ATT_ERR_INSUFFICIENT_AUTHOR;
    if (c->op != BLE_GATT_ACCESS_OP_WRITE_CHR) return BLE_ATT_ERR_UNLIKELY;
    if (ble_hs_mbuf_to_flat(c->om, b, sizeof b, &n)) return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
    if (arg) link_block(conn, b, n);
    else link_message(conn, b, n);
    return 0;
}
static int on_nothing(uint16_t conn, uint16_t attr, struct ble_gatt_access_ctxt *c, void *arg)
{
    (void)conn; (void)attr; (void)c; (void)arg;
    return BLE_ATT_ERR_READ_NOT_PERMITTED;
}
static const struct ble_gatt_svc_def k_services[] = {
    {.type = BLE_GATT_SVC_TYPE_PRIMARY, .uuid = &k_service.u, .characteristics = (struct ble_gatt_chr_def[]){
        {.uuid = &k_in.u, .access_cb = on_write, .flags = BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_ENC},
        {.uuid = &k_out.u, .access_cb = on_nothing, .val_handle = &s_out, .flags = BLE_GATT_CHR_F_NOTIFY},
        {.uuid = &k_block.u, .access_cb = on_write, .arg = (void *)1, .flags = BLE_GATT_CHR_F_WRITE_NO_RSP | BLE_GATT_CHR_F_WRITE_ENC},
        {0}}},
    {0}};

static void stranger(struct ble_npl_event *ev)
{
    int i = (int)(intptr_t)ble_npl_event_get_arg(ev), conn = atomic_load(&s_phone[i].conn);
    if (conn >= 0 && !atomic_load(&s_phone[i].in)) ble_gap_terminate((uint16_t)conn, BLE_ERR_REM_USER_CONN_TERM);
}

// Comes when encryption was tried, before a new bond is stored and even if it then
// failed. So a bond in the store means a phone that says it was let in before; no
// bond means a new pairing. ENC_CHANGE, right after, tells whether it had the key.
static void judge(int i, uint16_t conn)
{
    struct ble_gap_conn_desc d;
    struct ble_store_value_sec v;
    if (ble_gap_conn_find(conn, &d)) return;
    struct ble_store_key_sec k = {.peer_addr = d.peer_id_addr};
    atomic_store(&s_phone[i].known, !ble_store_read_peer_sec(&k, &v) || atomic_load(&s_open));
}

static int on_gap(struct ble_gap_event *e, void *arg)
{
    struct ble_gap_conn_desc d;
    int i;
    (void)arg;
    switch (e->type) {
    case BLE_GAP_EVENT_CONNECT:
        if (!e->connect.status) {
            i = find(-1);
            if (i < 0) { ble_gap_terminate(e->connect.conn_handle, BLE_ERR_REM_USER_CONN_TERM); break; }
            atomic_store(&s_phone[i].known, false);
            atomic_store(&s_phone[i].in, false);
            atomic_store(&s_phone[i].listening, false);
            atomic_store(&s_phone[i].conn, e->connect.conn_handle);
            ble_npl_callout_reset(&s_phone[i].timer, ble_npl_time_ms_to_ticks32(STRANGER_MS));
        }
        advertise(); // the next phone
        break;
    case BLE_GAP_EVENT_DISCONNECT:
        i = find(e->disconnect.conn.conn_handle);
        if (i >= 0) {
            ble_npl_callout_stop(&s_phone[i].timer);
            if (atomic_exchange(&s_phone[i].in, false)) link_gone(e->disconnect.conn.conn_handle);
            atomic_store(&s_phone[i].conn, -1);
        }
        advertise();
        break;
    case BLE_GAP_EVENT_ADV_COMPLETE: advertise(); break;
    case BLE_GAP_EVENT_PARING_COMPLETE:
        i = find(e->pairing_complete.conn_handle);
        if (i >= 0 && !e->pairing_complete.status) judge(i, e->pairing_complete.conn_handle);
        break;
    case BLE_GAP_EVENT_ENC_CHANGE: // a new bond is stored by now
        i = find(e->enc_change.conn_handle);
        if (i < 0) break;
        atomic_store(&s_phone[i].in, false);
        if (e->enc_change.status || ble_gap_conn_find(e->enc_change.conn_handle, &d) || !d.sec_state.encrypted) break;
        atomic_store(&s_phone[i].in, atomic_load(&s_phone[i].known));
        if (!atomic_load(&s_phone[i].in)) {
            ESP_LOGW(TAG, "not paired: sent away"); // usually nothing was stored: see radio_pairing
            if (d.sec_state.bonded) ble_store_util_delete_peer(&d.peer_id_addr); // pairing closed halfway through
            ble_gap_terminate(e->enc_change.conn_handle, BLE_ERR_AUTH_FAIL);
            break;
        }
        ble_npl_callout_stop(&s_phone[i].timer);
        ble_gap_update_params(e->enc_change.conn_handle, &(struct ble_gap_upd_params){.itvl_min = 12, .itvl_max = 24, .supervision_timeout = 400});
        ble_gap_set_data_len(e->enc_change.conn_handle, 251, 2120);
        break;
    case BLE_GAP_EVENT_REPEAT_PAIRING: // a phone that forgot us, or somebody using its address
        if (!atomic_load(&s_open) || ble_gap_conn_find(e->repeat_pairing.conn_handle, &d)) return BLE_GAP_REPEAT_PAIRING_IGNORE;
        ble_store_util_delete_peer(&d.peer_id_addr);
        return BLE_GAP_REPEAT_PAIRING_RETRY;
    case BLE_GAP_EVENT_SUBSCRIBE:
        i = find(e->subscribe.conn_handle);
        if (i >= 0 && e->subscribe.attr_handle == s_out) atomic_store(&s_phone[i].listening, e->subscribe.cur_notify);
        break;
    default: break;
    }
    return 0;
}

static void advertise(void)
{
    if (ble_gap_adv_active() || find(-1) < 0) return;
    struct ble_hs_adv_fields f = {.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP, .uuids128 = &k_service, .num_uuids128 = 1, .uuids128_is_complete = 1};
    struct ble_hs_adv_fields r = {.name = (const uint8_t *)"LowDrift", .name_len = 8, .name_is_complete = 1};
    // 211.25 ms is one of the intervals Apple asks for
    struct ble_gap_adv_params p = {.conn_mode = BLE_GAP_CONN_MODE_UND, .disc_mode = BLE_GAP_DISC_MODE_GEN, .itvl_min = 338, .itvl_max = 338};
    int e = ble_gap_adv_set_fields(&f);
    if (!e) e = ble_gap_adv_rsp_set_fields(&r);
    if (!e) e = ble_gap_adv_start(s_addr_type, NULL, BLE_HS_FOREVER, &p, on_gap, NULL);
    if (e) ESP_LOGE(TAG, "cannot advertise: %d", e);
}
static void on_sync(void)
{
    ble_hs_util_ensure_addr(0);
    ble_hs_id_infer_auto(0, &s_addr_type);
    advertise();
}
static void host_task(void *arg) { (void)arg; nimble_port_run(); nimble_port_freertos_deinit(); }

// While pairing is closed the device refuses to bond, so a stranger cannot even
// overwrite the bond of a phone by claiming its address.
void radio_pairing(bool open)
{
    atomic_store(&s_open, open);
    ble_hs_cfg.sm_bonding = open;
}
bool radio_send(int phone, const uint8_t *m, size_t n)
{
    bool ok = true;
    for (int i = 0; i < PHONES; i++) {
        int conn = atomic_load(&s_phone[i].conn);
        if (conn < 0 || (phone != EVERY_PHONE && phone != conn)) continue;
        if (!atomic_load(&s_phone[i].in) || !atomic_load(&s_phone[i].listening)) continue;
        struct os_mbuf *om = ble_hs_mbuf_from_flat(m, (uint16_t)n);
        if (!om || ble_gatts_notify_custom((uint16_t)conn, s_out, om)) ok = false;
    }
    return ok;
}

void radio_init(void)
{
    ESP_ERROR_CHECK(nimble_port_init());
    for (int i = 0; i < PHONES; i++) {
        atomic_store(&s_phone[i].conn, -1);
        ble_npl_callout_init(&s_phone[i].timer, nimble_port_get_dflt_eventq(), stranger, (void *)(intptr_t)i);
    }
    ble_hs_cfg.sync_cb = on_sync;
    ble_hs_cfg.store_status_cb = ble_store_util_status_rr;
    ble_hs_cfg.sm_io_cap = BLE_SM_IO_CAP_NO_IO; // no screen to show a number on yet
    ble_hs_cfg.sm_sc = 1;
    ble_hs_cfg.sm_our_key_dist = ble_hs_cfg.sm_their_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_svc_gap_init();
    ble_svc_gatt_init();
    ESP_ERROR_CHECK(ble_gatts_count_cfg(k_services) || ble_gatts_add_svcs(k_services) ? ESP_FAIL : ESP_OK);
    ble_svc_gap_device_name_set("LowDrift");
    ble_store_config_init();
    nimble_port_freertos_init(host_task);
}
