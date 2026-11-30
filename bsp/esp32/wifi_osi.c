// ZenRTOS ESP-WROOM-32 (ESP32 Xtensa LX6) Wi-Fi OSI Adapter, DPORT IRQ Router,
// 160 MHz BBPLL Clock Switch, PHY RF Calibration & ZenNet L2 Bridge (Phase 7)

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdarg.h>
#include "rtos.h"
#include "wifi_os_adapter.h"
#include "esp_wifi.h"
#include "phy.h"
#include "phy_init_data.h"
#include "wifi_wpa2.h"
#include "zen_net.h"

// ---------------------------------------------------------------------------
// External ZenRTOS, BSP, Heap & Libc Helpers
// ---------------------------------------------------------------------------
extern void     bsp_uart_puts(const char *s);
extern void     bsp_set_ccount_step(uint32_t step);
extern int      snprintf(char *buf, size_t cap, const char *fmt, ...);
extern int      vsnprintf(char *buf, size_t cap, const char *fmt, va_list ap);
extern void    *wifi_heap_malloc(size_t size);
extern void    *wifi_heap_calloc(size_t nmemb, size_t size);
extern void    *wifi_heap_realloc(void *ptr, size_t size);
extern void     wifi_heap_free(void *ptr);
extern uint32_t wifi_heap_free_bytes(void);
extern void    *memcpy(void *dst, const void *src, size_t n);
extern void    *memset(void *dst, int c, size_t n);
extern size_t   strlen(const char *s);
extern char    *strncpy(char *dst, const char *src, size_t n);
extern volatile uint32_t g_isr_nest_depth;

// ESP32 Mask ROM helpers (linked via esp32.rom.ld)
extern void     ets_delay_us(uint32_t us);
extern void     ets_update_cpu_frequency_rom(uint32_t ticks_per_us);
extern void     rom_i2c_writeReg(uint8_t block, uint8_t host_id, uint8_t reg_add, uint8_t data);

esp_event_base_t const WIFI_EVENT = "WIFI_EVENT";

__attribute__((section(".iram0.text")))
uint32_t esp_dport_access_reg_read(uint32_t reg) {
    return *(volatile uint32_t *)(uintptr_t)reg;
}

__attribute__((section(".iram0.text")))
uint32_t rtc_get_xtal(void) {
    return 40U; // ESP-WROOM-32 40 MHz crystal
}

void ets_update_cpu_frequency(uint32_t ticks_per_us) {
    ets_update_cpu_frequency_rom(ticks_per_us);
}

__attribute__((weak)) void btdm_rf_bb_reg_init(void) {}

// ESP32 libphy.a / librtc.a helpers
extern void     phy_init_param_set(uint8_t param);
extern void     phy_wakeup_init(void);
extern void     phy_close_rf(void);
extern void     phy_wifi_enable_set(uint8_t enable);
extern void     coex_bt_high_prio(void);

// ---------------------------------------------------------------------------
// ESP32 Hardware Registers (DPORT, RTC_CNTL, APB_CTRL, EFUSE, UART0, WDEV_RND)
// ---------------------------------------------------------------------------
#define DPORT_CPU_PER_CONF_REG      (*(volatile uint32_t *)0x3FF0003CUL)
#define DPORT_WIFI_CLK_EN_REG       (*(volatile uint32_t *)0x3FF000CCUL)
#define DPORT_CORE_RST_EN_REG       (*(volatile uint32_t *)0x3FF000D0UL)
#define DPORT_PRO_INTR_MAP_BASE     (0x3FF00104UL)

#define RTC_CNTL_OPTIONS0_REG       (*(volatile uint32_t *)0x3FF48000UL)
#define RTC_CNTL_CLK_CONF_REG       (*(volatile uint32_t *)0x3FF48070UL)
#define RTC_CNTL_REG                (*(volatile uint32_t *)0x3FF4807CUL)

#define APB_CTRL_TICK_CONF_REG      (*(volatile uint32_t *)0x3FF66004UL)
#define UART0_CLKDIV_REG            (*(volatile uint32_t *)0x3FF40014UL)

#define EFUSE_BLK0_RDATA1_REG       (*(volatile uint32_t *)0x3FF5A004UL)
#define EFUSE_BLK0_RDATA2_REG       (*(volatile uint32_t *)0x3FF5A008UL)
#define WDEV_RND_REG                (*(volatile uint32_t *)0x3FF75144UL)

// ---------------------------------------------------------------------------
// Auto-Reconnect & Net Tick Timer State
// ---------------------------------------------------------------------------
static rtos_timer_t      s_net_tick_timer;
static volatile bool     g_autoreconnect   = true;
static volatile bool     g_user_disconnect = false;
static volatile uint32_t g_reconn_next_ms  = 0;
static volatile uint32_t g_reconn_delay_ms = 1000;
static volatile int32_t  g_wifi_state      = 0; // 0=UNINIT, 1=IDLE, 2=SCANNING, 3=CONNECTING, 4=CONNECTED
static char              g_wifi_ssid[33];

extern esp_err_t esp_wifi_connect_internal(void);

static void wifi_net_tick_cb(void *arg) {
    (void)arg;
    uint32_t now = rtos_get_tick();
    zen_net_tick(now);
    if (g_autoreconnect && !g_user_disconnect && g_wifi_state == 1 &&
        g_wifi_ssid[0] != '\0' && g_reconn_next_ms != 0 &&
        (int32_t)(now - g_reconn_next_ms) >= 0) {
        g_reconn_next_ms = 0;
        g_wifi_state = 3;
        bsp_uart_puts("[wifi] Auto-reconnecting...\n");
        (void)esp_wifi_connect_internal();
    }
}

// ---------------------------------------------------------------------------
// Xtensa Level-1 Peripheral Interrupt Table (called from bsp_xtensa_irq_dispatch)
// ---------------------------------------------------------------------------
typedef void (*osi_isr_fn_t)(void *arg);

typedef struct {
    osi_isr_fn_t fn;
    void        *arg;
} osi_irq_entry_t;

static osi_irq_entry_t s_irq_table[32];

volatile uint32_t g_vhci_sw_pending = 0;
volatile uint32_t g_bt_irq5_cnt     = 0;
volatile uint32_t g_bt_irq8_cnt     = 0;

void bsp_wifi_irq_dispatch(uint32_t pending_mask) {
    for (uint32_t irq = 0; irq < 32U; irq++) {
        if ((pending_mask & (1UL << irq)) != 0U && s_irq_table[irq].fn != NULL) {
            if (irq == 7U) {
                if (!g_vhci_sw_pending) continue;
                g_vhci_sw_pending = 0U;
            } else if (irq == 5U) {
                g_bt_irq5_cnt++;
            } else if (irq == 8U) {
                g_bt_irq8_cnt++;
            }
            s_irq_table[irq].fn(s_irq_table[irq].arg);
        }
    }
}

// ---------------------------------------------------------------------------
// Hardware Helpers: Microsecond Clock, EFUSE Factory MAC & 160 MHz BBPLL
// ---------------------------------------------------------------------------
static int64_t bsp_timer_get_us(void) {
    return (int64_t)rtos_get_tick() * 1000LL;
}

void wifi_drv_read_mac(uint8_t mac_out[6]) {
    uint32_t lo = EFUSE_BLK0_RDATA1_REG;
    uint32_t hi = EFUSE_BLK0_RDATA2_REG;
    mac_out[0] = (uint8_t)((hi >> 8) & 0xFFU);
    mac_out[1] = (uint8_t)((hi >> 0) & 0xFFU);
    mac_out[2] = (uint8_t)((lo >> 24) & 0xFFU);
    mac_out[3] = (uint8_t)((lo >> 16) & 0xFFU);
    mac_out[4] = (uint8_t)((lo >> 8) & 0xFFU);
    mac_out[5] = (uint8_t)((lo >> 0) & 0xFFU);
}

static bool s_pll_160m_active = false;

static void bsp_esp32_switch_to_160mhz_pll(void) {
    if (s_pll_160m_active) return;
    uint32_t flags = rtos_irq_save();

    // 1. Power up BB_I2C, BBPLL_I2C, and BBPLL in RTC_CNTL_OPTIONS0_REG
    RTC_CNTL_OPTIONS0_REG &= ~((1UL << 6) | (1UL << 8) | (1UL << 10));

    // 2. Raise digital LDO bias for 160 MHz (DIG_DBIAS_80M_160M = 4 in bits 13:11)
    uint32_t rtc_reg = RTC_CNTL_REG;
    rtc_reg = (rtc_reg & ~(7UL << 11)) | (4UL << 11);
    RTC_CNTL_REG = rtc_reg;

    // 3. Configure 320 MHz BBPLL from 40 MHz XTAL via internal I2C (block 0x66, host 4)
    rom_i2c_writeReg(0x66, 4, 11, 0x43); // ENDIV5 = 320M
    rom_i2c_writeReg(0x66, 4, 9,  0x84); // BBADC_DSMP = 320M
    rom_i2c_writeReg(0x66, 4, 2,  0x00); // div_ref=0, div10_8=0, lref=0
    rom_i2c_writeReg(0x66, 4, 3,  0x20); // div7_0=32
    rom_i2c_writeReg(0x66, 4, 5,  0xC6); // bw=3, dcur=6
    ets_delay_us(200);

    // 4. Select 160 MHz CPU from 320 MHz PLL (CPUPERIOD_SEL = 1) & switch SOC_CLK_SEL = 1 (PLL)
    DPORT_CPU_PER_CONF_REG = (DPORT_CPU_PER_CONF_REG & ~3UL) | 1UL;
    APB_CTRL_TICK_CONF_REG = (APB_CTRL_TICK_CONF_REG & ~0xFFUL) | 79UL; // 80 MHz / 80 = 1 MHz REF_TICK
    RTC_CNTL_CLK_CONF_REG  = (RTC_CNTL_CLK_CONF_REG & ~(3UL << 27)) | (1UL << 27);
    ets_update_cpu_frequency(160);

    // 5. Re-program UART0 divider for APB_CLK = 80 MHz @ 115200 baud (80M*16/115200 = 11111 -> int=694, frac=7)
    UART0_CLKDIV_REG = 694UL | (7UL << 20);

    // 6. Update CCOMPARE0 1 kHz tick step for 160 MHz CPU (160,000 cycles = 1.000 ms)
    bsp_set_ccount_step(160000UL);

    s_pll_160m_active = true;
    rtos_irq_restore(flags);
}

// ---------------------------------------------------------------------------
// Generic Byte-Payload Queue (for wifi_osi_funcs_t._queue_*)
// ---------------------------------------------------------------------------
typedef struct {
    uint8_t    *buf;
    uint32_t    item_size;
    uint32_t    capacity;
    uint32_t    head;
    uint32_t    tail;
    uint32_t    count;
    rtos_sem_t  items_avail;
    rtos_sem_t  slots_free;
} osi_queue_t;

static void *osi_queue_create(uint32_t queue_len, uint32_t item_size) {
    if (queue_len == 0 || item_size == 0) return NULL;
    osi_queue_t *q = (osi_queue_t *)wifi_heap_calloc(1, sizeof(osi_queue_t));
    if (!q) return NULL;
    q->buf = (uint8_t *)wifi_heap_malloc(queue_len * item_size);
    if (!q->buf) {
        wifi_heap_free(q);
        return NULL;
    }
    q->item_size = item_size;
    q->capacity  = queue_len;
    rtos_sem_init(&q->items_avail, 0, (int32_t)queue_len);
    rtos_sem_init(&q->slots_free, (int32_t)queue_len, (int32_t)queue_len);
    return q;
}

static void osi_queue_delete(void *queue) {
    osi_queue_t *q = (osi_queue_t *)queue;
    if (!q) return;
    if (q->buf) wifi_heap_free(q->buf);
    wifi_heap_free(q);
}

static int32_t osi_queue_send(void *queue, void *item, uint32_t block_time_tick) {
    osi_queue_t *q = (osi_queue_t *)queue;
    if (!q || !item) return 0;
    if (!rtos_sem_wait(&q->slots_free, block_time_tick)) return 0;

    uint32_t flags = rtos_irq_save();
    memcpy(q->buf + (q->head * q->item_size), item, q->item_size);
    q->head = (q->head + 1U) % q->capacity;
    q->count++;
    rtos_irq_restore(flags);

    rtos_sem_signal(&q->items_avail);
    return 1;
}

static int32_t osi_queue_send_to_front(void *queue, void *item, uint32_t block_time_tick) {
    osi_queue_t *q = (osi_queue_t *)queue;
    if (!q || !item) return 0;
    if (!rtos_sem_wait(&q->slots_free, block_time_tick)) return 0;

    uint32_t flags = rtos_irq_save();
    q->tail = (q->tail + q->capacity - 1U) % q->capacity;
    memcpy(q->buf + (q->tail * q->item_size), item, q->item_size);
    q->count++;
    rtos_irq_restore(flags);

    rtos_sem_signal(&q->items_avail);
    return 1;
}

static int32_t osi_queue_send_from_isr(void *queue, void *item, void *hptw) {
    osi_queue_t *q = (osi_queue_t *)queue;
    if (!q || !item) return 0;

    uint32_t flags = rtos_irq_save();
    if (q->count >= q->capacity) {
        rtos_irq_restore(flags);
        return 0;
    }
    if (q->slots_free.count > 0) q->slots_free.count--;
    memcpy(q->buf + (q->head * q->item_size), item, q->item_size);
    q->head = (q->head + 1U) % q->capacity;
    q->count++;
    rtos_irq_restore(flags);

    bool woken = false;
    rtos_sem_signal_from_isr(&q->items_avail, &woken);
    if (hptw && woken) *(int32_t *)hptw = 1;
    return 1;
}

static int32_t osi_queue_recv(void *queue, void *item, uint32_t block_time_tick) {
    osi_queue_t *q = (osi_queue_t *)queue;
    if (!q || !item) return 0;
    if (!rtos_sem_wait(&q->items_avail, block_time_tick)) return 0;

    uint32_t flags = rtos_irq_save();
    memcpy(item, q->buf + (q->tail * q->item_size), q->item_size);
    q->tail = (q->tail + 1U) % q->capacity;
    q->count--;
    rtos_irq_restore(flags);

    rtos_sem_signal(&q->slots_free);
    return 1;
}

static uint32_t osi_queue_msg_waiting(void *queue) {
    osi_queue_t *q = (osi_queue_t *)queue;
    return q ? q->count : 0;
}

// ---------------------------------------------------------------------------
// Event Group & Software Timer Side-Table
// ---------------------------------------------------------------------------
typedef struct {
    volatile uint32_t bits;
    rtos_sem_t        notify;
} osi_event_group_t;

static void *osi_event_group_create(void) {
    osi_event_group_t *eg = (osi_event_group_t *)wifi_heap_calloc(1, sizeof(osi_event_group_t));
    if (eg) rtos_sem_init(&eg->notify, 0, 1);
    return eg;
}

static void osi_event_group_delete(void *event) {
    wifi_heap_free(event);
}

static uint32_t osi_event_group_set_bits(void *event, uint32_t bits) {
    osi_event_group_t *eg = (osi_event_group_t *)event;
    if (!eg) return 0;
    uint32_t flags = rtos_irq_save();
    eg->bits |= bits;
    uint32_t v = eg->bits;
    rtos_irq_restore(flags);
    rtos_sem_signal(&eg->notify);
    return v;
}

static uint32_t osi_event_group_clear_bits(void *event, uint32_t bits) {
    osi_event_group_t *eg = (osi_event_group_t *)event;
    if (!eg) return 0;
    uint32_t flags = rtos_irq_save();
    uint32_t prev = eg->bits;
    eg->bits &= ~bits;
    rtos_irq_restore(flags);
    return prev;
}

static uint32_t osi_event_group_wait_bits(void *event, uint32_t wait_bits, int clear_on_exit,
                                          int wait_all, uint32_t block_time_tick) {
    osi_event_group_t *eg = (osi_event_group_t *)event;
    if (!eg) return 0;
    uint32_t start = rtos_get_tick();
    while (1) {
        uint32_t flags = rtos_irq_save();
        uint32_t cur = eg->bits;
        bool met = wait_all ? ((cur & wait_bits) == wait_bits) : ((cur & wait_bits) != 0);
        if (met) {
            if (clear_on_exit) eg->bits &= ~wait_bits;
            rtos_irq_restore(flags);
            return cur;
        }
        rtos_irq_restore(flags);
        if (block_time_tick == 0) return cur;
        if (block_time_tick != RTOS_WAIT_FOREVER && (rtos_get_tick() - start) >= block_time_tick) {
            return eg->bits;
        }
        rtos_sem_wait(&eg->notify, 1);
    }
}

#define MAX_OSI_TIMERS 48
typedef struct {
    void         *ptimer_key;
    rtos_timer_t  rt;
} osi_timer_slot_t;

static osi_timer_slot_t s_timer_slots[MAX_OSI_TIMERS];

static rtos_timer_t *osi_find_or_alloc_timer(void *ptimer, bool alloc_if_missing) {
    if (!ptimer) return NULL;
    for (int i = 0; i < MAX_OSI_TIMERS; i++) {
        if (s_timer_slots[i].ptimer_key == ptimer) return &s_timer_slots[i].rt;
    }
    if (!alloc_if_missing) return NULL;
    for (int i = 0; i < MAX_OSI_TIMERS; i++) {
        if (s_timer_slots[i].ptimer_key == NULL) {
            s_timer_slots[i].ptimer_key = ptimer;
            rtos_timer_init(&s_timer_slots[i].rt, NULL, NULL);
            return &s_timer_slots[i].rt;
        }
    }
    return NULL;
}

static void osi_timer_setfn(void *ptimer, void *pfunction, void *parg) {
    rtos_timer_t *rt = osi_find_or_alloc_timer(ptimer, true);
    if (rt) rtos_timer_init(rt, (rtos_timer_cb_t)pfunction, parg);
}

static void osi_timer_arm(void *ptimer, uint32_t tmout_ms, bool repeat) {
    rtos_timer_t *rt = osi_find_or_alloc_timer(ptimer, false);
    if (rt) rtos_timer_start(rt, tmout_ms ? tmout_ms : 1U, repeat);
}

static void osi_timer_arm_us(void *ptimer, uint32_t us, bool repeat) {
    uint32_t ms = (us + 999U) / 1000U;
    osi_timer_arm(ptimer, ms ? ms : 1U, repeat);
}

static void osi_timer_disarm(void *ptimer) {
    rtos_timer_t *rt = osi_find_or_alloc_timer(ptimer, false);
    if (rt) rtos_timer_stop(rt);
}

static void osi_timer_done(void *ptimer) {
    if (!ptimer) return;
    for (int i = 0; i < MAX_OSI_TIMERS; i++) {
        if (s_timer_slots[i].ptimer_key == ptimer) {
            rtos_timer_stop(&s_timer_slots[i].rt);
            s_timer_slots[i].ptimer_key = NULL;
            break;
        }
    }
}

// ---------------------------------------------------------------------------
// Wi-Fi OSI Primitives (Interrupts, Locks, Semaphores, Mutexes, Tasks, TRNG)
// ---------------------------------------------------------------------------
static bool osi_env_is_chip(void) { return true; }

static void osi_set_intr(int32_t cpu_no, uint32_t intr_source, uint32_t intr_num, int32_t intr_prio) {
    (void)cpu_no;
    (void)intr_prio;
    volatile uint32_t *map_reg = (volatile uint32_t *)(DPORT_PRO_INTR_MAP_BASE + (intr_source * 4UL));
    *map_reg = intr_num & 31U;
}

static void osi_clear_intr(uint32_t intr_source, uint32_t intr_num) {
    (void)intr_source;
    uint32_t mask = 1UL << (intr_num & 31U);
    __asm__ volatile ("wsr %0, intclear\n\trsync" :: "r"(mask));
}

void bsp_xtensa_set_isr(int32_t n, void *f, void *arg) {
    uint32_t idx = (uint32_t)n & 31U;
    s_irq_table[idx].fn  = (osi_isr_fn_t)f;
    s_irq_table[idx].arg = arg;
}

void bsp_xtensa_ints_on(uint32_t mask) {
    uint32_t flags = rtos_irq_save();
    uint32_t en;
    __asm__ volatile ("rsr %0, intenable" : "=r"(en));
    en |= mask;
    __asm__ volatile ("wsr %0, intenable\n\trsync" :: "r"(en));
    rtos_irq_restore(flags);
}

static void osi_set_isr(int32_t n, void *f, void *arg) {
    bsp_xtensa_set_isr(n, f, arg);
}

static void osi_ints_on(uint32_t mask) {
    bsp_xtensa_ints_on(mask);
}

static void osi_ints_off(uint32_t mask) {
    uint32_t flags = rtos_irq_save();
    uint32_t en;
    __asm__ volatile ("rsr %0, intenable" : "=r"(en));
    en &= ~mask;
    __asm__ volatile ("wsr %0, intenable\n\trsync" :: "r"(en));
    rtos_irq_restore(flags);
}

static bool osi_is_from_isr(void) { return g_isr_nest_depth > 0; }

static uint32_t s_dummy_spinlock = 1;
static void *osi_spin_lock_create(void) { return &s_dummy_spinlock; }
static void  osi_spin_lock_delete(void *lock) { (void)lock; }
static uint32_t osi_wifi_int_disable(void *mux) { (void)mux; return rtos_irq_save(); }
static void     osi_wifi_int_restore(void *mux, uint32_t tmp) { (void)mux; rtos_irq_restore(tmp); }
static void     osi_task_yield_from_isr(void) { rtos_schedule(); }

static void *osi_semphr_create(uint32_t max, uint32_t init) {
    rtos_sem_t *s = (rtos_sem_t *)wifi_heap_calloc(1, sizeof(rtos_sem_t));
    if (s) rtos_sem_init(s, (int32_t)init, (int32_t)(max ? max : 1U));
    return s;
}
static void    osi_semphr_delete(void *s) { wifi_heap_free(s); }
static int32_t osi_semphr_take(void *s, uint32_t ticks) { return rtos_sem_wait((rtos_sem_t *)s, ticks) ? 1 : 0; }
static int32_t osi_semphr_give(void *s) {
    if (g_isr_nest_depth > 0) {
        bool woken = false;
        rtos_sem_signal_from_isr((rtos_sem_t *)s, &woken);
    } else {
        rtos_sem_signal((rtos_sem_t *)s);
    }
    return 1;
}

static rtos_sem_t s_thread_sems[RTOS_MAX_TASKS];
static bool       s_thread_sem_inited[RTOS_MAX_TASKS];

static void *osi_wifi_thread_semphr_get(void) {
    tcb_t *cur = rtos_get_current_task();
    uint32_t idx = (cur && cur->id > 0 && cur->id <= RTOS_MAX_TASKS) ? (cur->id - 1U) : 0U;
    if (!s_thread_sem_inited[idx]) {
        rtos_sem_init(&s_thread_sems[idx], 0, 1);
        s_thread_sem_inited[idx] = true;
    }
    return &s_thread_sems[idx];
}

static void *osi_mutex_create(void) {
    rtos_mutex_t *m = (rtos_mutex_t *)wifi_heap_calloc(1, sizeof(rtos_mutex_t));
    if (m) rtos_mutex_init(m);
    return m;
}
static void    osi_mutex_delete(void *m) { wifi_heap_free(m); }
static int32_t osi_mutex_lock(void *m)   { return rtos_mutex_lock((rtos_mutex_t *)m, RTOS_WAIT_FOREVER) ? 1 : 0; }
static int32_t osi_mutex_unlock(void *m) { rtos_mutex_unlock((rtos_mutex_t *)m); return 1; }

static int32_t osi_task_create_pinned(void *func, const char *name, uint32_t stack_depth,
                                      void *param, uint32_t prio, void *task_handle, uint32_t core_id) {
    (void)core_id;
    uint32_t words = (stack_depth + 3U) / 4U;
    if (words < 1024U) words = 1024U; // 4 KB min for Xtensa windowed calls
    if (words > 2048U) words = 2048U;
    uint32_t *stk = (uint32_t *)wifi_heap_malloc(words * 4U);
    if (!stk) return 0;
    uint32_t zen_prio = (prio >= 24U) ? 2U : (26U - prio);
    if (zen_prio < 2U) zen_prio = 2U;
    if (zen_prio > 28U) zen_prio = 28U;
    tcb_t *t = rtos_task_create_ex((rtos_task_func_t)func, param, zen_prio, stk, words, name ? name : "wifi");
    if (!t) {
        wifi_heap_free(stk);
        return 0;
    }
    if (task_handle) *(void **)task_handle = t;
    return 1;
}

static int32_t osi_task_create(void *func, const char *name, uint32_t stack_depth,
                               void *param, uint32_t prio, void *task_handle) {
    return osi_task_create_pinned(func, name, stack_depth, param, prio, task_handle, 0);
}

static void     osi_task_delete(void *h) { rtos_task_delete((tcb_t *)h); }
static void     osi_task_delay(uint32_t ticks) { rtos_delay(ticks ? ticks : 1U); }
static int32_t  osi_task_ms_to_tick(uint32_t ms) { return (int32_t)ms; }
static void    *osi_task_get_current(void) { return rtos_get_current_task(); }
static int32_t  osi_task_get_max_prio(void) { return 25; }
static void    *osi_zalloc(size_t size) { return wifi_heap_calloc(1, size); }

static uint32_t osi_rand(void) { return WDEV_RND_REG; }
static unsigned long osi_random(void) { return (unsigned long)WDEV_RND_REG; }
static int osi_get_random(uint8_t *buf, size_t len) {
    for (size_t i = 0; i < len; i++) {
        buf[i] = (uint8_t)(WDEV_RND_REG & 0xFFU);
    }
    return 0;
}

static int osi_read_mac(uint8_t *mac, unsigned int type) {
    wifi_drv_read_mac(mac);
    if (type == 1U) mac[5] += 1U;
    return 0;
}

// Critical section hooks called directly by libphy.a / librtc.a
uint32_t phy_enter_critical(void) { return rtos_irq_save(); }
void     phy_exit_critical(uint32_t level) { rtos_irq_restore(level); }
void     esp_rom_delay_us(uint32_t us) { ets_delay_us(us); }

// ---------------------------------------------------------------------------
// ESP32 Wi-Fi Clock, Reset & PHY Calibration
// ---------------------------------------------------------------------------
static bool s_wifi_clk_inited = false;
static bool s_phy_calibrated  = false;
static bool s_phy_enabled     = false;
static esp_phy_calibration_data_t *s_phy_cal_data = NULL;

static void osi_wifi_clock_enable(void) {
    bsp_esp32_switch_to_160mhz_pll();
    if (!s_wifi_clk_inited) {
        // Enable Wi-Fi MAC, Baseband, RF, PHY, and Coex clocks in DPORT_WIFI_CLK_EN_REG
        DPORT_WIFI_CLK_EN_REG |= 0x000003CFUL;
        s_wifi_clk_inited = true;
    }
}

static void osi_wifi_clock_disable(void) {}

static void osi_wifi_reset_mac(void) {
    DPORT_CORE_RST_EN_REG |= (1UL << 2);
    DPORT_CORE_RST_EN_REG &= ~(1UL << 2);
}

static void osi_phy_common_enable(void) {
    if (!s_phy_enabled) {
        osi_wifi_clock_enable();
        if (!s_phy_calibrated) {
            if (!s_phy_cal_data) {
                s_phy_cal_data = (esp_phy_calibration_data_t *)wifi_heap_calloc(1, sizeof(esp_phy_calibration_data_t));
            }
            if (s_phy_cal_data) {
                wifi_drv_read_mac(s_phy_cal_data->mac);
                (void)register_chipv7_phy(&phy_init_data, s_phy_cal_data, PHY_RF_CAL_FULL);
                s_phy_calibrated = true;
            }
        } else {
            phy_wakeup_init();
        }
        s_phy_enabled = true;
    }
    coex_bt_high_prio();
}

static void osi_phy_enable(void) {
    osi_phy_common_enable();
    phy_wifi_enable_set(1);
}

static void osi_phy_disable(void) {
    phy_wifi_enable_set(0);
    if (!s_phy_enabled) return;
    phy_close_rf();
    s_phy_enabled = false;
}

// Shared 160 MHz PLL + RF PHY + BT Clock + Coex pre-init hook for bsp/esp32/ble_osi.c
static bool s_coex_pre_inited = false;
static void bsp_esp32_coex_ensure_init(void);

void bsp_esp32_bt_clock_enable(void) {
    // 1. Enable 160 MHz PLL + Wi-Fi/BT common clocks + BT baseband/LC clocks
    osi_wifi_clock_enable();
    DPORT_WIFI_CLK_EN_REG |= (1UL << 11) | (1UL << 16) | (1UL << 17);
    // 2. Pulse BTBB (bit 3), BTMAC (bit 4), and RW_BTMAC (bit 9) resets
    uint32_t bt_rst = (1UL << 3) | (1UL << 4) | (1UL << 9);
    DPORT_CORE_RST_EN_REG |= bt_rst;
    DPORT_CORE_RST_EN_REG &= ~bt_rst;
    bsp_esp32_coex_ensure_init();
}

void bsp_esp32_bt_phy_enable(void) {
    // Calibrate/enable RF PHY + grant BT PTA high priority (must run AFTER btdm_controller_init!)
    osi_phy_common_enable();
}

static void osi_noop(void) {}
static int  osi_phy_country(const char *c) { (void)c; return 0; }
static int  osi_get_time(void *t) {
    if (t) {
        int64_t us = bsp_timer_get_us();
        uint32_t *tv = (uint32_t *)t;
        tv[0] = (uint32_t)(us / 1000000LL);
        tv[1] = (uint32_t)(us % 1000000LL);
    }
    return 0;
}

// ---------------------------------------------------------------------------
// L2 Ethernet II Bridge (ZenNet <-> ESP32 libnet80211)
// ---------------------------------------------------------------------------
typedef esp_err_t (*wifi_rxcb_t)(void *buffer, uint16_t len, void *eb);
typedef void (*wifi_l2_rx_fn_t)(const uint8_t *frame, uint16_t len);
typedef void (*wifi_l2_link_fn_t)(bool up);

extern esp_err_t esp_wifi_internal_reg_rxcb(wifi_interface_t ifx, wifi_rxcb_t fn);
extern esp_err_t esp_wifi_internal_tx(wifi_interface_t ifx, void *buffer, uint16_t len);
extern void      esp_wifi_internal_free_rx_buffer(void *buffer);

static volatile uint32_t g_l2_rx_frames = 0;
static volatile uint32_t g_l2_tx_frames = 0;
static wifi_l2_rx_fn_t   s_l2_rx_cb     = NULL;
static wifi_l2_link_fn_t s_l2_link_cb   = NULL;

static esp_err_t wifi_l2_rx_trampoline(void *buffer, uint16_t len, void *eb) {
    if (buffer && len >= 14U) {
        g_l2_rx_frames++;
        if (s_l2_rx_cb) s_l2_rx_cb((const uint8_t *)buffer, len);
    }
    if (eb) esp_wifi_internal_free_rx_buffer(eb);
    return 0;
}

void wifi_drv_set_l2_callbacks(wifi_l2_rx_fn_t rx_cb, wifi_l2_link_fn_t link_cb) {
    s_l2_rx_cb   = rx_cb;
    s_l2_link_cb = link_cb;
}

int32_t wifi_drv_eth_tx(const uint8_t *frame, uint16_t len) {
    if (!frame || len < 14U || g_wifi_state != 4) return -1;
    esp_err_t err = esp_wifi_internal_tx(WIFI_IF_STA, (void *)frame, len);
    if (err == 0) g_l2_tx_frames++;
    return (int32_t)err;
}

uint32_t wifi_drv_l2_rx_count(void) { return g_l2_rx_frames; }
uint32_t wifi_drv_l2_tx_count(void) { return g_l2_tx_frames; }

static int32_t osi_event_post(const char *base, int32_t id, void *data, size_t len, uint32_t wait) {
    (void)base; (void)wait;
    if (id == 2 || id == 1) {
        g_wifi_state = 1;
    } else if (id == 4) {
        g_wifi_state = 4;
        g_reconn_next_ms = 0;
        g_reconn_delay_ms = 1000;
        bsp_uart_puts("[wifi] Connected to AP (L2 link UP)\n");
        if (s_l2_link_cb) s_l2_link_cb(true);
    } else if (id == 5) {
        g_wifi_state = 1;
        wifi_wpa2_reset();
        uint8_t reason = 0;
        if (data && len >= sizeof(wifi_event_sta_disconnected_t)) {
            reason = ((const wifi_event_sta_disconnected_t *)data)->reason;
        }
        char msg[64];
        snprintf(msg, sizeof(msg), "[wifi] Disconnected from AP (reason=%u)\n", (unsigned)reason);
        bsp_uart_puts(msg);
        if (s_l2_link_cb) s_l2_link_cb(false);
        if (g_autoreconnect && !g_user_disconnect && g_wifi_ssid[0] != '\0') {
            g_reconn_next_ms = rtos_get_tick() + g_reconn_delay_ms;
            if (g_reconn_delay_ms < 10000U) {
                g_reconn_delay_ms *= 2U;
                if (g_reconn_delay_ms > 10000U) g_reconn_delay_ms = 10000U;
            }
        }
    }
    return 0;
}

// NVS stubs (Wi-Fi driver runs with nvs_enable = 0)
static int  osi_nvs_not_found_open(const char *n, unsigned int m, uint32_t *h) { (void)n; (void)m; (void)h; return 0x1102; }
static void osi_nvs_close(uint32_t h) { (void)h; }
static int  osi_nvs_err_i8(uint32_t h, const char *k, int8_t v) { (void)h; (void)k; (void)v; return 0x1102; }
static int  osi_nvs_get_i8(uint32_t h, const char *k, int8_t *v) { (void)h; (void)k; (void)v; return 0x1102; }
static int  osi_nvs_err_u8(uint32_t h, const char *k, uint8_t v) { (void)h; (void)k; (void)v; return 0x1102; }
static int  osi_nvs_get_u8(uint32_t h, const char *k, uint8_t *v) { (void)h; (void)k; (void)v; return 0x1102; }
static int  osi_nvs_err_u16(uint32_t h, const char *k, uint16_t v) { (void)h; (void)k; (void)v; return 0x1102; }
static int  osi_nvs_get_u16(uint32_t h, const char *k, uint16_t *v) { (void)h; (void)k; (void)v; return 0x1102; }
static int  osi_nvs_commit(uint32_t h) { (void)h; return 0; }
static int  osi_nvs_set_blob(uint32_t h, const char *k, const void *v, size_t l) { (void)h; (void)k; (void)v; (void)l; return 0x1102; }
static int  osi_nvs_get_blob(uint32_t h, const char *k, void *v, size_t *l) { (void)h; (void)k; (void)v; (void)l; return 0x1102; }
static int  osi_nvs_erase(uint32_t h, const char *k) { (void)h; (void)k; return 0; }

static void osi_log_writev(unsigned int level, const char *tag, const char *fmt, va_list args) {
    if (level > 2U) return;
    char buf[160];
    vsnprintf(buf, sizeof(buf), fmt, args);
    bsp_uart_puts("[");
    bsp_uart_puts(tag ? tag : "wifi");
    bsp_uart_puts("] ");
    bsp_uart_puts(buf);
}
static void osi_log_write(unsigned int level, const char *tag, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    osi_log_writev(level, tag, fmt, ap);
    va_end(ap);
}
static uint32_t osi_log_timestamp(void) { return rtos_get_tick(); }

// ---------------------------------------------------------------------------
// ESP32 libcoexist.a Adapter (exact CONFIG_IDF_TARGET_ESP32 v5.3.2 layout)
// ---------------------------------------------------------------------------
typedef struct {
    int32_t  _version;
    void   *(*_spin_lock_create)(void);
    void    (*_spin_lock_delete)(void *lock);
    uint32_t(*_int_disable)(void *mux);
    void    (*_int_enable)(void *mux, uint32_t tmp);
    void    (*_task_yield_from_isr)(void);
    void   *(*_semphr_create)(uint32_t max, uint32_t init);
    void    (*_semphr_delete)(void *semphr);
    int32_t (*_semphr_take_from_isr)(void *semphr, void *hptw);
    int32_t (*_semphr_give_from_isr)(void *semphr, void *hptw);
    int32_t (*_semphr_take)(void *semphr, uint32_t block_time_tick);
    int32_t (*_semphr_give)(void *semphr);
    int     (*_is_in_isr)(void);
    void   *(*_malloc_internal)(size_t size);
    void    (*_free)(void *p);
    int64_t (*_esp_timer_get_time)(void);
    bool    (*_env_is_chip)(void);
    void    (*_timer_disarm)(void *timer);
    void    (*_timer_done)(void *ptimer);
    void    (*_timer_setfn)(void *ptimer, void *pfunction, void *parg);
    void    (*_timer_arm_us)(void *ptimer, uint32_t us, bool repeat);
    int     (*_debug_matrix_init)(int event, int signal, bool rev);
    int     (*_xtal_freq_get)(void);
    int32_t  _magic;
} coex_adapter_funcs_t;

extern esp_err_t esp_coex_adapter_register(coex_adapter_funcs_t *funcs);
extern esp_err_t coex_pre_init(void);
extern int       coex_init(void);
extern void      coex_deinit(void);
extern int       coex_enable(void);
extern void      coex_disable(void);
extern uint32_t  coex_status_get(uint8_t type);
extern int       coex_wifi_request(uint32_t event, uint32_t latency, uint32_t duration);
extern int       coex_wifi_release(uint32_t event);
extern int       coex_event_duration_get(uint32_t event, uint32_t *duration);
extern int       coex_register_start_cb(int (*cb)(void));

static int osi_coex_pti_get(uint32_t event, uint8_t *pti) {
    (void)event;
    if (pti) *pti = 0;
    return 0;
}

static int32_t osi_semphr_take_from_isr(void *s, void *hptw) {
    (void)hptw;
    return rtos_sem_wait((rtos_sem_t *)s, 0) ? 1 : 0;
}
static int32_t osi_semphr_give_from_isr(void *s, void *hptw) {
    bool woken = false;
    rtos_sem_signal_from_isr((rtos_sem_t *)s, &woken);
    if (hptw && woken) *(int32_t *)hptw = 1;
    return 1;
}
static int osi_is_in_isr_int(void) { return g_isr_nest_depth > 0 ? 1 : 0; }
static int osi_coex_debug_matrix_noop(int e, int s, bool r) { (void)e; (void)s; (void)r; return 0; }
static int osi_xtal_freq_get(void) { return 40; }

coex_adapter_funcs_t g_coex_adapter_funcs = {
    ._version              = 2,
    ._spin_lock_create     = osi_spin_lock_create,
    ._spin_lock_delete     = osi_spin_lock_delete,
    ._int_disable          = osi_wifi_int_disable,
    ._int_enable           = osi_wifi_int_restore,
    ._task_yield_from_isr  = osi_task_yield_from_isr,
    ._semphr_create        = osi_semphr_create,
    ._semphr_delete        = osi_semphr_delete,
    ._semphr_take_from_isr = osi_semphr_take_from_isr,
    ._semphr_give_from_isr = osi_semphr_give_from_isr,
    ._semphr_take          = osi_semphr_take,
    ._semphr_give          = osi_semphr_give,
    ._is_in_isr            = osi_is_in_isr_int,
    ._malloc_internal      = wifi_heap_malloc,
    ._free                 = wifi_heap_free,
    ._esp_timer_get_time   = bsp_timer_get_us,
    ._env_is_chip          = osi_env_is_chip,
    ._timer_disarm         = osi_timer_disarm,
    ._timer_done           = osi_timer_done,
    ._timer_setfn          = osi_timer_setfn,
    ._timer_arm_us         = osi_timer_arm_us,
    ._debug_matrix_init    = osi_coex_debug_matrix_noop,
    ._xtal_freq_get        = osi_xtal_freq_get,
    ._magic                = (int32_t)0xDEADBEAF,
};

static uint32_t osi_coex_status(void) { return coex_status_get(0); }
static void     osi_coex_cond(uint32_t t, bool d) { (void)t; (void)d; }
static int      osi_coex_ch(uint8_t p, uint8_t s) { (void)p; (void)s; return 0; }
static void     osi_coex_schm_u32(uint32_t t, uint32_t s) { (void)t; (void)s; }
static int      osi_coex_schm_int(uint32_t v) { (void)v; return 0; }
static int      osi_coex_ok_void(void) { return 0; }
static uint32_t osi_coex_schm_get32(void) { return 0; }
static uint8_t  osi_coex_schm_get8(void) { return 0; }
static void    *osi_coex_schm_ptr(void) { return NULL; }
static int      osi_coex_schm_cb(int a, int (*cb)(int)) { (void)a; (void)cb; return 0; }
static int      osi_coex_flex_set(uint8_t v) { (void)v; return 0; }
static uint8_t  osi_coex_flex_get(void) { return 1; }

typedef struct { void *handle; } wifi_static_queue_compat_t;

static void *osi_wifi_create_queue_int(int len, int sz) {
    wifi_static_queue_compat_t *sq = (wifi_static_queue_compat_t *)wifi_heap_calloc(1, sizeof(wifi_static_queue_compat_t));
    if (!sq) return NULL;
    sq->handle = osi_queue_create((uint32_t)len, (uint32_t)sz);
    if (!sq->handle) { wifi_heap_free(sq); return NULL; }
    return sq;
}

static void osi_wifi_delete_queue_wrap(void *q) {
    wifi_static_queue_compat_t *sq = (wifi_static_queue_compat_t *)q;
    if (sq) { osi_queue_delete(sq->handle); wifi_heap_free(sq); }
}

// ---------------------------------------------------------------------------
// ESP32 wifi_osi_funcs_t Table (CONFIG_IDF_TARGET_ESP32)
// ---------------------------------------------------------------------------
wifi_osi_funcs_t g_wifi_osi_funcs = {
    ._version                                 = ESP_WIFI_OS_ADAPTER_VERSION,
    ._env_is_chip                             = osi_env_is_chip,
    ._set_intr                                = osi_set_intr,
    ._clear_intr                              = osi_clear_intr,
    ._set_isr                                 = osi_set_isr,
    ._ints_on                                 = osi_ints_on,
    ._ints_off                                = osi_ints_off,
    ._is_from_isr                             = osi_is_from_isr,
    ._spin_lock_create                        = osi_spin_lock_create,
    ._spin_lock_delete                        = osi_spin_lock_delete,
    ._wifi_int_disable                        = osi_wifi_int_disable,
    ._wifi_int_restore                        = osi_wifi_int_restore,
    ._task_yield_from_isr                     = osi_task_yield_from_isr,
    ._semphr_create                           = osi_semphr_create,
    ._semphr_delete                           = osi_semphr_delete,
    ._semphr_take                             = osi_semphr_take,
    ._semphr_give                             = osi_semphr_give,
    ._wifi_thread_semphr_get                  = osi_wifi_thread_semphr_get,
    ._mutex_create                            = osi_mutex_create,
    ._recursive_mutex_create                  = osi_mutex_create,
    ._mutex_delete                            = osi_mutex_delete,
    ._mutex_lock                              = osi_mutex_lock,
    ._mutex_unlock                            = osi_mutex_unlock,
    ._queue_create                            = osi_queue_create,
    ._queue_delete                            = osi_queue_delete,
    ._queue_send                              = osi_queue_send,
    ._queue_send_from_isr                     = osi_queue_send_from_isr,
    ._queue_send_to_back                      = osi_queue_send,
    ._queue_send_to_front                     = osi_queue_send_to_front,
    ._queue_recv                              = osi_queue_recv,
    ._queue_msg_waiting                       = osi_queue_msg_waiting,
    ._event_group_create                      = osi_event_group_create,
    ._event_group_delete                      = osi_event_group_delete,
    ._event_group_set_bits                    = osi_event_group_set_bits,
    ._event_group_clear_bits                  = osi_event_group_clear_bits,
    ._event_group_wait_bits                   = osi_event_group_wait_bits,
    ._task_create_pinned_to_core              = osi_task_create_pinned,
    ._task_create                             = osi_task_create,
    ._task_delete                             = osi_task_delete,
    ._task_delay                              = osi_task_delay,
    ._task_ms_to_tick                         = osi_task_ms_to_tick,
    ._task_get_current_task                   = osi_task_get_current,
    ._task_get_max_priority                   = osi_task_get_max_prio,
    ._malloc                                  = wifi_heap_malloc,
    ._free                                    = wifi_heap_free,
    ._event_post                              = osi_event_post,
    ._get_free_heap_size                      = wifi_heap_free_bytes,
    ._rand                                    = osi_rand,
    ._dport_access_stall_other_cpu_start_wrap = osi_noop,
    ._dport_access_stall_other_cpu_end_wrap   = osi_noop,
    ._wifi_apb80m_request                     = osi_noop,
    ._wifi_apb80m_release                     = osi_noop,
    ._phy_disable                             = osi_phy_disable,
    ._phy_enable                              = osi_phy_enable,
    ._phy_common_clock_enable                 = osi_wifi_clock_enable,
    ._phy_common_clock_disable                = osi_wifi_clock_disable,
    ._phy_update_country_info                 = osi_phy_country,
    ._read_mac                                = osi_read_mac,
    ._timer_arm                               = osi_timer_arm,
    ._timer_disarm                            = osi_timer_disarm,
    ._timer_done                              = osi_timer_done,
    ._timer_setfn                             = osi_timer_setfn,
    ._timer_arm_us                            = osi_timer_arm_us,
    ._wifi_reset_mac                          = osi_wifi_reset_mac,
    ._wifi_clock_enable                       = osi_wifi_clock_enable,
    ._wifi_clock_disable                      = osi_wifi_clock_disable,
    ._wifi_rtc_enable_iso                     = osi_noop,
    ._wifi_rtc_disable_iso                    = osi_noop,
    ._esp_timer_get_time                      = bsp_timer_get_us,
    ._nvs_set_i8                              = osi_nvs_err_i8,
    ._nvs_get_i8                              = osi_nvs_get_i8,
    ._nvs_set_u8                              = osi_nvs_err_u8,
    ._nvs_get_u8                              = osi_nvs_get_u8,
    ._nvs_set_u16                             = osi_nvs_err_u16,
    ._nvs_get_u16                             = osi_nvs_get_u16,
    ._nvs_open                                = osi_nvs_not_found_open,
    ._nvs_close                               = osi_nvs_close,
    ._nvs_commit                              = osi_nvs_commit,
    ._nvs_set_blob                            = osi_nvs_set_blob,
    ._nvs_get_blob                            = osi_nvs_get_blob,
    ._nvs_erase_key                           = osi_nvs_erase,
    ._get_random                              = osi_get_random,
    ._get_time                                = osi_get_time,
    ._random                                  = osi_random,
    ._log_write                               = osi_log_write,
    ._log_writev                              = osi_log_writev,
    ._log_timestamp                           = osi_log_timestamp,
    ._malloc_internal                         = wifi_heap_malloc,
    ._realloc_internal                        = wifi_heap_realloc,
    ._calloc_internal                         = wifi_heap_calloc,
    ._zalloc_internal                         = osi_zalloc,
    ._wifi_malloc                             = wifi_heap_malloc,
    ._wifi_realloc                            = wifi_heap_realloc,
    ._wifi_calloc                             = wifi_heap_calloc,
    ._wifi_zalloc                             = osi_zalloc,
    ._wifi_create_queue                       = osi_wifi_create_queue_int,
    ._wifi_delete_queue                       = osi_wifi_delete_queue_wrap,
    ._coex_init                               = coex_init,
    ._coex_deinit                             = coex_deinit,
    ._coex_enable                             = coex_enable,
    ._coex_disable                            = coex_disable,
    ._coex_status_get                         = osi_coex_status,
    ._coex_condition_set                      = osi_coex_cond,
    ._coex_wifi_request                       = coex_wifi_request,
    ._coex_wifi_release                       = coex_wifi_release,
    ._coex_wifi_channel_set                   = osi_coex_ch,
    ._coex_event_duration_get                 = coex_event_duration_get,
    ._coex_pti_get                            = osi_coex_pti_get,
    ._coex_schm_status_bit_clear              = osi_coex_schm_u32,
    ._coex_schm_status_bit_set                = osi_coex_schm_u32,
    ._coex_schm_interval_set                  = osi_coex_schm_int,
    ._coex_schm_interval_get                  = osi_coex_schm_get32,
    ._coex_schm_curr_period_get               = osi_coex_schm_get8,
    ._coex_schm_curr_phase_get                = osi_coex_schm_ptr,
    ._coex_schm_process_restart               = osi_coex_ok_void,
    ._coex_schm_register_cb                   = osi_coex_schm_cb,
    ._coex_register_start_cb                  = coex_register_start_cb,
    ._coex_schm_flexible_period_set           = osi_coex_flex_set,
    ._coex_schm_flexible_period_get           = osi_coex_flex_get,
    ._magic                                   = (int32_t)ESP_WIFI_OS_ADAPTER_MAGIC,
};

// ---------------------------------------------------------------------------
// High-Level Driver Bridge (called from bsp/esp32/wifi.zc)
// ---------------------------------------------------------------------------
extern esp_err_t esp_wifi_init_internal(const wifi_init_config_t *config);
extern esp_err_t esp_wifi_internal_set_log_level(int level);
extern esp_err_t esp_wifi_disconnect_internal(void);
extern esp_err_t esp_wifi_register_wpa_cb_internal(const void *cb);

typedef struct { void *fn[26]; } wpa_funcs_compat_t;
static int  osi_wpa_zero(void) { return 0; }
static void osi_wpa_noop(void) {}
static wpa_funcs_compat_t g_wpa_funcs_compat;

static const char *auth_mode_str(wifi_auth_mode_t m) {
    switch (m) {
        case WIFI_AUTH_OPEN:            return "OPEN    ";
        case WIFI_AUTH_WEP:             return "WEP     ";
        case WIFI_AUTH_WPA_PSK:         return "WPA-PSK ";
        case WIFI_AUTH_WPA2_PSK:        return "WPA2-PSK";
        case WIFI_AUTH_WPA_WPA2_PSK:    return "WPA/WPA2";
        case WIFI_AUTH_WPA3_PSK:        return "WPA3-SAE";
        case WIFI_AUTH_WPA2_WPA3_PSK:   return "WPA2/3  ";
        default:                        return "OTHER   ";
    }
}

static void bsp_esp32_coex_ensure_init(void) {
    if (s_coex_pre_inited) return;
    s_coex_pre_inited = true;
    (void)esp_coex_adapter_register(&g_coex_adapter_funcs);
    (void)coex_pre_init();
}

int32_t wifi_drv_init(void) {
    if (g_wifi_state != 0) return 0;
    osi_wifi_clock_enable();
    bsp_esp32_coex_ensure_init();

    wifi_init_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.osi_funcs                = &g_wifi_osi_funcs;
    cfg.wpa_crypto_funcs.size    = sizeof(wpa_crypto_funcs_t);
    cfg.wpa_crypto_funcs.version = 1;
    cfg.static_rx_buf_num        = 6;
    cfg.dynamic_rx_buf_num       = 16;
    cfg.tx_buf_type              = 1;
    cfg.dynamic_tx_buf_num       = 16;
    cfg.rx_mgmt_buf_num          = 5;
    cfg.ampdu_rx_enable          = 1;
    cfg.ampdu_tx_enable          = 1;
    cfg.rx_ba_win                = 6;
    cfg.beacon_max_len           = 752;
    cfg.mgmt_sbuf_num            = 32;
    cfg.magic                    = WIFI_INIT_CONFIG_MAGIC;

    esp_wifi_internal_set_log_level(2);
    int32_t err = esp_wifi_init_internal(&cfg);
    if (err != 0) return err;

    memset(&g_wpa_funcs_compat, 0, sizeof(g_wpa_funcs_compat));
    g_wpa_funcs_compat.fn[0]  = (void *)wifi_wpa2_sta_init;
    g_wpa_funcs_compat.fn[1]  = (void *)wifi_wpa2_sta_deinit;
    g_wpa_funcs_compat.fn[2]  = (void *)wifi_wpa2_sta_connect;
    g_wpa_funcs_compat.fn[3]  = (void *)wifi_wpa2_sta_connected;
    g_wpa_funcs_compat.fn[4]  = (void *)wifi_wpa2_sta_disconnected;
    g_wpa_funcs_compat.fn[5]  = (void *)wifi_wpa2_sta_rx_eapol;
    g_wpa_funcs_compat.fn[6]  = (void *)wifi_wpa2_sta_in_4way;
    g_wpa_funcs_compat.fn[15] = (void *)wifi_wpa2_parse_wpa_ie;
    g_wpa_funcs_compat.fn[17] = (void *)osi_wpa_zero;
    g_wpa_funcs_compat.fn[22] = (void *)osi_wpa_noop;
    g_wpa_funcs_compat.fn[25] = (void *)osi_wpa_noop;
    (void)esp_wifi_register_wpa_cb_internal(&g_wpa_funcs_compat);

    err = esp_wifi_set_mode(WIFI_MODE_STA);
    if (err != 0) return err;
    err = esp_wifi_start();
    if (err == 0) {
        esp_wifi_set_ps(WIFI_PS_NONE);
        uint8_t sta_mac[6];
        wifi_drv_read_mac(sta_mac);
        zen_net_init(sta_mac, (void *)wifi_drv_eth_tx);
        wifi_drv_set_l2_callbacks(zen_net_rx_frame, zen_net_set_link);
        (void)esp_wifi_internal_reg_rxcb(WIFI_IF_STA, wifi_l2_rx_trampoline);
        rtos_timer_init(&s_net_tick_timer, wifi_net_tick_cb, NULL);
        rtos_timer_start(&s_net_tick_timer, 200, true);
        g_wifi_state = 1;
        rtos_delay(50);
    }
    return err;
}

int32_t wifi_drv_scan_and_print(uint16_t *out_count) {
    int32_t err = wifi_drv_init();
    if (err != 0) return err;
    g_wifi_state = 2;
    err = esp_wifi_scan_start(NULL, true);
    g_wifi_state = 1;
    if (err != 0) return err;

    uint16_t total = 0;
    (void)esp_wifi_scan_get_ap_num(&total);
    if (out_count) *out_count = total;
    if (total == 0) return 0;

    uint16_t fetch = (total > 16U) ? 16U : total;
    wifi_ap_record_t *aps = (wifi_ap_record_t *)wifi_heap_calloc(fetch, sizeof(wifi_ap_record_t));
    if (!aps) return 0;

    if (esp_wifi_scan_get_ap_records(&fetch, aps) == 0) {
        bsp_uart_puts("  Ch  RSSI    Auth      BSSID              SSID\n");
        bsp_uart_puts("  --  ------  --------  -----------------  ------------------------\n");
        for (uint16_t i = 0; i < fetch; i++) {
            char line[112];
            snprintf(line, sizeof(line), "  %2u  %3d dBm %s  %02X:%02X:%02X:%02X:%02X:%02X  %s\n",
                     (unsigned)aps[i].primary, (int)aps[i].rssi, auth_mode_str(aps[i].authmode),
                     aps[i].bssid[0], aps[i].bssid[1], aps[i].bssid[2],
                     aps[i].bssid[3], aps[i].bssid[4], aps[i].bssid[5],
                     (const char *)aps[i].ssid);
            bsp_uart_puts(line);
        }
    }
    wifi_heap_free(aps);
    return 0;
}

int32_t wifi_drv_connect(const char *ssid, const char *pass) {
    int32_t err = wifi_drv_init();
    if (err != 0) return err;

    if (g_wifi_state == 3 || g_wifi_state == 4) {
        (void)esp_wifi_disconnect_internal();
        wifi_wpa2_reset();
        rtos_delay(30);
    }

    wifi_config_t wcfg;
    memset(&wcfg, 0, sizeof(wcfg));
    wcfg.sta.scan_method    = WIFI_ALL_CHANNEL_SCAN;
    wcfg.sta.sort_method    = WIFI_CONNECT_AP_BY_SIGNAL;
    wcfg.sta.threshold.authmode = (pass && pass[0]) ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
    strncpy((char *)wcfg.sta.ssid, ssid, sizeof(wcfg.sta.ssid) - 1);
    if (pass && pass[0]) {
        strncpy((char *)wcfg.sta.password, pass, sizeof(wcfg.sta.password) - 1);
    }
    strncpy(g_wifi_ssid, ssid, sizeof(g_wifi_ssid) - 1);
    g_wifi_ssid[sizeof(g_wifi_ssid) - 1] = '\0';

    err = esp_wifi_set_config(WIFI_IF_STA, &wcfg);
    if (err != 0) return err;

    g_user_disconnect = false;
    g_reconn_next_ms  = 0;
    g_reconn_delay_ms = 1000;
    g_wifi_state      = 3;
    return esp_wifi_connect_internal();
}

int32_t wifi_drv_disconnect(void) {
    if (g_wifi_state == 0) return 0;
    g_user_disconnect = true;
    g_reconn_next_ms  = 0;
    g_wifi_state      = 1;
    wifi_wpa2_reset();
    return esp_wifi_disconnect_internal();
}

void     wifi_drv_set_autoreconnect(bool enable) { g_autoreconnect = enable; }
bool     wifi_drv_get_autoreconnect(void) { return g_autoreconnect; }
int32_t  wifi_drv_get_state(void) { return g_wifi_state; }
const char *wifi_drv_get_ssid(void) { return g_wifi_ssid; }
uint32_t wifi_drv_free_heap(void) { return wifi_heap_free_bytes(); }
int32_t  wifi_drv_get_ap_info(int8_t *out_rssi, uint8_t *out_chan, uint8_t out_bssid[6]) {
    wifi_ap_record_t ap;
    memset(&ap, 0, sizeof(ap));
    if (esp_wifi_sta_get_ap_info(&ap) != 0) return -1;
    if (out_rssi) *out_rssi = ap.rssi;
    if (out_chan) *out_chan = ap.primary;
    if (out_bssid) memcpy(out_bssid, ap.bssid, 6);
    return 0;
}
