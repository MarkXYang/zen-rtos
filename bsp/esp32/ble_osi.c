// ZenRTOS ESP-WROOM-32 (ESP32 Xtensa LX6) BLE 4.2 Controller OSI Adapter & VHCI Bridge (Phase 9)
// Bridges Espressif's libbtdm_app.a into ZenRTOS tasks, semaphores, mutexes, queues,
// shared wifi_heap, Xtensa Level-1 interrupts, and Wi-Fi/BLE coexistence — exposing the
// exact 7-function ble_drv_* HCI Command / Event / ACL pipe for the pure Zen-C ZenBLE Host Stack.

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdarg.h>
#include "rtos.h"

// ---------------------------------------------------------------------------
// External ZenRTOS, BSP & Wi-Fi OSI Helpers
// ---------------------------------------------------------------------------
extern void     bsp_uart_puts(const char *s);
extern int      snprintf(char *buf, size_t cap, const char *fmt, ...);
extern int      vsnprintf(char *buf, size_t cap, const char *fmt, va_list ap);
extern void    *wifi_heap_malloc(size_t size);
extern void    *wifi_heap_calloc(size_t nmemb, size_t size);
extern void     wifi_heap_free(void *ptr);
extern void     wifi_drv_read_mac(uint8_t mac_out[6]);
extern void    *memcpy(void *dst, const void *src, size_t n);
extern void    *memset(void *dst, int c, size_t n);
extern void     bsp_xtensa_set_isr(int32_t n, void *f, void *arg);
extern void     bsp_xtensa_ints_on(uint32_t mask);
extern void     bsp_esp32_bt_clock_enable(void);
extern void     bsp_esp32_bt_phy_enable(void);
extern volatile uint32_t g_isr_nest_depth;

// ESP32 Hardware RNG register
#define WDEV_RND_REG (*(volatile uint32_t *)0x3FF75144UL)

// ESP32 Mask ROM BTDM memory symbols (from esp32.rom.ld)
extern uint8_t  _data_start_btdm;
extern uint8_t  _data_end_btdm;
extern uint32_t _data_start_btdm_rom;

// ---------------------------------------------------------------------------
// ESP32 BTDM Controller ABI (ESP-IDF v5.3.2 / libbtdm_app.a)
// ---------------------------------------------------------------------------
#define BTDM_OSI_VERSION                0x00010005U
#define BTDM_OSI_MAGIC_VALUE            0xFADEBEADU
#define ESP_BT_CONTROLLER_CONFIG_MAGIC  0x20241015U

#define ESP_BT_MODE_BLE                 1U
#define BTDM_MODEM_SLEEP_MODE_NONE      0U

#define BTDM_CFG_SCAN_DUPLICATE_OPTIONS (1U << 3)
#define BTDM_CFG_SEND_ADV_RESERVED_SIZE (1U << 4)

typedef void (*xt_handler)(void *);
typedef void (*coex_func_cb_t)(uint32_t event, int sched_cnt);

struct osi_funcs_t {
    uint32_t _version;
    xt_handler (*_set_isr)(int n, xt_handler f, void *arg);
    void (*_ints_on)(unsigned int mask);
    void (*_interrupt_disable)(void);
    void (*_interrupt_restore)(void);
    void (*_task_yield)(void);
    void (*_task_yield_from_isr)(void);
    void *(*_semphr_create)(uint32_t max, uint32_t init);
    void (*_semphr_delete)(void *semphr);
    int32_t (*_semphr_take_from_isr)(void *semphr, void *hptw);
    int32_t (*_semphr_give_from_isr)(void *semphr, void *hptw);
    int32_t (*_semphr_take)(void *semphr, uint32_t block_time_ms);
    int32_t (*_semphr_give)(void *semphr);
    void *(*_mutex_create)(void);
    void (*_mutex_delete)(void *mutex);
    int32_t (*_mutex_lock)(void *mutex);
    int32_t (*_mutex_unlock)(void *mutex);
    void *(*_queue_create)(uint32_t queue_len, uint32_t item_size);
    void (*_queue_delete)(void *queue);
    int32_t (*_queue_send)(void *queue, void *item, uint32_t block_time_ms);
    int32_t (*_queue_send_from_isr)(void *queue, void *item, void *hptw);
    int32_t (*_queue_recv)(void *queue, void *item, uint32_t block_time_ms);
    int32_t (*_queue_recv_from_isr)(void *queue, void *item, void *hptw);
    int32_t (*_task_create)(void *task_func, const char *name, uint32_t stack_depth,
                            void *param, uint32_t prio, void *task_handle, uint32_t core_id);
    void (*_task_delete)(void *task_handle);
    bool (*_is_in_isr)(void);
    int (*_cause_sw_intr_to_core)(int core_id, int intr_no);
    void *(*_malloc)(size_t size);
    void *(*_malloc_internal)(size_t size);
    void (*_free)(void *p);
    int32_t (*_read_efuse_mac)(uint8_t mac[6]);
    void (*_srand)(unsigned int seed);
    int (*_rand)(void);
    uint32_t (*_btdm_lpcycles_2_us)(uint32_t cycles);
    uint32_t (*_btdm_us_2_lpcycles)(uint32_t us);
    bool (*_btdm_sleep_check_duration)(uint32_t *slot_cnt);
    void (*_btdm_sleep_enter_phase1)(uint32_t lpcycles);
    void (*_btdm_sleep_enter_phase2)(void);
    void (*_btdm_sleep_exit_phase1)(void);
    void (*_btdm_sleep_exit_phase2)(void);
    void (*_btdm_sleep_exit_phase3)(void);
    bool (*_coex_bt_wakeup_request)(void);
    void (*_coex_bt_wakeup_request_end)(void);
    int (*_coex_bt_request)(uint32_t event, uint32_t latency, uint32_t duration);
    int (*_coex_bt_release)(uint32_t event);
    int (*_coex_register_bt_cb)(coex_func_cb_t cb);
    uint32_t (*_coex_bb_reset_lock)(void);
    void (*_coex_bb_reset_unlock)(uint32_t restore);
    int (*_coex_schm_register_btdm_callback)(void *callback);
    void (*_coex_schm_status_bit_clear)(uint32_t type, uint32_t status);
    void (*_coex_schm_status_bit_set)(uint32_t type, uint32_t status);
    uint32_t (*_coex_schm_interval_get)(void);
    uint8_t (*_coex_schm_curr_period_get)(void);
    void *(*_coex_schm_curr_phase_get)(void);
    int (*_coex_wifi_channel_get)(uint8_t *primary, uint8_t *secondary);
    int (*_coex_register_wifi_channel_change_callback)(void *cb);
    xt_handler (*_set_isr_l3)(int n, xt_handler f, void *arg);
    void (*_interrupt_l3_disable)(void);
    void (*_interrupt_l3_restore)(void);
    void *(*_customer_queue_create)(uint32_t queue_len, uint32_t item_size);
    int (*_coex_version_get)(unsigned int *major, unsigned int *minor, unsigned int *patch);
    void (*_patch_apply)(void);
    uint32_t _magic;
};

typedef struct {
    uint16_t controller_task_stack_size;
    uint8_t  controller_task_prio;
    uint8_t  hci_uart_no;
    uint32_t hci_uart_baudrate;
    uint8_t  scan_duplicate_mode;
    uint8_t  scan_duplicate_type;
    uint16_t normal_adv_size;
    uint16_t mesh_adv_size;
    uint16_t send_adv_reserved_size;
    uint32_t controller_debug_flag;
    uint8_t  mode;
    uint8_t  ble_max_conn;
    uint8_t  bt_max_acl_conn;
    uint8_t  bt_sco_datapath;
    bool     auto_latency;
    bool     bt_legacy_auth_vs_evt;
    uint8_t  bt_max_sync_conn;
    uint8_t  ble_sca;
    uint8_t  pcm_role;
    uint8_t  pcm_polar;
    uint8_t  pcm_fsyncshp;
    bool     hli;
    uint16_t dup_list_refresh_period;
    bool     ble_scan_backoff;
    uint8_t  ble_llcp_disc_flag;
    bool     ble_aa_check;
    uint32_t magic;
} esp_bt_controller_config_t;

typedef struct {
    void (*notify_host_send_available)(void);
    int  (*notify_host_recv)(uint8_t *data, uint16_t len);
} esp_vhci_host_callback_t;

// External symbols provided by libbtdm_app.a
extern int         btdm_osi_funcs_register(void *osi_funcs);
extern int         btdm_controller_init(uint32_t config_mask, esp_bt_controller_config_t *config_opts);
extern int         btdm_controller_enable(uint8_t mode);
extern void        btdm_controller_set_sleep_mode(uint8_t mode);
extern bool        btdm_lpclk_select_src(uint32_t sel);
extern bool        btdm_lpclk_set_div(uint32_t div);
extern void        btdm_rf_bb_init_phase2(void);
extern const char *btdm_controller_get_compile_version(void);
extern void        sdk_config_set_uart_flow_ctrl_enable(bool enable);
extern void        sdk_config_set_bt_pll_track_enable(bool enable);

extern int         API_vhci_host_register_callback(const esp_vhci_host_callback_t *callback);
extern bool        API_vhci_host_check_send_available(void);
extern int         API_vhci_host_send_packet(uint8_t *data, uint16_t len);

// Optional libcoexist.a symbols (already linked in esp32-wifi)
extern int      coex_init(void);
extern int      coex_enable(void);
extern int      coex_bt_request(uint32_t event, uint32_t latency, uint32_t duration);
extern int      coex_bt_release(uint32_t event);
extern int      coex_register_bt_cb(coex_func_cb_t cb);
extern uint32_t coex_bb_reset_lock(void);
extern void     coex_bb_reset_unlock(uint32_t restore);
extern int      coex_schm_register_callback(uint32_t type, void *callback);
extern void     coex_schm_status_bit_clear(uint32_t type, uint32_t status);
extern void     coex_schm_status_bit_set(uint32_t type, uint32_t status);
extern uint32_t coex_schm_interval_get(void);
extern uint8_t  coex_schm_curr_period_get(void);
extern void    *coex_schm_curr_phase_get(void);
extern int      coex_wifi_channel_get(uint8_t *primary, uint8_t *secondary);
extern int      coex_register_wifi_channel_change_callback(void *cb);
extern int      coex_version_get_value(uint32_t *version);

// ---------------------------------------------------------------------------
// BTDM OSI Primitives Bridged to ZenRTOS
// ---------------------------------------------------------------------------
static uint32_t s_bt_irq_ps   = 0;
static uint32_t s_bt_irq_nest = 0;

static xt_handler bt_osi_set_isr(int n, xt_handler f, void *arg) {
    bsp_xtensa_set_isr(n, (void *)f, arg);
    return f;
}

static void bt_osi_ints_on(unsigned int mask) {
    bsp_xtensa_ints_on((uint32_t)mask);
}

static void bt_osi_intr_disable(void) {
    uint32_t ps = rtos_irq_save();
    if (s_bt_irq_nest == 0U) {
        s_bt_irq_ps = ps;
    }
    s_bt_irq_nest++;
}

static void bt_osi_intr_restore(void) {
    if (s_bt_irq_nest > 0U) {
        s_bt_irq_nest--;
        if (s_bt_irq_nest == 0U) {
            rtos_irq_restore(s_bt_irq_ps);
        }
    }
}

static void bt_osi_task_yield(void) {
    rtos_yield();
}

static void bt_osi_task_yield_from_isr(void) {
    // ZenRTOS automatically dispatches pending context switches on ISR exit
}

static void *bt_osi_semphr_create(uint32_t max, uint32_t init) {
    rtos_sem_t *s = (rtos_sem_t *)wifi_heap_calloc(1, sizeof(rtos_sem_t));
    if (!s) return NULL;
    rtos_sem_init(s, (int32_t)init, (int32_t)(max ? max : 1U));
    return s;
}

static void bt_osi_semphr_delete(void *semphr) {
    if (semphr) wifi_heap_free(semphr);
}

static int32_t bt_osi_semphr_take(void *semphr, uint32_t block_time_ms) {
    if (!semphr) return 0;
    uint32_t t = (block_time_ms == 0xFFFFFFFFU) ? RTOS_WAIT_FOREVER : block_time_ms;
    return rtos_sem_wait((rtos_sem_t *)semphr, t) ? 1 : 0;
}

static int32_t bt_osi_semphr_give(void *semphr) {
    if (!semphr) return 0;
    rtos_sem_signal((rtos_sem_t *)semphr);
    return 1;
}

static int32_t bt_osi_semphr_take_from_isr(void *semphr, void *hptw) {
    (void)hptw;
    if (!semphr) return 0;
    rtos_sem_t *s = (rtos_sem_t *)semphr;
    uint32_t f = rtos_irq_save();
    int32_t ok = 0;
    if (s->count > 0) {
        s->count--;
        ok = 1;
    }
    rtos_irq_restore(f);
    return ok;
}

static int32_t bt_osi_semphr_give_from_isr(void *semphr, void *hptw) {
    if (!semphr) return 0;
    bool woken = false;
    rtos_sem_signal_from_isr((rtos_sem_t *)semphr, &woken);
    if (hptw && woken) *(int32_t *)hptw = 1;
    return 1;
}

static void *bt_osi_mutex_create(void) {
    rtos_mutex_t *m = (rtos_mutex_t *)wifi_heap_calloc(1, sizeof(rtos_mutex_t));
    if (!m) return NULL;
    rtos_mutex_init(m);
    return m;
}

static void bt_osi_mutex_delete(void *mutex) {
    if (mutex) wifi_heap_free(mutex);
}

static int32_t bt_osi_mutex_lock(void *mutex) {
    if (!mutex) return 0;
    return rtos_mutex_lock((rtos_mutex_t *)mutex, RTOS_WAIT_FOREVER) ? 1 : 0;
}

static int32_t bt_osi_mutex_unlock(void *mutex) {
    if (!mutex) return 0;
    rtos_mutex_unlock((rtos_mutex_t *)mutex);
    return 1;
}

// Generic ring-buffer message queue for BTDM controller
typedef struct {
    uint8_t   *buf;
    uint32_t   item_size;
    uint32_t   capacity;
    uint32_t   head;
    uint32_t   tail;
    uint32_t   count;
    rtos_sem_t sem_items;
    rtos_sem_t sem_space;
} bt_queue_t;

static void *bt_osi_queue_create(uint32_t queue_len, uint32_t item_size) {
    if (queue_len == 0 || item_size == 0) return NULL;
    bt_queue_t *q = (bt_queue_t *)wifi_heap_calloc(1, sizeof(bt_queue_t));
    if (!q) return NULL;
    q->buf = (uint8_t *)wifi_heap_calloc(queue_len, item_size);
    if (!q->buf) {
        wifi_heap_free(q);
        return NULL;
    }
    q->item_size = item_size;
    q->capacity  = queue_len;
    rtos_sem_init(&q->sem_items, 0, (int32_t)queue_len);
    rtos_sem_init(&q->sem_space, (int32_t)queue_len, (int32_t)queue_len);
    return q;
}

static void bt_osi_queue_delete(void *queue) {
    bt_queue_t *q = (bt_queue_t *)queue;
    if (!q) return;
    if (q->buf) wifi_heap_free(q->buf);
    wifi_heap_free(q);
}

static int32_t bt_osi_queue_send(void *queue, void *item, uint32_t block_time_ms) {
    bt_queue_t *q = (bt_queue_t *)queue;
    if (!q || !item) return 0;
    uint32_t t = (block_time_ms == 0xFFFFFFFFU) ? RTOS_WAIT_FOREVER : block_time_ms;
    if (!rtos_sem_wait(&q->sem_space, t)) return 0;
    uint32_t f = rtos_irq_save();
    memcpy(q->buf + (q->tail * q->item_size), item, q->item_size);
    q->tail = (q->tail + 1U) % q->capacity;
    q->count++;
    rtos_irq_restore(f);
    rtos_sem_signal(&q->sem_items);
    return 1;
}

static int32_t bt_osi_queue_send_from_isr(void *queue, void *item, void *hptw) {
    bt_queue_t *q = (bt_queue_t *)queue;
    if (!q || !item) return 0;
    uint32_t f = rtos_irq_save();
    if (q->count >= q->capacity) {
        rtos_irq_restore(f);
        return 0;
    }
    if (q->sem_space.count > 0) q->sem_space.count--;
    memcpy(q->buf + (q->tail * q->item_size), item, q->item_size);
    q->tail = (q->tail + 1U) % q->capacity;
    q->count++;
    rtos_irq_restore(f);
    bool woken = false;
    rtos_sem_signal_from_isr(&q->sem_items, &woken);
    if (hptw && woken) *(int32_t *)hptw = 1;
    return 1;
}

static int32_t bt_osi_queue_recv(void *queue, void *item, uint32_t block_time_ms) {
    bt_queue_t *q = (bt_queue_t *)queue;
    if (!q || !item) return 0;
    uint32_t t = (block_time_ms == 0xFFFFFFFFU) ? RTOS_WAIT_FOREVER : block_time_ms;
    if (!rtos_sem_wait(&q->sem_items, t)) return 0;
    uint32_t f = rtos_irq_save();
    memcpy(item, q->buf + (q->head * q->item_size), q->item_size);
    q->head = (q->head + 1U) % q->capacity;
    q->count--;
    rtos_irq_restore(f);
    rtos_sem_signal(&q->sem_space);
    return 1;
}

static int32_t bt_osi_queue_recv_from_isr(void *queue, void *item, void *hptw) {
    bt_queue_t *q = (bt_queue_t *)queue;
    if (!q || !item) return 0;
    uint32_t f = rtos_irq_save();
    if (q->count == 0U) {
        rtos_irq_restore(f);
        return 0;
    }
    if (q->sem_items.count > 0) q->sem_items.count--;
    memcpy(item, q->buf + (q->head * q->item_size), q->item_size);
    q->head = (q->head + 1U) % q->capacity;
    q->count--;
    rtos_irq_restore(f);
    bool woken = false;
    rtos_sem_signal_from_isr(&q->sem_space, &woken);
    if (hptw && woken) *(int32_t *)hptw = 1;
    return 1;
}

typedef struct {
    void (*fn)(void *);
    void *param;
} bt_task_tramp_t;

static bt_task_tramp_t s_bt_tramp[4];
static uint32_t        s_bt_tramp_idx = 0;

static void bt_task_entry(void *arg) {
    bt_task_tramp_t *t = (bt_task_tramp_t *)arg;
    if (t && t->fn) t->fn(t->param);
    while (1) { rtos_delay(1000); }
}

static int32_t bt_osi_task_create(void *task_func, const char *name, uint32_t stack_depth,
                                  void *param, uint32_t prio, void *task_handle, uint32_t core_id) {
    (void)core_id;
    if (!task_func || s_bt_tramp_idx >= 4U) return 0;
    uint32_t bytes = (stack_depth < 4096U) ? 4096U : stack_depth;
    uint32_t words = (bytes + 3U) / 4U;
    uint32_t *stk = (uint32_t *)wifi_heap_malloc(words * sizeof(uint32_t));
    if (!stk) return 0;
    bt_task_tramp_t *t = &s_bt_tramp[s_bt_tramp_idx++];
    t->fn    = (void (*)(void *))task_func;
    t->param = param;
    uint32_t zen_prio = (prio >= 18U) ? 2U : 3U;
    tcb_t *tcb = rtos_task_create_ex(bt_task_entry, t, zen_prio, stk, words,
                                     name ? name : "btCtrl");
    if (!tcb) {
        wifi_heap_free(stk);
        return 0;
    }
    if (task_handle) *(void **)task_handle = tcb;
    return 1;
}

static void bt_osi_task_delete(void *task_handle) {
    (void)task_handle;
}

static bool bt_osi_is_in_isr(void) {
    return g_isr_nest_depth > 0U;
}

extern volatile uint32_t g_vhci_sw_pending;

static int bt_osi_cause_sw_intr(int core_id, int intr_no) {
    (void)core_id;
    if (intr_no == 7) g_vhci_sw_pending = 1U;
    uint32_t bit = (1U << (uint32_t)intr_no);
    __asm__ volatile("wsr %0, intset; esync" :: "r"(bit));
    return 0;
}

static int32_t bt_osi_read_efuse_mac(uint8_t mac[6]) {
    wifi_drv_read_mac(mac);
    return 0;
}

static uint32_t s_bt_rand_seed = 0x13579BDFU;
static void bt_osi_srand(unsigned int seed) { s_bt_rand_seed = seed; }
static int bt_osi_rand(void) {
    uint32_t r = WDEV_RND_REG ^ (s_bt_rand_seed = s_bt_rand_seed * 1664525U + 1013904223U);
    return (int)(r & 0x7FFFFFFFU);
}

static uint32_t bt_osi_lpcycles_2_us(uint32_t cycles) { return cycles * 2U; }
static uint32_t bt_osi_us_2_lpcycles(uint32_t us)     { return us / 2U; }
static bool     bt_osi_sleep_check(uint32_t *slot_cnt) { (void)slot_cnt; return false; }
static void     bt_osi_sleep_noop1(uint32_t v) { (void)v; }
static void     bt_osi_sleep_noop0(void) {}
static bool     bt_osi_coex_wakeup_req(void) { return true; }
static void     bt_osi_coex_wakeup_end(void) {}

static int bt_osi_coex_schm_reg_btdm(void *cb) {
    return coex_schm_register_callback(1 /* COEX_SCHM_CALLBACK_TYPE_BT */, cb);
}

static int bt_osi_coex_version_get(unsigned int *major, unsigned int *minor, unsigned int *patch) {
    uint32_t ver = 0;
    int rc = coex_version_get_value(&ver);
    if (major) *major = (ver >> 16) & 0xFFU;
    if (minor) *minor = (ver >> 8) & 0xFFU;
    if (patch) *patch = ver & 0xFFU;
    return rc;
}

static struct osi_funcs_t s_btdm_osi_funcs = {
    ._version                                  = BTDM_OSI_VERSION,
    ._set_isr                                  = bt_osi_set_isr,
    ._ints_on                                  = bt_osi_ints_on,
    ._interrupt_disable                        = bt_osi_intr_disable,
    ._interrupt_restore                        = bt_osi_intr_restore,
    ._task_yield                               = bt_osi_task_yield,
    ._task_yield_from_isr                      = bt_osi_task_yield_from_isr,
    ._semphr_create                            = bt_osi_semphr_create,
    ._semphr_delete                            = bt_osi_semphr_delete,
    ._semphr_take_from_isr                     = bt_osi_semphr_take_from_isr,
    ._semphr_give_from_isr                     = bt_osi_semphr_give_from_isr,
    ._semphr_take                              = bt_osi_semphr_take,
    ._semphr_give                              = bt_osi_semphr_give,
    ._mutex_create                             = bt_osi_mutex_create,
    ._mutex_delete                             = bt_osi_mutex_delete,
    ._mutex_lock                               = bt_osi_mutex_lock,
    ._mutex_unlock                             = bt_osi_mutex_unlock,
    ._queue_create                             = bt_osi_queue_create,
    ._queue_delete                             = bt_osi_queue_delete,
    ._queue_send                               = bt_osi_queue_send,
    ._queue_send_from_isr                      = bt_osi_queue_send_from_isr,
    ._queue_recv                               = bt_osi_queue_recv,
    ._queue_recv_from_isr                      = bt_osi_queue_recv_from_isr,
    ._task_create                              = bt_osi_task_create,
    ._task_delete                              = bt_osi_task_delete,
    ._is_in_isr                                = bt_osi_is_in_isr,
    ._cause_sw_intr_to_core                    = bt_osi_cause_sw_intr,
    ._malloc                                   = wifi_heap_malloc,
    ._malloc_internal                          = wifi_heap_malloc,
    ._free                                     = wifi_heap_free,
    ._read_efuse_mac                           = bt_osi_read_efuse_mac,
    ._srand                                    = bt_osi_srand,
    ._rand                                     = bt_osi_rand,
    ._btdm_lpcycles_2_us                       = bt_osi_lpcycles_2_us,
    ._btdm_us_2_lpcycles                       = bt_osi_us_2_lpcycles,
    ._btdm_sleep_check_duration                = bt_osi_sleep_check,
    ._btdm_sleep_enter_phase1                  = bt_osi_sleep_noop1,
    ._btdm_sleep_enter_phase2                  = bt_osi_sleep_noop0,
    ._btdm_sleep_exit_phase1                   = bt_osi_sleep_noop0,
    ._btdm_sleep_exit_phase2                   = bt_osi_sleep_noop0,
    ._btdm_sleep_exit_phase3                   = bt_osi_sleep_noop0,
    ._coex_bt_wakeup_request                   = bt_osi_coex_wakeup_req,
    ._coex_bt_wakeup_request_end               = bt_osi_coex_wakeup_end,
    ._coex_bt_request                          = coex_bt_request,
    ._coex_bt_release                          = coex_bt_release,
    ._coex_register_bt_cb                      = coex_register_bt_cb,
    ._coex_bb_reset_lock                       = coex_bb_reset_lock,
    ._coex_bb_reset_unlock                     = coex_bb_reset_unlock,
    ._coex_schm_register_btdm_callback         = bt_osi_coex_schm_reg_btdm,
    ._coex_schm_status_bit_clear               = coex_schm_status_bit_clear,
    ._coex_schm_status_bit_set                 = coex_schm_status_bit_set,
    ._coex_schm_interval_get                   = coex_schm_interval_get,
    ._coex_schm_curr_period_get                = coex_schm_curr_period_get,
    ._coex_schm_curr_phase_get                 = coex_schm_curr_phase_get,
    ._coex_wifi_channel_get                    = coex_wifi_channel_get,
    ._coex_register_wifi_channel_change_callback = coex_register_wifi_channel_change_callback,
    ._set_isr_l3                               = bt_osi_set_isr,
    ._interrupt_l3_disable                     = bt_osi_intr_disable,
    ._interrupt_l3_restore                     = bt_osi_intr_restore,
    ._customer_queue_create                    = bt_osi_queue_create,
    ._coex_version_get                         = bt_osi_coex_version_get,
    ._patch_apply                              = bt_osi_sleep_noop0,
    ._magic                                    = BTDM_OSI_MAGIC_VALUE,
};

// ---------------------------------------------------------------------------
// VHCI HCI Command / Event / ACL Bridge (ZenBLE Host Contract)
// ---------------------------------------------------------------------------
typedef void (*ble_evt_host_cb_t)(const uint8_t *evt, uint16_t len);
typedef void (*ble_acl_host_cb_t)(const uint8_t *acl, uint16_t len);

static volatile bool     g_ble_inited      = false;
static volatile uint32_t g_hci_evt_cnt     = 0;
static volatile uint32_t g_hci_acl_cnt     = 0;
static ble_evt_host_cb_t g_ble_evt_host_cb = NULL;
static ble_acl_host_cb_t g_ble_acl_host_cb = NULL;

static rtos_sem_t        g_hci_cmd_sem;
static rtos_sem_t        g_vhci_tx_sem;
static volatile uint16_t g_hci_wait_opcode = 0;
static uint8_t           g_hci_rsp_buf[64];
static volatile uint8_t  g_hci_rsp_len     = 0;
static uint8_t           g_vhci_tx_buf[264];

void ble_drv_set_evt_cb(ble_evt_host_cb_t cb) { g_ble_evt_host_cb = cb; }
void ble_drv_set_acl_cb(ble_acl_host_cb_t cb) { g_ble_acl_host_cb = cb; }

static void vhci_notify_send_available(void) {
    if (g_isr_nest_depth > 0U) {
        bool woken = false;
        rtos_sem_signal_from_isr(&g_vhci_tx_sem, &woken);
    } else {
        rtos_sem_signal(&g_vhci_tx_sem);
    }
}

static int vhci_notify_host_recv(uint8_t *data, uint16_t len) {
    if (!data || len < 2U) return 0;
    uint8_t pkt_type = data[0];
    const uint8_t *payload = data + 1;
    uint16_t plen_total = (uint16_t)(len - 1U);

    if (pkt_type == 0x04U && plen_total >= 2U) {
        // H4 HCI Event packet
        g_hci_evt_cnt++;
        uint8_t evt_code = payload[0];
        uint8_t plen     = payload[1];

        bool is_cmd_rsp = false;
        uint16_t op = 0;
        if (evt_code == 0x0EU && plen >= 4U && plen_total >= 6U) {
            op = (uint16_t)payload[3] | ((uint16_t)payload[4] << 8);
            is_cmd_rsp = true;
        } else if (evt_code == 0x0FU && plen >= 4U && plen_total >= 6U) {
            op = (uint16_t)payload[4] | ((uint16_t)payload[5] << 8);
            is_cmd_rsp = true;
        }

        if (is_cmd_rsp) {
            if (op == g_hci_wait_opcode) {
                uint8_t copy = (plen_total < sizeof(g_hci_rsp_buf))
                               ? (uint8_t)plen_total : (uint8_t)sizeof(g_hci_rsp_buf);
                memcpy(g_hci_rsp_buf, payload, copy);
                g_hci_rsp_len = copy;
                g_hci_wait_opcode = 0;
                if (g_isr_nest_depth > 0U) {
                    bool woken = false;
                    rtos_sem_signal_from_isr(&g_hci_cmd_sem, &woken);
                } else {
                    rtos_sem_signal(&g_hci_cmd_sem);
                }
            }
        } else if (g_ble_evt_host_cb) {
            g_ble_evt_host_cb(payload, plen_total);
        }
    } else if (pkt_type == 0x02U && plen_total >= 4U) {
        // H4 HCI ACL Data packet
        g_hci_acl_cnt++;
        if (g_ble_acl_host_cb) {
            g_ble_acl_host_cb(payload, plen_total);
        }
    }
    return 0;
}

static const esp_vhci_host_callback_t s_vhci_cbs = {
    .notify_host_send_available = vhci_notify_send_available,
    .notify_host_recv           = vhci_notify_host_recv,
};

static bool vhci_wait_tx_ready(uint32_t timeout_ms) {
    uint32_t start = rtos_get_tick();
    while (!API_vhci_host_check_send_available()) {
        if ((rtos_get_tick() - start) >= timeout_ms) return false;
        rtos_sem_wait(&g_vhci_tx_sem, 10);
    }
    return true;
}

int32_t ble_drv_acl_tx(const uint8_t *acl, uint16_t len) {
    if (!g_ble_inited || !acl || len < 4U || (uint32_t)len + 1U > sizeof(g_vhci_tx_buf)) return -1;
    if (!vhci_wait_tx_ready(200)) return -2;
    g_vhci_tx_buf[0] = 0x02U; // H4 ACL
    memcpy(g_vhci_tx_buf + 1, acl, len);
    API_vhci_host_send_packet(g_vhci_tx_buf, (uint16_t)(len + 1U));
    return 0;
}

int32_t ble_drv_hci_cmd_async(uint16_t opcode, const uint8_t *params, uint8_t plen) {
    if (!g_ble_inited || (uint32_t)plen + 4U > sizeof(g_vhci_tx_buf)) return -1;
    if (!API_vhci_host_check_send_available()) return -2;
    g_vhci_tx_buf[0] = 0x01U; // H4 CMD
    g_vhci_tx_buf[1] = (uint8_t)(opcode & 0xFFU);
    g_vhci_tx_buf[2] = (uint8_t)(opcode >> 8);
    g_vhci_tx_buf[3] = plen;
    if (plen > 0U && params) memcpy(g_vhci_tx_buf + 4, params, plen);
    API_vhci_host_send_packet(g_vhci_tx_buf, (uint16_t)(plen + 4U));
    return 0;
}

int32_t ble_drv_hci_cmd_sync(uint16_t opcode, const uint8_t *params, uint8_t plen,
                             uint8_t *rsp_out, uint8_t rsp_cap, uint32_t timeout_ms) {
    if (!g_ble_inited || (uint32_t)plen + 4U > sizeof(g_vhci_tx_buf)) return -1;
    if (!vhci_wait_tx_ready(timeout_ms)) return -2;

    g_vhci_tx_buf[0] = 0x01U; // H4 CMD
    g_vhci_tx_buf[1] = (uint8_t)(opcode & 0xFFU);
    g_vhci_tx_buf[2] = (uint8_t)(opcode >> 8);
    g_vhci_tx_buf[3] = plen;
    if (plen > 0U && params) memcpy(g_vhci_tx_buf + 4, params, plen);

    g_hci_rsp_len     = 0;
    g_hci_wait_opcode = opcode;
    rtos_sem_init(&g_hci_cmd_sem, 0, 1);

    int tx_rc = API_vhci_host_send_packet(g_vhci_tx_buf, (uint16_t)(plen + 4U));
    if (tx_rc != 0) {
        g_hci_wait_opcode = 0;
        char msg[64];
        snprintf(msg, sizeof(msg), "[ble] vhci_send err=%d\n", tx_rc);
        bsp_uart_puts(msg);
        return -3;
    }

    if (!rtos_sem_wait(&g_hci_cmd_sem, timeout_ms)) {
        g_hci_wait_opcode = 0;
        char msg[64];
        snprintf(msg, sizeof(msg), "[ble] hci_sync timeout op=0x%04x evts=%lu\n",
                 (unsigned)opcode, (unsigned long)g_hci_evt_cnt);
        bsp_uart_puts(msg);
        return -4; // Timeout
    }
    if (rsp_out && rsp_cap > 0U) {
        uint8_t n = (g_hci_rsp_len < rsp_cap) ? g_hci_rsp_len : rsp_cap;
        memcpy(rsp_out, g_hci_rsp_buf, n);
    }
    return (int32_t)g_hci_rsp_len;
}

// ---------------------------------------------------------------------------
// ESP32 BTDM Hardware Memory & Controller Bring-Up
// ---------------------------------------------------------------------------
static void btdm_controller_mem_init(void) {
    // 1. Copy BTDM ROM .data image into 0x3FFAE6E0..0x3FFAFF10
    size_t data_sz = (size_t)(&_data_end_btdm - &_data_start_btdm);
    memcpy(&_data_start_btdm, (const void *)(uintptr_t)_data_start_btdm_rom, data_sz);
    // 2. Zero 64 KB hardware Exchange Memory + BTDM ROM .bss (0x3FFB0000..0x3FFBFFFF)
    memset((void *)0x3FFB0000UL, 0, 0x10000U);
}

int32_t ble_drv_init(void) {
    if (g_ble_inited) return 0;

    rtos_sem_init(&g_hci_cmd_sem, 0, 1);
    rtos_sem_init(&g_vhci_tx_sem, 0, 4);

    if (btdm_osi_funcs_register(&s_btdm_osi_funcs) != 0) return -1;

    // 1. Initialize BTDM ROM .data + zero 64 KB EM/.bss FIRST, then enable BT clocks & RF PHY
    btdm_controller_mem_init();
    bsp_esp32_bt_clock_enable();
    bsp_esp32_bt_phy_enable();

    // 2. Select 40 MHz main XTAL divided by 80 (500 kHz) as BTDM low-power/slot clock
    (void)btdm_lpclk_select_src(1U /* BTDM_LPCLK_SEL_XTAL */);
    (void)btdm_lpclk_set_div(79U /* 40 MHz * 2 - 1 */);
    btdm_controller_set_sleep_mode(BTDM_MODEM_SLEEP_MODE_NONE);
    sdk_config_set_uart_flow_ctrl_enable(false);

    (void)coex_init();

    esp_bt_controller_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.controller_task_stack_size = 4096;
    cfg.controller_task_prio       = 23;
    cfg.hci_uart_no                = 1;
    cfg.hci_uart_baudrate          = 921600;
    cfg.scan_duplicate_mode        = 0;
    cfg.scan_duplicate_type        = 0;
    cfg.normal_adv_size            = 20;
    cfg.mesh_adv_size              = 10;
    cfg.send_adv_reserved_size     = 1000;
    cfg.controller_debug_flag      = 0;
    cfg.mode                       = ESP_BT_MODE_BLE;
    cfg.ble_max_conn               = 3;
    cfg.bt_max_acl_conn            = 0;
    cfg.bt_sco_datapath            = 0;
    cfg.auto_latency               = false;
    cfg.bt_legacy_auth_vs_evt      = false;
    cfg.bt_max_sync_conn           = 0;
    cfg.ble_sca                    = 1; // 250 ppm
    cfg.hli                        = false;
    cfg.dup_list_refresh_period    = 0;
    cfg.ble_scan_backoff           = false;
    cfg.ble_llcp_disc_flag         = 0;
    cfg.ble_aa_check               = false;
    cfg.magic                      = ESP_BT_CONTROLLER_CONFIG_MAGIC;

    // cfg_mask = 0: pass all advertising reports directly to ZenBLE Host (no reserved-size drop)
    if (btdm_controller_init(0U, &cfg) != 0) return -2;

    // 3. Enable coexistence & BT baseband phase 2
    (void)coex_enable();
    sdk_config_set_bt_pll_track_enable(true);
    btdm_rf_bb_init_phase2();

    if (btdm_controller_enable(ESP_BT_MODE_BLE) != 0) return -3;
    if (API_vhci_host_register_callback(&s_vhci_cbs) != 0) return -4;

    // Yield so the newly spawned BTDM controller task completes VHCI startup
    rtos_delay(50);
    g_ble_inited = true;

    // Issue HCI Reset (0x0C03) to verify live VHCI round-trip
    uint8_t rsp[16];
    if (ble_drv_hci_cmd_sync(0x0C03U, NULL, 0, rsp, sizeof(rsp), 1000) < 0) {
        return -5;
    }
    return 0;
}

bool ble_drv_is_inited(void) { return g_ble_inited; }

int32_t ble_drv_read_bd_addr(uint8_t out_mac[6]) {
    uint8_t rsp[16];
    int32_t n = ble_drv_hci_cmd_sync(0x1009U /* Read_BD_ADDR */, NULL, 0, rsp, sizeof(rsp), 1000);
    if (n < 12 || rsp[5] != 0) return -1;
    for (int i = 0; i < 6; i++) {
        out_mac[i] = rsp[11 - i];
    }
    return 0;
}

const char *ble_drv_get_version(void) {
    return btdm_controller_get_compile_version();
}

extern volatile uint32_t g_bt_irq5_cnt;
extern volatile uint32_t g_bt_irq8_cnt;

uint32_t ble_drv_evt_count(void) { return g_hci_evt_cnt; }
uint32_t ble_drv_acl_count(void) { return g_hci_acl_cnt; }
uint32_t ble_drv_irq5_count(void) { return g_bt_irq5_cnt; }
uint32_t ble_drv_irq8_count(void) { return g_bt_irq8_cnt; }
