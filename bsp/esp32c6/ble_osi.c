// ZenRTOS ESP32-C6 BLE 5.3 Controller OSI/NPL Adapter & VHCI Bridge (Phase B1)
// Bridges Espressif's libble_app.a into ZenRTOS tasks, timers, semaphores, mutexes,
// shared wifi_heap, PLIC interrupts, and coexistence — exposing a clean raw HCI
// Command / Event / ACL pipe for the pure Zen-C ZenBLE Host Stack.

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdarg.h>
#include "rtos.h"

// External ZenRTOS, BSP & Wi-Fi OSI helpers
extern void     bsp_uart_puts(const char *s);
extern int      snprintf(char *buf, size_t cap, const char *fmt, ...);
extern int      vsnprintf(char *buf, size_t cap, const char *fmt, va_list ap);
extern void    *wifi_heap_malloc(size_t size);
extern void    *wifi_heap_calloc(size_t nmemb, size_t size);
extern void     wifi_heap_free(void *ptr);
extern void     wifi_drv_read_mac(uint8_t mac_out[6]);
extern void    *memcpy(void *dst, const void *src, size_t n);
extern void    *memset(void *dst, int c, size_t n);
extern int      bsp_plic_alloc_isr(int source, int prio, void (*fn)(void *), void *arg, void **ret_handle);
extern void     bsp_plic_free_isr(void *handle);
extern int      bsp_osi_task_create(void *func, const char *name, uint32_t stack_depth,
                                    void *param, uint32_t prio, void *task_handle);
extern void     bsp_osi_task_delete(void *task_handle);
extern void     bsp_modem_phy_bt_enable(void);
extern volatile uint32_t g_isr_nest_depth;

// Minimal libc / ROM helpers required by libble_app.a
void __assert_func(const char *file, int line, const char *func, const char *expr) {
    char buf[128];
    snprintf(buf, sizeof(buf), "[ble] ASSERT %s:%d (%s): %s\n",
             file ? file : "?", line, func ? func : "?", expr ? expr : "?");
    bsp_uart_puts(buf);
    while (1) { __asm__ volatile("wfi"); }
}

void esp_restart(void) {
    bsp_uart_puts("[ble] esp_restart() called\n");
    while (1) { __asm__ volatile("wfi"); }
}

int printf(const char *fmt, ...) {
    char buf[160];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    bsp_uart_puts("[ble] ");
    bsp_uart_puts(buf);
    return n;
}

// ===========================================================================
// ESP32-C6 BLE Controller ABI Structs (ESP-IDF v5.3.2 / libble_app.a)
// ===========================================================================
typedef uint32_t ble_npl_time_t;
typedef int32_t  ble_npl_stime_t;
typedef int      ble_npl_error_t;

struct ble_npl_event;
typedef void ble_npl_event_fn(struct ble_npl_event *ev);

struct ble_npl_event   { void *event;  };
struct ble_npl_eventq  { void *eventq; };
struct ble_npl_callout { void *co;     };
struct ble_npl_mutex   { void *mutex;  };
struct ble_npl_sem     { void *sem;    };

struct npl_funcs_t {
    bool (*p_ble_npl_os_started)(void);
    void *(*p_ble_npl_get_current_task_id)(void);
    void (*p_ble_npl_eventq_init)(struct ble_npl_eventq *);
    void (*p_ble_npl_eventq_deinit)(struct ble_npl_eventq *);
    struct ble_npl_event *(*p_ble_npl_eventq_get)(struct ble_npl_eventq *, ble_npl_time_t);
    void (*p_ble_npl_eventq_put)(struct ble_npl_eventq *, struct ble_npl_event *);
    void (*p_ble_npl_eventq_remove)(struct ble_npl_eventq *, struct ble_npl_event *);
    void (*p_ble_npl_event_run)(struct ble_npl_event *);
    bool (*p_ble_npl_eventq_is_empty)(struct ble_npl_eventq *);
    void (*p_ble_npl_event_init)(struct ble_npl_event *, ble_npl_event_fn *, void *);
    void (*p_ble_npl_event_deinit)(struct ble_npl_event *);
    void (*p_ble_npl_event_reset)(struct ble_npl_event *);
    bool (*p_ble_npl_event_is_queued)(struct ble_npl_event *);
    void *(*p_ble_npl_event_get_arg)(struct ble_npl_event *);
    void (*p_ble_npl_event_set_arg)(struct ble_npl_event *, void *);
    ble_npl_error_t (*p_ble_npl_mutex_init)(struct ble_npl_mutex *);
    ble_npl_error_t (*p_ble_npl_mutex_deinit)(struct ble_npl_mutex *);
    ble_npl_error_t (*p_ble_npl_mutex_pend)(struct ble_npl_mutex *, ble_npl_time_t);
    ble_npl_error_t (*p_ble_npl_mutex_release)(struct ble_npl_mutex *);
    ble_npl_error_t (*p_ble_npl_sem_init)(struct ble_npl_sem *, uint16_t);
    ble_npl_error_t (*p_ble_npl_sem_deinit)(struct ble_npl_sem *);
    ble_npl_error_t (*p_ble_npl_sem_pend)(struct ble_npl_sem *, ble_npl_time_t);
    ble_npl_error_t (*p_ble_npl_sem_release)(struct ble_npl_sem *);
    uint16_t (*p_ble_npl_sem_get_count)(struct ble_npl_sem *);
    int (*p_ble_npl_callout_init)(struct ble_npl_callout *, struct ble_npl_eventq *, ble_npl_event_fn *, void *);
    ble_npl_error_t (*p_ble_npl_callout_reset)(struct ble_npl_callout *, ble_npl_time_t);
    void (*p_ble_npl_callout_stop)(struct ble_npl_callout *);
    void (*p_ble_npl_callout_deinit)(struct ble_npl_callout *);
    void (*p_ble_npl_callout_mem_reset)(struct ble_npl_callout *);
    bool (*p_ble_npl_callout_is_active)(struct ble_npl_callout *);
    ble_npl_time_t (*p_ble_npl_callout_get_ticks)(struct ble_npl_callout *);
    uint32_t (*p_ble_npl_callout_remaining_ticks)(struct ble_npl_callout *, ble_npl_time_t);
    void (*p_ble_npl_callout_set_arg)(struct ble_npl_callout *, void *);
    uint32_t (*p_ble_npl_time_get)(void);
    ble_npl_error_t (*p_ble_npl_time_ms_to_ticks)(uint32_t ms, ble_npl_time_t *);
    ble_npl_error_t (*p_ble_npl_time_ticks_to_ms)(ble_npl_time_t, uint32_t *);
    ble_npl_time_t (*p_ble_npl_time_ms_to_ticks32)(uint32_t);
    uint32_t (*p_ble_npl_time_ticks_to_ms32)(ble_npl_time_t);
    void (*p_ble_npl_time_delay)(ble_npl_time_t);
    void (*p_ble_npl_hw_set_isr)(int, uint32_t);
    uint32_t (*p_ble_npl_hw_enter_critical)(void);
    void (*p_ble_npl_hw_exit_critical)(uint32_t);
    uint32_t (*p_ble_npl_get_time_forever)(void);
    uint8_t (*p_ble_npl_hw_is_in_critical)(void);
    void (*p_ble_npl_eventq_put_to_front)(struct ble_npl_eventq *, struct ble_npl_event *);
};

struct osi_coex_funcs_t {
    uint32_t _magic;
    uint32_t _version;
    void (*_coex_wifi_sleep_set)(bool sleep);
    int  (*_coex_core_ble_conn_dyn_prio_get)(bool *low, bool *high);
    void (*_coex_schm_status_bit_set)(uint32_t type, uint32_t status);
    void (*_coex_schm_status_bit_clear)(uint32_t type, uint32_t status);
};

struct ext_funcs_t {
    uint32_t ext_version;
    int (*_esp_intr_alloc)(int source, int flags, void (*handler)(void *), void *arg, void **ret_handle);
    int (*_esp_intr_free)(void **ret_handle);
    void *(*_malloc)(size_t size);
    void (*_free)(void *p);
    int (*_task_create)(void *task_func, const char *name, uint32_t stack_depth, void *param,
                        uint32_t prio, void *task_handle, uint32_t core_id);
    void (*_task_delete)(void *task_handle);
    void (*_osi_assert)(const uint32_t ln, const char *fn, uint32_t param1, uint32_t param2);
    uint32_t (*_os_random)(void);
    int (*_ecc_gen_key_pair)(uint8_t *pub, uint8_t *priv);
    int (*_ecc_gen_dh_key)(const uint8_t *rx, const uint8_t *ry, const uint8_t *priv, uint8_t *dh);
    void (*_esp_reset_rpa_moudle)(void);
    uint32_t magic;
};

typedef struct {
    uint32_t config_version;
    uint16_t ble_ll_resolv_list_size;
    uint16_t ble_hci_evt_hi_buf_count;
    uint16_t ble_hci_evt_lo_buf_count;
    uint8_t  ble_ll_sync_list_cnt;
    uint8_t  ble_ll_sync_cnt;
    uint16_t ble_ll_rsp_dup_list_count;
    uint16_t ble_ll_adv_dup_list_count;
    uint8_t  ble_ll_tx_pwr_dbm;
    uint64_t rtc_freq;
    uint16_t ble_ll_sca;
    uint8_t  ble_ll_scan_phy_number;
    uint16_t ble_ll_conn_def_auth_pyld_tmo;
    uint8_t  ble_ll_jitter_usecs;
    uint16_t ble_ll_sched_max_adv_pdu_usecs;
    uint16_t ble_ll_sched_direct_adv_max_usecs;
    uint16_t ble_ll_sched_adv_max_usecs;
    uint16_t ble_scan_rsp_data_max_len;
    uint8_t  ble_ll_cfg_num_hci_cmd_pkts;
    uint32_t ble_ll_ctrl_proc_timeout_ms;
    uint16_t nimble_max_connections;
    uint8_t  ble_whitelist_size;
    uint16_t ble_acl_buf_size;
    uint16_t ble_acl_buf_count;
    uint16_t ble_hci_evt_buf_size;
    uint16_t ble_multi_adv_instances;
    uint16_t ble_ext_adv_max_size;
    uint16_t controller_task_stack_size;
    uint8_t  controller_task_prio;
    uint8_t  controller_run_cpu;
    uint8_t  enable_qa_test;
    uint8_t  enable_bqb_test;
    uint8_t  enable_tx_cca;
    uint8_t  cca_rssi_thresh;
    uint8_t  sleep_en;
    uint8_t  coex_phy_coded_tx_rx_time_limit;
    uint8_t  dis_scan_backoff;
    uint8_t  ble_scan_classify_filter_enable;
    uint8_t  cca_drop_mode;
    int8_t   cca_low_tx_pwr;
    uint8_t  main_xtal_freq;
    uint32_t version_num;
    uint8_t  cpu_freq_mhz;
    uint8_t  ignore_wl_for_direct_adv;
    uint8_t  enable_pcl;
    uint8_t  csa2_select;
    uint32_t config_magic;
} zen_bt_cfg_t;

// External symbols provided by libble_app.a
extern int  esp_register_ext_funcs(struct ext_funcs_t *funcs);
extern int  esp_register_npl_funcs(struct npl_funcs_t *funcs);
extern int  ble_osi_coex_funcs_register(struct osi_coex_funcs_t *funcs);
extern int  esp_ble_register_bb_funcs(void);
extern int  r_ble_controller_init(zen_bt_cfg_t *cfg);
extern int  r_ble_controller_enable(uint8_t mode);
extern int  r_esp_ble_msys_init(uint16_t sz1, uint16_t sz2, uint16_t cnt1, uint16_t cnt2, uint8_t from_heap);
extern int  r_esp_ble_ll_set_public_addr(const uint8_t *addr);
extern char *ble_controller_get_compile_version(void);

typedef int (*ble_hci_rx_evt_fn)(uint8_t *hci_ev, void *arg);
typedef int (*ble_hci_rx_acl_fn)(void *om, void *arg);
extern void     r_ble_hci_trans_cfg_hs(ble_hci_rx_evt_fn evt_cb, void *evt_arg,
                                       ble_hci_rx_acl_fn acl_cb, void *acl_arg);
extern uint8_t *r_ble_hci_trans_buf_alloc(int type);
extern void     r_ble_hci_trans_buf_free(uint8_t *buf);
extern int      r_ble_hci_trans_hs_cmd_tx(uint8_t *cmd);
extern int      r_ble_hci_trans_hs_acl_tx(void *om);
extern void    *r_os_msys_get_pkthdr(uint16_t dsize, uint16_t user_hdr_len);
extern int      r_os_mbuf_append(void *om, const void *data, uint16_t len);
extern uint16_t r_os_mbuf_len(const void *om);
extern int      r_os_mbuf_copydata(const void *om, int off, int len, void *dst);
extern void     r_os_mbuf_free_chain(void *om);

// ===========================================================================
// NimBLE Porting Layer (NPL) Implemented Directly on ZenRTOS Primitives
// ===========================================================================
typedef struct npl_ev_impl {
    ble_npl_event_fn   *fn;
    void               *arg;
    struct ble_npl_event *wrapper;
    struct npl_ev_impl *next;
    bool                queued;
} npl_ev_impl_t;

typedef struct {
    npl_ev_impl_t *head;
    npl_ev_impl_t *tail;
    rtos_sem_t     sem;
} npl_evq_impl_t;

typedef struct {
    rtos_timer_t          timer;
    struct ble_npl_event  ev;
    struct ble_npl_eventq *evq;
    uint32_t              expire_tick;
    bool                  active;
} npl_co_impl_t;

static bool znpl_os_started(void) { return true; }
static void *znpl_get_cur_task(void) { return rtos_get_current_task(); }

static void znpl_ev_init(struct ble_npl_event *ev, ble_npl_event_fn *fn, void *arg) {
    if (!ev) return;
    npl_ev_impl_t *e = (npl_ev_impl_t *)ev->event;
    if (!e) {
        e = (npl_ev_impl_t *)wifi_heap_calloc(1, sizeof(npl_ev_impl_t));
        ev->event = e;
    }
    if (e) {
        e->fn      = fn;
        e->arg     = arg;
        e->wrapper = ev;
        e->queued  = false;
        e->next    = NULL;
    }
}
static void znpl_ev_deinit(struct ble_npl_event *ev) {
    if (ev && ev->event) {
        wifi_heap_free(ev->event);
        ev->event = NULL;
    }
}
static void znpl_ev_reset(struct ble_npl_event *ev) {
    if (ev && ev->event) ((npl_ev_impl_t *)ev->event)->queued = false;
}
static bool znpl_ev_is_queued(struct ble_npl_event *ev) {
    return (ev && ev->event) ? ((npl_ev_impl_t *)ev->event)->queued : false;
}
static void *znpl_ev_get_arg(struct ble_npl_event *ev) {
    return (ev && ev->event) ? ((npl_ev_impl_t *)ev->event)->arg : NULL;
}
static void znpl_ev_set_arg(struct ble_npl_event *ev, void *arg) {
    if (ev && ev->event) ((npl_ev_impl_t *)ev->event)->arg = arg;
}
static void znpl_ev_run(struct ble_npl_event *ev) {
    if (ev && ev->event) {
        npl_ev_impl_t *e = (npl_ev_impl_t *)ev->event;
        if (e->fn) e->fn(ev);
    }
}

static void znpl_evq_init(struct ble_npl_eventq *evq) {
    if (!evq) return;
    npl_evq_impl_t *q = (npl_evq_impl_t *)wifi_heap_calloc(1, sizeof(npl_evq_impl_t));
    if (q) {
        rtos_sem_init(&q->sem, 0, 64);
        evq->eventq = q;
    }
}
static void znpl_evq_deinit(struct ble_npl_eventq *evq) {
    if (evq && evq->eventq) {
        wifi_heap_free(evq->eventq);
        evq->eventq = NULL;
    }
}
static bool znpl_evq_is_empty(struct ble_npl_eventq *evq) {
    if (!evq || !evq->eventq) return true;
    return ((npl_evq_impl_t *)evq->eventq)->head == NULL;
}
static void znpl_evq_put_internal(struct ble_npl_eventq *evq, struct ble_npl_event *ev, bool front) {
    if (!evq || !evq->eventq || !ev || !ev->event) return;
    npl_evq_impl_t *q = (npl_evq_impl_t *)evq->eventq;
    npl_ev_impl_t  *e = (npl_ev_impl_t *)ev->event;
    uint32_t flags = rtos_irq_save();
    if (e->queued) {
        rtos_irq_restore(flags);
        return;
    }
    e->queued = true;
    if (front) {
        e->next = q->head;
        q->head = e;
        if (!q->tail) q->tail = e;
    } else {
        e->next = NULL;
        if (q->tail) q->tail->next = e;
        else q->head = e;
        q->tail = e;
    }
    rtos_irq_restore(flags);

    if (g_isr_nest_depth > 0) {
        bool woken = false;
        rtos_sem_signal_from_isr(&q->sem, &woken);
    } else {
        rtos_sem_signal(&q->sem);
    }
}
static void znpl_evq_put(struct ble_npl_eventq *evq, struct ble_npl_event *ev) {
    znpl_evq_put_internal(evq, ev, false);
}
static void znpl_evq_put_front(struct ble_npl_eventq *evq, struct ble_npl_event *ev) {
    znpl_evq_put_internal(evq, ev, true);
}
static void znpl_evq_remove(struct ble_npl_eventq *evq, struct ble_npl_event *ev) {
    if (!evq || !evq->eventq || !ev || !ev->event) return;
    npl_evq_impl_t *q = (npl_evq_impl_t *)evq->eventq;
    npl_ev_impl_t  *e = (npl_ev_impl_t *)ev->event;
    uint32_t flags = rtos_irq_save();
    if (e->queued) {
        npl_ev_impl_t *prev = NULL, *cur = q->head;
        while (cur) {
            if (cur == e) {
                if (prev) prev->next = cur->next;
                else q->head = cur->next;
                if (q->tail == cur) q->tail = prev;
                e->next = NULL;
                e->queued = false;
                break;
            }
            prev = cur;
            cur = cur->next;
        }
    }
    rtos_irq_restore(flags);
}
static struct ble_npl_event *znpl_evq_get(struct ble_npl_eventq *evq, ble_npl_time_t tmo) {
    if (!evq || !evq->eventq) return NULL;
    npl_evq_impl_t *q = (npl_evq_impl_t *)evq->eventq;
    while (1) {
        uint32_t flags = rtos_irq_save();
        npl_ev_impl_t *e = q->head;
        if (e) {
            q->head = e->next;
            if (!q->head) q->tail = NULL;
            e->next   = NULL;
            e->queued = false;
            rtos_irq_restore(flags);
            return e->wrapper;
        }
        rtos_irq_restore(flags);
        if (tmo == 0) return NULL;
        uint32_t wait = (tmo == 0xFFFFFFFFU) ? RTOS_WAIT_FOREVER : tmo;
        if (!rtos_sem_wait(&q->sem, wait)) return NULL;
    }
}

static ble_npl_error_t znpl_mutex_init(struct ble_npl_mutex *mu) {
    if (!mu) return -1;
    rtos_mutex_t *m = (rtos_mutex_t *)wifi_heap_calloc(1, sizeof(rtos_mutex_t));
    if (!m) return -1;
    rtos_mutex_init(m);
    mu->mutex = m;
    return 0;
}
static ble_npl_error_t znpl_mutex_deinit(struct ble_npl_mutex *mu) {
    if (mu && mu->mutex) { wifi_heap_free(mu->mutex); mu->mutex = NULL; }
    return 0;
}
static ble_npl_error_t znpl_mutex_pend(struct ble_npl_mutex *mu, ble_npl_time_t tmo) {
    if (!mu || !mu->mutex) return -1;
    uint32_t w = (tmo == 0xFFFFFFFFU) ? RTOS_WAIT_FOREVER : tmo;
    return rtos_mutex_lock((rtos_mutex_t *)mu->mutex, w) ? 0 : 1;
}
static ble_npl_error_t znpl_mutex_release(struct ble_npl_mutex *mu) {
    if (!mu || !mu->mutex) return -1;
    rtos_mutex_unlock((rtos_mutex_t *)mu->mutex);
    return 0;
}

static ble_npl_error_t znpl_sem_init(struct ble_npl_sem *sem, uint16_t tokens) {
    if (!sem) return -1;
    rtos_sem_t *s = (rtos_sem_t *)wifi_heap_calloc(1, sizeof(rtos_sem_t));
    if (!s) return -1;
    rtos_sem_init(s, (int32_t)tokens, 64);
    sem->sem = s;
    return 0;
}
static ble_npl_error_t znpl_sem_deinit(struct ble_npl_sem *sem) {
    if (sem && sem->sem) { wifi_heap_free(sem->sem); sem->sem = NULL; }
    return 0;
}
static ble_npl_error_t znpl_sem_pend(struct ble_npl_sem *sem, ble_npl_time_t tmo) {
    if (!sem || !sem->sem) return -1;
    uint32_t w = (tmo == 0xFFFFFFFFU) ? RTOS_WAIT_FOREVER : tmo;
    return rtos_sem_wait((rtos_sem_t *)sem->sem, w) ? 0 : 1;
}
static ble_npl_error_t znpl_sem_release(struct ble_npl_sem *sem) {
    if (!sem || !sem->sem) return -1;
    if (g_isr_nest_depth > 0) {
        bool woken = false;
        rtos_sem_signal_from_isr((rtos_sem_t *)sem->sem, &woken);
    } else {
        rtos_sem_signal((rtos_sem_t *)sem->sem);
    }
    return 0;
}
static uint16_t znpl_sem_get_count(struct ble_npl_sem *sem) {
    return (sem && sem->sem) ? (uint16_t)((rtos_sem_t *)sem->sem)->count : 0U;
}

static void znpl_callout_cb(void *arg) {
    npl_co_impl_t *c = (npl_co_impl_t *)arg;
    if (!c) return;
    c->active = false;
    if (c->evq) {
        znpl_evq_put(c->evq, &c->ev);
    } else {
        znpl_ev_run(&c->ev);
    }
}
static int znpl_co_init(struct ble_npl_callout *co, struct ble_npl_eventq *evq,
                        ble_npl_event_fn *ev_cb, void *ev_arg) {
    if (!co) return -1;
    npl_co_impl_t *c = (npl_co_impl_t *)wifi_heap_calloc(1, sizeof(npl_co_impl_t));
    if (!c) return -1;
    c->evq = evq;
    znpl_ev_init(&c->ev, ev_cb, ev_arg);
    rtos_timer_init(&c->timer, znpl_callout_cb, c);
    co->co = c;
    return 0;
}
static ble_npl_error_t znpl_co_reset(struct ble_npl_callout *co, ble_npl_time_t ticks) {
    if (!co || !co->co) return -1;
    npl_co_impl_t *c = (npl_co_impl_t *)co->co;
    rtos_timer_stop(&c->timer);
    if (ticks == 0) {
        znpl_callout_cb(c);
        return 0;
    }
    c->active = true;
    c->expire_tick = rtos_get_tick() + ticks;
    rtos_timer_start(&c->timer, ticks, false);
    return 0;
}
static void znpl_co_stop(struct ble_npl_callout *co) {
    if (!co || !co->co) return;
    npl_co_impl_t *c = (npl_co_impl_t *)co->co;
    rtos_timer_stop(&c->timer);
    c->active = false;
}
static void znpl_co_deinit(struct ble_npl_callout *co) {
    if (!co || !co->co) return;
    npl_co_impl_t *c = (npl_co_impl_t *)co->co;
    rtos_timer_stop(&c->timer);
    znpl_ev_deinit(&c->ev);
    wifi_heap_free(c);
    co->co = NULL;
}
static void znpl_co_mem_reset(struct ble_npl_callout *co) { znpl_co_stop(co); }
static bool znpl_co_is_active(struct ble_npl_callout *co) {
    return (co && co->co) ? ((npl_co_impl_t *)co->co)->active : false;
}
static ble_npl_time_t znpl_co_get_ticks(struct ble_npl_callout *co) {
    return (co && co->co) ? ((npl_co_impl_t *)co->co)->expire_tick : 0U;
}
static uint32_t znpl_co_rem_ticks(struct ble_npl_callout *co, ble_npl_time_t now) {
    if (!co || !co->co) return 0U;
    npl_co_impl_t *c = (npl_co_impl_t *)co->co;
    int32_t diff = (int32_t)(c->expire_tick - now);
    return (diff > 0) ? (uint32_t)diff : 0U;
}
static void znpl_co_set_arg(struct ble_npl_callout *co, void *arg) {
    if (co && co->co) znpl_ev_set_arg(&((npl_co_impl_t *)co->co)->ev, arg);
}

static uint32_t znpl_time_get(void) { return rtos_get_tick(); }
static ble_npl_error_t znpl_ms_to_ticks(uint32_t ms, ble_npl_time_t *out) { if (out) *out = ms; return 0; }
static ble_npl_error_t znpl_ticks_to_ms(ble_npl_time_t t, uint32_t *out) { if (out) *out = t; return 0; }
static ble_npl_time_t znpl_ms_to_ticks32(uint32_t ms) { return ms; }
static uint32_t znpl_ticks_to_ms32(ble_npl_time_t t) { return t; }
static void znpl_time_delay(ble_npl_time_t t) { rtos_delay(t ? t : 1U); }
static void znpl_hw_set_isr(int n, uint32_t addr) { (void)n; (void)addr; }
static uint32_t znpl_enter_crit(void) { return rtos_irq_save(); }
static void znpl_exit_crit(uint32_t ctx) { rtos_irq_restore(ctx); }
static uint32_t znpl_time_forever(void) { return 0xFFFFFFFFU; }
static uint8_t znpl_in_crit(void) { return g_isr_nest_depth > 0 ? 1U : 0U; }

static struct npl_funcs_t s_zen_npl_funcs = {
    .p_ble_npl_os_started              = znpl_os_started,
    .p_ble_npl_get_current_task_id     = znpl_get_cur_task,
    .p_ble_npl_eventq_init             = znpl_evq_init,
    .p_ble_npl_eventq_deinit           = znpl_evq_deinit,
    .p_ble_npl_eventq_get              = znpl_evq_get,
    .p_ble_npl_eventq_put              = znpl_evq_put,
    .p_ble_npl_eventq_remove           = znpl_evq_remove,
    .p_ble_npl_event_run               = znpl_ev_run,
    .p_ble_npl_eventq_is_empty         = znpl_evq_is_empty,
    .p_ble_npl_event_init              = znpl_ev_init,
    .p_ble_npl_event_deinit            = znpl_ev_deinit,
    .p_ble_npl_event_reset             = znpl_ev_reset,
    .p_ble_npl_event_is_queued         = znpl_ev_is_queued,
    .p_ble_npl_event_get_arg           = znpl_ev_get_arg,
    .p_ble_npl_event_set_arg           = znpl_ev_set_arg,
    .p_ble_npl_mutex_init              = znpl_mutex_init,
    .p_ble_npl_mutex_deinit            = znpl_mutex_deinit,
    .p_ble_npl_mutex_pend              = znpl_mutex_pend,
    .p_ble_npl_mutex_release           = znpl_mutex_release,
    .p_ble_npl_sem_init                = znpl_sem_init,
    .p_ble_npl_sem_deinit              = znpl_sem_deinit,
    .p_ble_npl_sem_pend                = znpl_sem_pend,
    .p_ble_npl_sem_release             = znpl_sem_release,
    .p_ble_npl_sem_get_count           = znpl_sem_get_count,
    .p_ble_npl_callout_init            = znpl_co_init,
    .p_ble_npl_callout_reset           = znpl_co_reset,
    .p_ble_npl_callout_stop            = znpl_co_stop,
    .p_ble_npl_callout_deinit          = znpl_co_deinit,
    .p_ble_npl_callout_mem_reset       = znpl_co_mem_reset,
    .p_ble_npl_callout_is_active       = znpl_co_is_active,
    .p_ble_npl_callout_get_ticks       = znpl_co_get_ticks,
    .p_ble_npl_callout_remaining_ticks = znpl_co_rem_ticks,
    .p_ble_npl_callout_set_arg         = znpl_co_set_arg,
    .p_ble_npl_time_get                = znpl_time_get,
    .p_ble_npl_time_ms_to_ticks        = znpl_ms_to_ticks,
    .p_ble_npl_time_ticks_to_ms        = znpl_ticks_to_ms,
    .p_ble_npl_time_ms_to_ticks32      = znpl_ms_to_ticks32,
    .p_ble_npl_time_ticks_to_ms32      = znpl_ticks_to_ms32,
    .p_ble_npl_time_delay              = znpl_time_delay,
    .p_ble_npl_hw_set_isr              = znpl_hw_set_isr,
    .p_ble_npl_hw_enter_critical       = znpl_enter_crit,
    .p_ble_npl_hw_exit_critical        = znpl_exit_crit,
    .p_ble_npl_get_time_forever        = znpl_time_forever,
    .p_ble_npl_hw_is_in_critical       = znpl_in_crit,
    .p_ble_npl_eventq_put_to_front     = znpl_evq_put_front,
};

// ===========================================================================
// External & Coexistence Function Tables for libble_app.a
// ===========================================================================
static int zble_intr_alloc(int src, int flags, void (*fn)(void *), void *arg, void **h) {
    (void)flags;
    return bsp_plic_alloc_isr(src, 2, fn, arg, h);
}
static int zble_intr_free(void **h) {
    if (h && *h) { bsp_plic_free_isr(*h); *h = NULL; }
    return 0;
}
static int zble_task_create(void *fn, const char *name, uint32_t stack, void *param,
                            uint32_t prio, void *handle, uint32_t core) {
    (void)core;
    return bsp_osi_task_create(fn, name ? name : "ble_ll", stack, param, prio, handle);
}
static void zble_osi_assert(const uint32_t ln, const char *fn, uint32_t p1, uint32_t p2) {
    char buf[96];
    snprintf(buf, sizeof(buf), "[ble] LL ASSERT %s:%u (%x, %x)\n",
             fn ? fn : "?", (unsigned)ln, (unsigned)p1, (unsigned)p2);
    bsp_uart_puts(buf);
}
static uint32_t zble_random(void) {
    return *(volatile uint32_t *)0x600B2800UL ^ rtos_get_tick();
}
static int zble_ecc_stub_kp(uint8_t *pub, uint8_t *priv) { (void)pub; (void)priv; return -1; }
static int zble_ecc_stub_dh(const uint8_t *x, const uint8_t *y, const uint8_t *p, uint8_t *d) {
    (void)x; (void)y; (void)p; (void)d; return -1;
}
static void zble_reset_rpa(void) {}

static struct ext_funcs_t s_zen_ext_funcs = {
    .ext_version            = 0x20240422U,
    ._esp_intr_alloc        = zble_intr_alloc,
    ._esp_intr_free         = zble_intr_free,
    ._malloc                = wifi_heap_malloc,
    ._free                  = wifi_heap_free,
    ._task_create           = zble_task_create,
    ._task_delete           = bsp_osi_task_delete,
    ._osi_assert            = zble_osi_assert,
    ._os_random             = zble_random,
    ._ecc_gen_key_pair      = zble_ecc_stub_kp,
    ._ecc_gen_dh_key        = zble_ecc_stub_dh,
    ._esp_reset_rpa_moudle  = zble_reset_rpa,
    .magic                  = 0xA5A5A5A5U,
};

static void zble_coex_sleep_set(bool s) { (void)s; }
static int  zble_coex_dyn_prio(bool *lo, bool *hi) {
    if (lo) *lo = false;
    if (hi) *hi = false;
    return 0;
}
static void zble_coex_bit_set(uint32_t t, uint32_t s) { (void)t; (void)s; }
static void zble_coex_bit_clr(uint32_t t, uint32_t s) { (void)t; (void)s; }

static struct osi_coex_funcs_t s_zen_coex_funcs = {
    ._magic                         = 0xFADEBEADU,
    ._version                       = 0x00010006U,
    ._coex_wifi_sleep_set           = zble_coex_sleep_set,
    ._coex_core_ble_conn_dyn_prio_get = zble_coex_dyn_prio,
    ._coex_schm_status_bit_set      = zble_coex_bit_set,
    ._coex_schm_status_bit_clear    = zble_coex_bit_clr,
};

// ===========================================================================
// Synchronous VHCI Command/Event Bridge (Phase B1)
// ===========================================================================
static bool       g_ble_inited = false;
static rtos_sem_t g_hci_cmd_sem;
static uint16_t   g_hci_wait_opcode = 0;
static uint8_t    g_hci_rsp_buf[64];
static uint8_t    g_hci_rsp_len = 0;
static uint32_t   g_hci_evt_cnt = 0;
static uint32_t   g_hci_acl_cnt = 0;
typedef void (*ble_evt_host_cb_t)(const uint8_t *ev, uint16_t len);
typedef void (*ble_acl_host_cb_t)(const uint8_t *acl, uint16_t len);
static ble_evt_host_cb_t g_ble_evt_host_cb = NULL;
static ble_acl_host_cb_t g_ble_acl_host_cb = NULL;
static uint8_t           g_ble_acl_rx_buf[260];

void ble_drv_set_evt_cb(void *cb) {
    g_ble_evt_host_cb = (ble_evt_host_cb_t)cb;
}

void ble_drv_set_acl_cb(void *cb) {
    g_ble_acl_host_cb = (ble_acl_host_cb_t)cb;
}

static int ble_hci_evt_rx_cb(uint8_t *hci_ev, void *arg) {
    (void)arg;
    if (!hci_ev) return 0;
    g_hci_evt_cnt++;
    uint8_t evt_code = hci_ev[0];
    uint8_t plen     = hci_ev[1];

    // HCI Command Complete (0x0E): [num_pkts, op_lo, op_hi, status, params...]
    // HCI Command Status   (0x0F): [status, num_pkts, op_lo, op_hi]
    bool is_cmd_rsp = false;
    uint16_t op = 0;
    if (evt_code == 0x0EU && plen >= 4U) {
        op = (uint16_t)hci_ev[3] | ((uint16_t)hci_ev[4] << 8);
        is_cmd_rsp = true;
    } else if (evt_code == 0x0FU && plen >= 4U) {
        op = (uint16_t)hci_ev[4] | ((uint16_t)hci_ev[5] << 8);
        is_cmd_rsp = true;
    }

    if (is_cmd_rsp) {
        if (op == g_hci_wait_opcode) {
            uint8_t copy = (plen + 2U < sizeof(g_hci_rsp_buf)) ? (uint8_t)(plen + 2U) : (uint8_t)sizeof(g_hci_rsp_buf);
            memcpy(g_hci_rsp_buf, hci_ev, copy);
            g_hci_rsp_len = copy;
            g_hci_wait_opcode = 0;
            if (g_isr_nest_depth > 0) {
                bool woken = false;
                rtos_sem_signal_from_isr(&g_hci_cmd_sem, &woken);
            } else {
                rtos_sem_signal(&g_hci_cmd_sem);
            }
        }
    } else if (g_ble_evt_host_cb) {
        g_ble_evt_host_cb(hci_ev, (uint16_t)(plen + 2U));
    }
    r_ble_hci_trans_buf_free(hci_ev);
    return 0;
}

static int ble_hci_acl_rx_cb(void *om, void *arg) {
    (void)arg;
    g_hci_acl_cnt++;
    if (om) {
        if (g_ble_acl_host_cb) {
            uint16_t total = r_os_mbuf_len(om);
            if (total > sizeof(g_ble_acl_rx_buf)) {
                total = (uint16_t)sizeof(g_ble_acl_rx_buf);
            }
            if (total >= 4U && r_os_mbuf_copydata(om, 0, total, g_ble_acl_rx_buf) == 0) {
                g_ble_acl_host_cb(g_ble_acl_rx_buf, total);
            }
        }
        r_os_mbuf_free_chain(om);
    }
    return 0;
}

int32_t ble_drv_acl_tx(const uint8_t *acl, uint16_t len) {
    if (!g_ble_inited || !acl || len < 4U) return -1;
    void *om = r_os_msys_get_pkthdr(len, 16);
    if (!om) return -2;
    if (r_os_mbuf_append(om, acl, len) != 0) {
        r_os_mbuf_free_chain(om);
        return -3;
    }
    int rc = r_ble_hci_trans_hs_acl_tx(om);
    if (rc != 0) {
        r_os_mbuf_free_chain(om);
        return -4;
    }
    return 0;
}

// Non-blocking HCI Command TX (safe to call from ble_ll event callbacks, e.g. LTK Request Reply)
int32_t ble_drv_hci_cmd_async(uint16_t opcode, const uint8_t *params, uint8_t plen) {
    if (!g_ble_inited) return -1;
    uint8_t *cmd = r_ble_hci_trans_buf_alloc(3); // BLE_HCI_TRANS_BUF_CMD = 3
    if (!cmd) return -2;
    cmd[0] = (uint8_t)(opcode & 0xFFU);
    cmd[1] = (uint8_t)(opcode >> 8);
    cmd[2] = plen;
    if (plen > 0 && params) memcpy(cmd + 3, params, plen);
    return (r_ble_hci_trans_hs_cmd_tx(cmd) == 0) ? 0 : -3;
}

// Send an HCI Command and wait for Command Complete (0x0E) or Command Status (0x0F)
int32_t ble_drv_hci_cmd_sync(uint16_t opcode, const uint8_t *params, uint8_t plen,
                             uint8_t *rsp_out, uint8_t rsp_cap, uint32_t timeout_ms) {
    if (!g_ble_inited) return -1;
    uint8_t *cmd = r_ble_hci_trans_buf_alloc(3); // BLE_HCI_TRANS_BUF_CMD = 3
    if (!cmd) return -2;

    cmd[0] = (uint8_t)(opcode & 0xFFU);
    cmd[1] = (uint8_t)(opcode >> 8);
    cmd[2] = plen;
    if (plen > 0 && params) memcpy(cmd + 3, params, plen);

    g_hci_rsp_len     = 0;
    g_hci_wait_opcode = opcode;
    rtos_sem_init(&g_hci_cmd_sem, 0, 1);

    int rc = r_ble_hci_trans_hs_cmd_tx(cmd);
    if (rc != 0) {
        g_hci_wait_opcode = 0;
        return -3;
    }
    if (!rtos_sem_wait(&g_hci_cmd_sem, timeout_ms)) {
        g_hci_wait_opcode = 0;
        return -4; // Timeout
    }
    if (rsp_out && rsp_cap > 0) {
        uint8_t n = (g_hci_rsp_len < rsp_cap) ? g_hci_rsp_len : rsp_cap;
        memcpy(rsp_out, g_hci_rsp_buf, n);
    }
    return (int32_t)g_hci_rsp_len;
}

int32_t ble_drv_init(void) {
    if (g_ble_inited) return 0;

    if (esp_register_ext_funcs(&s_zen_ext_funcs) != 0) return -1;
    if (esp_register_npl_funcs(&s_zen_npl_funcs) != 0) return -2;

    bsp_modem_phy_bt_enable();

    if (ble_osi_coex_funcs_register(&s_zen_coex_funcs) != 0) return -3;
    if (esp_ble_register_bb_funcs() != 0) return -4;

    zen_bt_cfg_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.config_version                    = 0x20240422U;
    cfg.ble_ll_resolv_list_size           = 4;
    cfg.ble_hci_evt_hi_buf_count          = 16;
    cfg.ble_hci_evt_lo_buf_count          = 8;
    cfg.ble_ll_sync_list_cnt              = 5;
    cfg.ble_ll_sync_cnt                   = 1;
    cfg.ble_ll_rsp_dup_list_count         = 20;
    cfg.ble_ll_adv_dup_list_count         = 20;
    cfg.ble_ll_tx_pwr_dbm                 = 9;
    cfg.rtc_freq                          = 100000ULL;
    cfg.ble_ll_sca                        = 60;
    cfg.ble_ll_scan_phy_number            = 1;
    cfg.ble_ll_conn_def_auth_pyld_tmo     = 3000;
    cfg.ble_ll_jitter_usecs               = 16;
    cfg.ble_ll_sched_max_adv_pdu_usecs    = 376;
    cfg.ble_ll_sched_direct_adv_max_usecs = 502;
    cfg.ble_ll_sched_adv_max_usecs        = 852;
    cfg.ble_scan_rsp_data_max_len         = 31;
    cfg.ble_ll_cfg_num_hci_cmd_pkts       = 1;
    cfg.ble_ll_ctrl_proc_timeout_ms       = 40000;
    cfg.nimble_max_connections            = 2;
    cfg.ble_whitelist_size                = 12;
    cfg.ble_acl_buf_size                  = 255;
    cfg.ble_acl_buf_count                 = 8;
    cfg.ble_hci_evt_buf_size              = 70;
    cfg.ble_multi_adv_instances           = 1;
    cfg.ble_ext_adv_max_size              = 31;
    cfg.controller_task_stack_size        = 4096;
    cfg.controller_task_prio              = 23;
    cfg.controller_run_cpu                = 0;
    cfg.main_xtal_freq                    = 40;
    cfg.cpu_freq_mhz                      = 160;
    cfg.csa2_select                       = 1;
    cfg.config_magic                      = 0x5A5AA5A5U;

    if (r_ble_controller_init(&cfg) != 0) return -5;
    if (r_esp_ble_msys_init(128, 256, 8, 8, 1) != 0) return -6;

    // Derive BLE public BD_ADDR = STA MAC + 2 (standard Espressif factory offset)
    uint8_t mac[6];
    wifi_drv_read_mac(mac);
    mac[5] = (uint8_t)(mac[5] + 2U);
    uint8_t le_mac[6] = { mac[5], mac[4], mac[3], mac[2], mac[1], mac[0] };
    r_esp_ble_ll_set_public_addr(le_mac);

    r_ble_hci_trans_cfg_hs(ble_hci_evt_rx_cb, NULL, ble_hci_acl_rx_cb, NULL);
    if (r_ble_controller_enable(1 /* ESP_BT_MODE_BLE */) != 0) return -7;

    // Yield so the newly spawned ble_ll controller task runs and registers its LL HCI cmd callback
    rtos_delay(50);

    g_ble_inited = true;

    // Issue HCI Reset (0x0C03) to verify live VHCI round-trip
    uint8_t rsp[16];
    if (ble_drv_hci_cmd_sync(0x0C03U, NULL, 0, rsp, sizeof(rsp), 1000) < 0) {
        return -8;
    }
    return 0;
}

bool ble_drv_is_inited(void) { return g_ble_inited; }

int32_t ble_drv_read_bd_addr(uint8_t out_mac[6]) {
    uint8_t rsp[16];
    int32_t n = ble_drv_hci_cmd_sync(0x1009U /* Read_BD_ADDR */, NULL, 0, rsp, sizeof(rsp), 1000);
    if (n < 12 || rsp[5] != 0) return -1;
    // HCI returns BD_ADDR in little-endian (rsp[6..11]) -> convert to standard MSB-first
    for (int i = 0; i < 6; i++) {
        out_mac[i] = rsp[11 - i];
    }
    return 0;
}

const char *ble_drv_get_version(void) {
    return ble_controller_get_compile_version();
}

uint32_t ble_drv_evt_count(void) { return g_hci_evt_cnt; }
uint32_t ble_drv_acl_count(void) { return g_hci_acl_cnt; }
