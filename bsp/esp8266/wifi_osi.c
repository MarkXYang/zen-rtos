// ZenRTOS ESP8266 / ESP-01S (Xtensa LX106 Call0) Wi-Fi OSI Adapter,
// Peripheral/NMI IRQ Router, PHY Calibration & ZenNet L2 Bridge (Phase 4)

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdarg.h>
#include "rtos.h"
#include "sdkconfig.h"
#include "esp_wifi_osi.h"
#include "esp_wifi.h"
#include "esp_private/wifi.h"
#include "esp_private/phy_init_data.h"
#include "esp_aio.h"
#include "phy.h"
#include "wifi_wpa2.h"
#include "zen_net.h"

extern void     bsp_uart_puts(const char *s);
extern int      vsnprintf(char *buf, size_t cap, const char *fmt, va_list ap);
extern int      snprintf(char *buf, size_t cap, const char *fmt, ...);
extern void    *wifi_heap_malloc(size_t size);
extern void    *wifi_heap_calloc(size_t nmemb, size_t size);
extern void    *wifi_heap_realloc(void *ptr, size_t size);
extern void     wifi_heap_free(void *ptr);
extern uint32_t wifi_heap_free_bytes(void);
extern void    *memcpy(void *dst, const void *src, size_t n);
extern void    *memset(void *dst, int c, size_t n);
extern size_t   strlen(const char *s);
extern char    *strncpy(char *dst, const char *src, size_t n);
extern volatile tcb_t *current_tcb;
extern volatile uint32_t g_isr_nest_depth;

// ESP8266 Mask ROM helpers (linked via eagle.rom.addr.v6.ld)
extern void     ets_delay_us(uint32_t us);
extern uint32_t esp_random(void);

// ESP8266 Wi-Fi / PHY blob symbols
extern int      ieee80211_output_pbuf(esp_aio_t *aio);
extern esp_err_t esp_wifi_internal_reg_rxcb(wifi_interface_t ifx,
                                            esp_err_t (*fn)(void *buffer, uint16_t len, void *eb));
extern void     esp_wifi_internal_free_rx_buffer(void *buffer);
extern esp_err_t esp_wifi_register_wpa_cb_internal(void *cb);
extern bool     esp_wifi_sta_prof_is_wpa2_internal(void);
extern int      esp_wifi_register_tx_cb_internal(void *fn, uint8_t id);

static uint32_t s_wpa_funcs[32];
static volatile uint32_t g_nmi_count = 0;

static int wpa_parse_ie_esp8266(const uint8_t *wpa_ie, size_t wpa_ie_len, void *out_esp8266_ie32) {
    if (!out_esp8266_ie32) return -1;
    wifi_wpa_ie_t tmp;
    memset(&tmp, 0, sizeof(tmp));
    int rc = wifi_wpa2_parse_wpa_ie(wpa_ie, wpa_ie_len, &tmp);
    // ESP8266_RTOS_SDK v3.4 wifi_wpa_ie_t is 32 bytes (8 x 32-bit fields, no rsnxe_capa)
    memcpy(out_esp8266_ie32, &tmp, 32U);
    return rc;
}

extern int      base_gpio_init(void);

// Pure Zen-C WPA2-PSK bridge wrappers (bsp/esp32c6/wifi_wpa2.zc)
bool esp_wifi_sta_prof_is_rsn_internal(void) {
    return esp_wifi_sta_prof_is_wpa2_internal();
}

typedef void (*zen_eapol_txdone_fn)(uint8_t *eapol_payload, size_t len, bool tx_failure);
static zen_eapol_txdone_fn s_zen_eapol_txcb = NULL;
static uint8_t             s_last_eapol_body[160];
static uint16_t            s_last_eapol_len = 0;

static void esp8266_eapol_txcb_shim(void *eb) {
    (void)eb;
    if (s_zen_eapol_txcb && s_last_eapol_len >= 99U) {
        s_zen_eapol_txcb(s_last_eapol_body, (size_t)s_last_eapol_len, false);
    }
}

int esp_wifi_register_eapol_txdonecb_internal(void *cb) {
    s_zen_eapol_txcb = (zen_eapol_txdone_fn)cb;
    return esp_wifi_register_tx_cb_internal(cb ? (void *)esp8266_eapol_txcb_shim : NULL, 3U); // WIFI_TXCB_EAPOL_ID = 3
}

int esp_wifi_sta_connect_internal(uint8_t *bssid) {
    (void)bssid;
    return 0;
}

void bsp_wifi_get_mac(uint8_t out_mac[6]);

void wifi_drv_read_mac(uint8_t mac_out[6]) {
    bsp_wifi_get_mac(mac_out);
}

esp_event_base_t const WIFI_EVENT = "WIFI_EVENT";
const size_t _g_esp_wifi_ppt_task_stk_size = CONFIG_WIFI_PPT_TASKSTACK_SIZE;
const bool   _g_esp_wifi_connect_open_router_when_pwd_is_set = true;
uint32_t     g_esp_ticks_per_us = 80U;

// ROM & PHY symbols
extern void  ets_update_cpu_frequency(uint32_t mhz);
extern int   rtc_init(void);
extern void  rtc_init_clk(uint8_t *init_data);
extern void  phy_afterwake_set_rfoption(uint8_t option);
extern void  phy_set_powerup_option(uint8_t option);
extern int   register_chipv6_phy(uint8_t *init_data);
extern void  phy_disable_agc(void);
extern void  get_data_from_rtc(uint8_t *cal_data);
extern uint32_t *phy_rx_gain_dc_table;

static uint32_t s_rx_gain_dc_table[125];
static uint8_t  s_phy_init_data[256];
static uint32_t s_crit_flags = 0;
static uint32_t s_crit_depth = 0;
static uint32_t s_crit_start_cc = 0;
static uint32_t s_crit_max_cyc = 0;
static uint32_t s_crit_max_ra = 0;
static uint32_t s_crit_max_depth = 0;
static uint32_t s_crit_underflow = 0;
static uint32_t s_wdev_spin_max = 0;
static uint32_t s_wdev_spin_to = 0;
static volatile uint32_t s_nmi_in_crit = 0;

// Persistent RTC User Memory crash/WDT breadcrumb (0x60001200, survives WDT reset)
#define RTC_DIAG_MAGIC 0x5A435253UL // "ZCRS"
typedef struct {
    uint32_t magic;
    uint32_t tick;
    uint32_t step;
    uint32_t crit_depth;
    uint32_t crit_ra;
    uint32_t nmi_epc3;
    uint32_t heap_free;
    uint32_t oom_cnt;
} rtc_diag_t;
#define RTC_DIAG ((volatile rtc_diag_t *)0x60001200UL)

static inline uint32_t osi_read_ccount(void) {
    uint32_t c;
    __asm__ volatile ("rsr %0, ccount" : "=r"(c));
    return c;
}

extern uint8_t  NMIIrqIsOn;
extern uint32_t WDEV_INTEREST_EVENT;

__attribute__((section(".iram0.text")))
void vPortEnterCritical(void) {
    // Never touch task critical-section state from inside WDEV NMI (PS=0x23),
    // otherwise NMI can overwrite s_crit_flags with 0x23 and leak INTLEVEL=3 into a task!
    if (NMIIrqIsOn != 0) return;
    uint32_t f = rtos_irq_save();
    if (s_crit_depth == 0) {
        s_crit_flags = f;
        s_crit_start_cc = osi_read_ccount();
    }
    s_crit_depth++;
    if (s_crit_depth > s_crit_max_depth) s_crit_max_depth = s_crit_depth;
    RTC_DIAG->crit_depth = s_crit_depth;
    RTC_DIAG->crit_ra = (uint32_t)(uintptr_t)__builtin_return_address(0);
}

__attribute__((section(".iram0.text")))
void vPortExitCritical(void) {
    if (NMIIrqIsOn != 0) return;
    if (s_crit_depth > 0) {
        s_crit_depth--;
        RTC_DIAG->crit_depth = s_crit_depth;
        if (s_crit_depth == 0) {
            uint32_t cyc = osi_read_ccount() - s_crit_start_cc;
            if (cyc > s_crit_max_cyc) {
                s_crit_max_cyc = cyc;
                s_crit_max_ra = (uint32_t)(uintptr_t)__builtin_return_address(0);
            }
            rtos_irq_restore(s_crit_flags);
        }
    } else {
        s_crit_underflow++;
    }
}

#define NMI_INT_ENABLE_REG   (*(volatile uint32_t *)0x3FF00000UL)
#define INT_ENA_WDEV_REG     (*(volatile uint32_t *)0x3FF20C18UL)
#define WDEV_TSF0_REACH_INT  (1UL << 27)

__attribute__((section(".iram0.text")))
void vPortETSIntrLock(void) {
    if (NMIIrqIsOn == 0) {
        vPortEnterCritical();
        if (s_crit_depth == 1) {
            uint32_t regval = NMI_INT_ENABLE_REG;
            NMI_INT_ENABLE_REG = 0;
            uint32_t spins = 0;
            do {
                INT_ENA_WDEV_REG = WDEV_TSF0_REACH_INT;
                spins++;
            } while (INT_ENA_WDEV_REG != WDEV_TSF0_REACH_INT && spins < 1024U);
            if (spins > s_wdev_spin_max) s_wdev_spin_max = spins;
            if (spins >= 1024U) s_wdev_spin_to++;
            NMI_INT_ENABLE_REG = regval;
        }
    }
}

__attribute__((section(".iram0.text")))
void vPortETSIntrUnlock(void) {
    if (NMIIrqIsOn == 0) {
        if (s_crit_depth == 1) {
            uint32_t regval = NMI_INT_ENABLE_REG;
            NMI_INT_ENABLE_REG = 0;
            INT_ENA_WDEV_REG = WDEV_INTEREST_EVENT;
            NMI_INT_ENABLE_REG = regval;
        }
        vPortExitCritical();
    }
}

void bsp_wifi_get_lock_stats(uint32_t out[8]) {
    if (!out) return;
    uint32_t div = g_esp_ticks_per_us ? g_esp_ticks_per_us : 80U;
    out[0] = s_crit_depth;
    out[1] = s_crit_max_depth;
    out[2] = s_crit_max_cyc / div;
    out[3] = s_crit_underflow;
    out[4] = s_wdev_spin_max;
    out[5] = s_wdev_spin_to;
    out[6] = s_nmi_in_crit;
    out[7] = s_crit_max_ra;
}

bool bsp_rtc_diag_take_prev(uint32_t out[7]) {
    bool valid = (RTC_DIAG->magic == RTC_DIAG_MAGIC && RTC_DIAG->tick > 0U);
    if (valid && out) {
        out[0] = RTC_DIAG->tick;
        out[1] = RTC_DIAG->step;
        out[2] = RTC_DIAG->crit_depth;
        out[3] = RTC_DIAG->crit_ra;
        out[4] = RTC_DIAG->nmi_epc3;
        out[5] = RTC_DIAG->heap_free;
        out[6] = RTC_DIAG->oom_cnt;
    }
    RTC_DIAG->magic      = RTC_DIAG_MAGIC;
    RTC_DIAG->tick       = 0;
    RTC_DIAG->step       = 0;
    RTC_DIAG->crit_depth = 0;
    RTC_DIAG->crit_ra    = 0;
    RTC_DIAG->nmi_epc3   = 0;
    RTC_DIAG->heap_free  = 0;
    RTC_DIAG->oom_cnt    = 0;
    return valid;
}

void bsp_rtc_diag_mark(uint32_t step, uint32_t tick, uint32_t heap_free, uint32_t oom_cnt) {
    RTC_DIAG->magic     = RTC_DIAG_MAGIC;
    RTC_DIAG->step      = step;
    RTC_DIAG->tick      = tick;
    RTC_DIAG->heap_free = heap_free;
    RTC_DIAG->oom_cnt   = oom_cnt;
}

extern int   MacIsrSigPostDefHdl(void);
static volatile uint32_t g_wifi_soft_pending = 0;

__attribute__((section(".iram0.text")))
void PendSV(int req) {
    if (req == 2) {
        g_wifi_soft_pending = 1;
    }
    uint32_t sw = (1UL << 7);
    __asm__ volatile ("wsr %0, intset\n\trsync" :: "r"(sw) : "memory");
}

__attribute__((section(".iram0.text")))
void bsp_wifi_soft_irq(void) {
    if (g_wifi_soft_pending) {
        g_wifi_soft_pending = 0;
        if (MacIsrSigPostDefHdl()) {
            rtos_schedule();
        }
    }
}

void os_update_cpu_frequency(uint32_t mhz) {
    g_esp_ticks_per_us = mhz ? mhz : 80U;
    ets_update_cpu_frequency(g_esp_ticks_per_us);
}

__attribute__((section(".iram0.text")))
int64_t esp_timer_get_time(void) {
    // 1000 = 1024 - 16 - 8 avoids libgcc __muldi3 in .irom0.text
    uint64_t t = (uint64_t)rtos_get_tick();
    return (int64_t)((t << 10) - (t << 4) - (t << 3));
}

__attribute__((section(".iram0.text")))
uint32_t esp_log_early_timestamp(void) { return rtos_get_tick(); }
void esp_log_write(int level, const char *tag, const char *fmt, ...) {
    (void)tag;
    if (level > 3 || !fmt) return;
    char buf[160];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    bsp_uart_puts(buf);
    size_t l = strlen(buf);
    if (l == 0 || buf[l - 1] != '\n') bsp_uart_puts("\n");
}
void esp_sleep_lock(void) {}
void esp_sleep_unlock(void) {}
void pp_soft_wdt_stop(void) {}
void pp_soft_wdt_restart(void) {}
size_t esp_wifi_scan_get_ap_num_max(void) { return CONFIG_SCAN_AP_MAX; }
__attribute__((section(".iram0.text"))) bool esp_wifi_try_rate_from_high(void) { return false; }

// Minimal NVS stubs (nvs_enable = 0 in Wi-Fi init config)
esp_err_t nvs_open(const char *ns, int mode, uint32_t *h) { (void)ns; (void)mode; if (h) *h = 1; return ESP_ERR_NOT_FOUND; }
void      nvs_close(uint32_t h) { (void)h; }
esp_err_t nvs_commit(uint32_t h) { (void)h; return ESP_OK; }
esp_err_t nvs_get_u8(uint32_t h, const char *k, uint8_t *v) { (void)h; (void)k; (void)v; return ESP_ERR_NOT_FOUND; }
esp_err_t nvs_get_i8(uint32_t h, const char *k, int8_t *v) { (void)h; (void)k; (void)v; return ESP_ERR_NOT_FOUND; }
esp_err_t nvs_get_u16(uint32_t h, const char *k, uint16_t *v) { (void)h; (void)k; (void)v; return ESP_ERR_NOT_FOUND; }
esp_err_t nvs_get_blob(uint32_t h, const char *k, void *v, size_t *l) { (void)h; (void)k; (void)v; (void)l; return ESP_ERR_NOT_FOUND; }
esp_err_t nvs_set_u8(uint32_t h, const char *k, uint8_t v) { (void)h; (void)k; (void)v; return ESP_OK; }
esp_err_t nvs_set_i8(uint32_t h, const char *k, int8_t v) { (void)h; (void)k; (void)v; return ESP_OK; }
esp_err_t nvs_set_u16(uint32_t h, const char *k, uint16_t v) { (void)h; (void)k; (void)v; return ESP_OK; }
esp_err_t nvs_set_blob(uint32_t h, const char *k, const void *v, size_t l) { (void)h; (void)k; (void)v; (void)l; return ESP_OK; }

// Software PMF/crypto stubs (hardware AES-CCMP handles normal WPA2 data frames)
int hexstr2bin(const char *hex, uint8_t *buf, size_t len) {
    for (size_t i = 0; i < len; i++) {
        uint8_t v = 0;
        for (int n = 0; n < 2; n++) {
            char c = hex[i * 2 + n];
            v <<= 4;
            if (c >= '0' && c <= '9') v |= (uint8_t)(c - '0');
            else if (c >= 'a' && c <= 'f') v |= (uint8_t)(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') v |= (uint8_t)(c - 'A' + 10);
            else return -1;
        }
        buf[i] = v;
    }
    return 0;
}
int omac1_aes_128(const uint8_t *k, const uint8_t *d, size_t l, uint8_t *mac) { (void)k; (void)d; (void)l; if (mac) memset(mac, 0, 16); return 0; }
uint8_t *ccmp_decrypt(const uint8_t *tk, const void *hdr, const uint8_t *d, size_t dl, size_t *outl) { (void)tk; (void)hdr; (void)d; (void)dl; if (outl) *outl = 0; return NULL; }
uint8_t *ccmp_encrypt(const uint8_t *tk, uint8_t *f, size_t l, size_t hl, uint8_t *qos, uint8_t *pn, int kid, size_t *el) { (void)tk; (void)f; (void)l; (void)hl; (void)qos; (void)pn; (void)kid; if (el) *el = 0; return NULL; }

// Weak IPv6 / mDNS / TCP / TLS stubs for 80 KB DRAM ESP8266 profiles
__attribute__((weak)) void zen_net6_init(const uint8_t mac[6]) { (void)mac; }
__attribute__((weak)) void zen_net6_set_link(bool up) { (void)up; }
__attribute__((weak)) void zen_net6_rx_frame(const uint8_t *f, uint16_t l) { (void)f; (void)l; }
__attribute__((weak)) void zen_net6_tick(uint32_t ms) { (void)ms; }
__attribute__((weak)) bool zen_net6_has_global(void) { return false; }
__attribute__((weak)) bool zen_net6_has_link_local(void) { return false; }
__attribute__((weak)) void zen_net6_get_global(uint8_t *out) { if (out) memset(out, 0, 16); }
__attribute__((weak)) void zen_net6_get_link_local(uint8_t *out) { if (out) memset(out, 0, 16); }
__attribute__((weak)) void zen_mdns_init(void) {}
__attribute__((weak)) void zen_mdns_announce(void) {}
__attribute__((weak)) bool zen_mdns_is_local_name(const char *n) { (void)n; return false; }
__attribute__((weak)) bool zen_mdns_resolve(const char *n, uint32_t *ip, uint32_t ms) { (void)n; (void)ip; (void)ms; return false; }
__attribute__((weak)) void zen_mdns_rx(const uint8_t *p, uint16_t l, uint32_t src_ip) { (void)p; (void)l; (void)src_ip; }
__attribute__((weak)) void zen_tcp_init(void) {}
__attribute__((weak)) void zen_tcp_rx_ip4(uint32_t src_ip, const uint8_t *seg, uint16_t len) { (void)src_ip; (void)seg; (void)len; }
__attribute__((weak)) void zen_tcp_tick(uint32_t now_ms) { (void)now_ms; }
__attribute__((weak)) bool    zen_tls_is_connected(void) { return false; }
__attribute__((weak)) int32_t zen_tls_connect(const char *h, uint16_t p, uint32_t ms) { (void)h; (void)p; (void)ms; return -99; }
__attribute__((weak)) int32_t zen_tls_send(const uint8_t *d, uint16_t l, uint32_t ms) { (void)d; (void)l; (void)ms; return -99; }
__attribute__((weak)) int32_t zen_tls_recv(uint8_t *b, uint16_t c, uint32_t ms) { (void)b; (void)c; (void)ms; return -99; }
__attribute__((weak)) void    zen_tls_close(void) {}

uint32_t wifi_drv_free_heap(void) {
    return wifi_heap_free_bytes();
}

void esp_phy_load_cal_and_init(phy_rf_module_t module) {
    (void)module;
    esp_phy_calibration_data_t *cal_data = (esp_phy_calibration_data_t *)wifi_heap_calloc(1, sizeof(esp_phy_calibration_data_t));
    if (!cal_data) {
        return;
    }
    // Wait for UART0 TX FIFO to drain before register_chipv6_phy touches PLL
    while (((*(volatile uint32_t *)0x6000001CUL >> 16) & 0xFFU) != 0U) {}
    memset(s_phy_init_data, 0, sizeof(s_phy_init_data));
    memcpy(s_phy_init_data, phy_init_data.params, 128);
    phy_rx_gain_dc_table = s_rx_gain_dc_table;
    phy_afterwake_set_rfoption(1);
    phy_set_powerup_option(3);
    int phy_rc = register_chipv6_phy(s_phy_init_data);
    phy_disable_agc();
    get_data_from_rtc((uint8_t *)cal_data);
    memcpy(s_rx_gain_dc_table, cal_data->rx_gain_dc_table, sizeof(s_rx_gain_dc_table));
    phy_rx_gain_dc_table = s_rx_gain_dc_table;
    wifi_heap_free(cal_data);
    // Re-lock UART0 divider for 80 MHz APB -> 115200 baud
    *(volatile uint32_t *)0x60000014UL = (80000000UL + 57600UL) / 115200UL;
    if (phy_rc != 0) {
        char pbuf[48];
        snprintf(pbuf, sizeof(pbuf), "[phy] register_chipv6_phy rc=%d\n", phy_rc);
        bsp_uart_puts(pbuf);
    }
}

#define EP_OFFSET           36
#define WDEV_RND_REG        (*(volatile uint32_t *)0x3FF20E44UL)
#define EFUSE_DATA0_REG     (*(volatile uint32_t *)0x3FF00050UL)
#define EFUSE_DATA1_REG     (*(volatile uint32_t *)0x3FF00054UL)
#define EFUSE_DATA2_REG     (*(volatile uint32_t *)0x3FF00058UL)
#define EFUSE_DATA3_REG     (*(volatile uint32_t *)0x3FF0005CUL)

// ---------------------------------------------------------------------------
// Hardware Random Number Generator & Factory MAC Address
// ---------------------------------------------------------------------------
uint32_t esp_random(void) {
    return WDEV_RND_REG;
}

uint32_t os_random(void) {
    return WDEV_RND_REG;
}

int os_get_random(unsigned char *buf, size_t len) {
    for (size_t i = 0; i < len; i++) {
        buf[i] = (unsigned char)(WDEV_RND_REG & 0xFFU);
    }
    return 0;
}

static uint8_t s_sta_mac[6];
static bool    s_mac_ready = false;

static void esp8266_read_factory_mac(uint8_t mac[6]) {
    if (!s_mac_ready) {
        uint32_t d0 = EFUSE_DATA0_REG;
        uint32_t d1 = EFUSE_DATA1_REG;
        uint32_t d3 = EFUSE_DATA3_REG;
        uint32_t oui = (d1 >> 16) & 0xFFFFU;
        if (oui == 0) {
            s_sta_mac[0] = 0x18;
            s_sta_mac[1] = 0xFE;
            s_sta_mac[2] = 0x34;
        } else {
            s_sta_mac[0] = (uint8_t)((d3 >> 16) & 0xFFU);
            s_sta_mac[1] = (uint8_t)((d3 >> 8) & 0xFFU);
            s_sta_mac[2] = (uint8_t)(d3 & 0xFFU);
            if ((s_sta_mac[0] | s_sta_mac[1] | s_sta_mac[2]) == 0) {
                s_sta_mac[0] = 0xAC;
                s_sta_mac[1] = 0xD0;
                s_sta_mac[2] = 0x74;
            }
        }
        s_sta_mac[3] = (uint8_t)((d1 >> 8) & 0xFFU);
        s_sta_mac[4] = (uint8_t)(d1 & 0xFFU);
        s_sta_mac[5] = (uint8_t)((d0 >> 24) & 0xFFU);
        s_sta_mac[0] &= (uint8_t)~0x01U; // Ensure unicast
        s_mac_ready = true;
    }
    memcpy(mac, s_sta_mac, 6);
}

esp_err_t esp_efuse_mac_get_default(uint8_t *mac) {
    if (!mac) return ESP_ERR_INVALID_ARG;
    esp8266_read_factory_mac(mac);
    return ESP_OK;
}

esp_err_t esp_read_mac(uint8_t *mac, int type) {
    if (!mac) return ESP_ERR_INVALID_ARG;
    esp8266_read_factory_mac(mac);
    if (type == 1) { // SoftAP
        mac[0] |= 0x02U;
    }
    return ESP_OK;
}

extern esp_err_t mac_init(void);

__attribute__((section(".iram0.text"), noinline))
void Cache_Read_Enable_New(void) {
    ((void (*)(uint32_t, uint32_t, uint32_t))0x40004678UL)(0UL, 0UL, 0UL);
}

// ---------------------------------------------------------------------------
// Xtensa LX106 Level-1 Peripheral Interrupt Router (IRQs 0..14)
// ---------------------------------------------------------------------------
typedef void (*osi_isr_fn_t)(void *arg);

typedef struct {
    osi_isr_fn_t fn;
    void        *arg;
} osi_irq_entry_t;

static osi_irq_entry_t s_irq_table[16];

extern void     wDev_ProcessFiq(void);

__attribute__((section(".iram0.text")))
void bsp_wifi_nmi_handler(void) {
    g_nmi_count++;
    if (s_crit_depth > 0) s_nmi_in_crit++;
    uint32_t epc3;
    __asm__ volatile ("rsr %0, epc3" : "=r"(epc3));
    RTC_DIAG->nmi_epc3 = epc3;
    NMIIrqIsOn = 1;
    wDev_ProcessFiq();
    NMIIrqIsOn = 0;
}

__attribute__((section(".iram0.text")))
void bsp_wifi_irq_dispatch(uint32_t pending_mask) {
    // Acknowledge Xtensa LX106 edge-triggered external IRQs (bits 8..13, e.g. FRC2 = IRQ 10)
    uint32_t edge_mask = pending_mask & 0x00003F00UL;
    if (edge_mask != 0UL) {
        __asm__ volatile ("wsr %0, intclear\n\trsync" :: "r"(edge_mask) : "memory");
    }
    for (uint32_t i = 0; i < 15; i++) {
        if ((pending_mask & (1UL << i)) && s_irq_table[i].fn) {
            s_irq_table[i].fn(s_irq_table[i].arg);
        }
    }
}

void _xt_isr_attach(uint8_t i, osi_isr_fn_t func, void *arg) {
    if (i < 16) {
        uint32_t flags = rtos_irq_save();
        s_irq_table[i].fn  = func;
        s_irq_table[i].arg = arg;
        rtos_irq_restore(flags);
    }
}

void xt_set_interrupt_handler(int n, osi_isr_fn_t f, void *arg) {
    _xt_isr_attach((uint8_t)n, f, arg);
}

void _xt_isr_unmask(uint32_t unmask) {
    uint32_t flags = rtos_irq_save();
    uint32_t en;
    __asm__ volatile ("rsr %0, intenable" : "=r"(en));
    en |= unmask;
    __asm__ volatile ("wsr %0, intenable\n\trsync" :: "r"(en));
    rtos_irq_restore(flags);
}

void _xt_isr_mask(uint32_t mask) {
    uint32_t flags = rtos_irq_save();
    uint32_t en;
    __asm__ volatile ("rsr %0, intenable" : "=r"(en));
    en &= ~mask;
    __asm__ volatile ("wsr %0, intenable\n\trsync" :: "r"(en));
    rtos_irq_restore(flags);
}

void xt_ints_on(uint32_t mask)  { _xt_isr_unmask(mask); }
void xt_ints_off(uint32_t mask) { _xt_isr_mask(mask); }

// ---------------------------------------------------------------------------
// ZenRTOS-Backed ESP8266 Wi-Fi OSI Adapter (__wifi_* functions)
// ---------------------------------------------------------------------------
typedef struct {
    tcb_t    *tcb;
    uint32_t *stack;
} osi_task_t;

void *__wifi_task_create(void *task_func, const char *name, uint32_t stack_depth, void *param, uint32_t prio) {
    // In ESP8266_RTOS_SDK v3.4, stack_depth is already in 32-bit StackType_t words (e.g. 512 = 2048 B).
    // Give ppT at least 1024 words (4 KB) so PBKDF2-SHA1 + WPA2 + libnet80211 have ample stack headroom.
    uint32_t words = stack_depth;
    if (words < 1024U) words = 1024U;
    if (words > 1536U) words = 1536U;
    uint32_t *stk = (uint32_t *)wifi_heap_malloc(words * 4U);
    osi_task_t *wrap = (osi_task_t *)wifi_heap_malloc(sizeof(osi_task_t));
    if (!stk || !wrap) {
        if (stk) wifi_heap_free(stk);
        if (wrap) wifi_heap_free(wrap);
        return NULL;
    }
    uint32_t zen_prio = (prio < 24U) ? (24U - prio) : 2U;
    if (zen_prio < 2U) zen_prio = 2U;
    if (zen_prio > 20U) zen_prio = 20U;
    tcb_t *tcb = rtos_task_create_ex((rtos_task_func_t)task_func, param, zen_prio, stk, words, name ? name : "wifi");
    if (!tcb) {
        wifi_heap_free(stk);
        wifi_heap_free(wrap);
        return NULL;
    }
    wrap->tcb = tcb;
    wrap->stack = stk;
    return wrap;
}

void __wifi_task_delete(void *task) {
    if (!task) {
        rtos_task_delete(NULL);
        return;
    }
    osi_task_t *wrap = (osi_task_t *)task;
    tcb_t *t = wrap->tcb;
    uint32_t *s = wrap->stack;
    wifi_heap_free(wrap);
    if (t) rtos_task_delete(t);
    if (s) wifi_heap_free(s);
}

__attribute__((section(".iram0.text")))
void __wifi_task_yield_from_isr(void) {
    rtos_schedule();
}

void __wifi_task_delay(uint32_t tick) {
    rtos_delay(tick ? tick : 1U);
}

uint32_t __wifi_task_get_max_priority(void) {
    return 15U;
}

uint32_t __wifi_task_ms_to_ticks(uint32_t ms) {
    return ms; // ZenRTOS tick = 1000 Hz (1 ms)
}

static uint32_t s_suspend_flags = 0;
static uint32_t s_suspend_depth = 0;

void __wifi_task_suspend_all(void) {
    uint32_t f = rtos_irq_save();
    if (s_suspend_depth == 0) s_suspend_flags = f;
    s_suspend_depth++;
}

void __wifi_task_resume_all(void) {
    if (s_suspend_depth > 0) {
        s_suspend_depth--;
        if (s_suspend_depth == 0) {
            rtos_irq_restore(s_suspend_flags);
        }
    }
}

void *__wifi_task_top_sp(void) {
    return current_tcb ? (void *)current_tcb->sp : NULL;
}

// Generic variable-item-size queue backed by ZenRTOS semaphores
typedef struct {
    uint8_t   *buf;
    uint32_t   cap;
    uint32_t   item_sz;
    uint32_t   head;
    uint32_t   tail;
    uint32_t   count;
    rtos_sem_t items_avail;
    rtos_sem_t slots_free;
} osi_queue_t;

void *__wifi_queue_create(uint32_t queue_len, uint32_t item_size) {
    if (queue_len == 0 || item_size == 0) return NULL;
    osi_queue_t *q = (osi_queue_t *)wifi_heap_calloc(1, sizeof(osi_queue_t));
    if (!q) return NULL;
    q->buf = (uint8_t *)wifi_heap_malloc(queue_len * item_size);
    if (!q->buf) {
        wifi_heap_free(q);
        return NULL;
    }
    q->cap = queue_len;
    q->item_sz = item_size;
    rtos_sem_init(&q->items_avail, 0, (int32_t)queue_len);
    rtos_sem_init(&q->slots_free, (int32_t)queue_len, (int32_t)queue_len);
    return q;
}

void __wifi_queue_delete(void *queue) {
    if (!queue) return;
    osi_queue_t *q = (osi_queue_t *)queue;
    if (q->buf) wifi_heap_free(q->buf);
    wifi_heap_free(q);
}

__attribute__((section(".iram0.text")))
int __wifi_queue_send(void *queue, void *item, uint32_t block_time_tick, uint32_t pos) {
    if (!queue || !item) return 0;
    osi_queue_t *q = (osi_queue_t *)queue;
    uint32_t timeout = (block_time_tick == OSI_FUNCS_TIME_BLOCKING) ? RTOS_WAIT_FOREVER : block_time_tick;
    if (pos != OSI_QUEUE_SEND_OVERWRITE) {
        if (!rtos_sem_wait(&q->slots_free, timeout)) return 0;
    }
    uint32_t flags = rtos_irq_save();
    if (pos == OSI_QUEUE_SEND_FRONT) {
        q->tail = (q->tail == 0U) ? (q->cap - 1U) : (q->tail - 1U);
        memcpy(q->buf + (q->tail * q->item_sz), item, q->item_sz);
        if (q->count < q->cap) q->count++;
    } else {
        if (pos == OSI_QUEUE_SEND_OVERWRITE && q->count >= q->cap) {
            uint32_t nt = q->tail + 1U;
            q->tail = (nt >= q->cap) ? 0U : nt;
            q->count--;
        }
        memcpy(q->buf + (q->head * q->item_sz), item, q->item_sz);
        uint32_t nh = q->head + 1U;
        q->head = (nh >= q->cap) ? 0U : nh;
        q->count++;
    }
    rtos_irq_restore(flags);
    rtos_sem_signal(&q->items_avail);
    return 1;
}

__attribute__((section(".iram0.text")))
int __wifi_queue_send_from_isr(void *queue, void *item, int *hptw) {
    if (!queue || !item) return 0;
    osi_queue_t *q = (osi_queue_t *)queue;
    uint32_t flags = rtos_irq_save();
    if (q->count >= q->cap) {
        rtos_irq_restore(flags);
        return 0;
    }
    if (q->slots_free.count > 0) q->slots_free.count--;
    memcpy(q->buf + (q->head * q->item_sz), item, q->item_sz);
    uint32_t nh = q->head + 1U;
    q->head = (nh >= q->cap) ? 0U : nh;
    q->count++;
    bool woken = false;
    rtos_sem_signal_from_isr(&q->items_avail, &woken);
    rtos_irq_restore(flags);
    if (hptw) *hptw = woken ? 1 : 0;
    return 1;
}

int __wifi_queue_recv(void *queue, void *item, uint32_t block_time_tick) {
    if (!queue || !item) return 0;
    osi_queue_t *q = (osi_queue_t *)queue;
    uint32_t timeout = (block_time_tick == OSI_FUNCS_TIME_BLOCKING) ? RTOS_WAIT_FOREVER : block_time_tick;
    if (!rtos_sem_wait(&q->items_avail, timeout)) return 0;
    uint32_t flags = rtos_irq_save();
    memcpy(item, q->buf + (q->tail * q->item_sz), q->item_sz);
    q->tail = (q->tail + 1U) % q->cap;
    q->count--;
    rtos_irq_restore(flags);
    rtos_sem_signal(&q->slots_free);
    return 1;
}

__attribute__((section(".iram0.text")))
uint32_t __wifi_queue_msg_num(void *queue) {
    return queue ? ((osi_queue_t *)queue)->count : 0U;
}

// Software Timers
typedef struct {
    rtos_timer_t tmr;
    void       (*cb)(void *timer);
    void        *arg;
    uint32_t     period_ticks;
    bool         auto_load;
} osi_timer_t;

static void osi_timer_trampoline(void *arg) {
    osi_timer_t *t = (osi_timer_t *)arg;
    if (t && t->cb) t->cb(t);
}

void *__wifi_timer_create(const char *name, uint32_t period_ticks, bool auto_load, void *arg, void (*cb)(void *timer)) {
    (void)name;
    osi_timer_t *t = (osi_timer_t *)wifi_heap_calloc(1, sizeof(osi_timer_t));
    if (!t) return NULL;
    t->cb = cb;
    t->arg = arg;
    t->period_ticks = period_ticks ? period_ticks : 1U;
    t->auto_load = auto_load;
    rtos_timer_init(&t->tmr, osi_timer_trampoline, t);
    return t;
}

int __wifi_timer_reset(void *timer, uint32_t ticks) {
    (void)ticks;
    if (!timer) return 0;
    osi_timer_t *t = (osi_timer_t *)timer;
    rtos_timer_start(&t->tmr, t->period_ticks, t->auto_load);
    return 1;
}

int __wifi_timer_stop(void *timer, uint32_t ticks) {
    (void)ticks;
    if (!timer) return 0;
    osi_timer_t *t = (osi_timer_t *)timer;
    rtos_timer_stop(&t->tmr);
    return 1;
}

void *__wifi_semphr_create(uint32_t max, uint32_t init) {
    rtos_sem_t *s = (rtos_sem_t *)wifi_heap_calloc(1, sizeof(rtos_sem_t));
    if (!s) return NULL;
    rtos_sem_init(s, (int32_t)init, (int32_t)(max ? max : 1U));
    return s;
}

void __wifi_semphr_delete(void *semphr) {
    if (semphr) wifi_heap_free(semphr);
}

__attribute__((section(".iram0.text")))
int32_t __wifi_semphr_take(void *semphr, uint32_t block_time_tick) {
    if (!semphr) return 0;
    uint32_t timeout = (block_time_tick == OSI_FUNCS_TIME_BLOCKING) ? RTOS_WAIT_FOREVER : block_time_tick;
    return rtos_sem_wait((rtos_sem_t *)semphr, timeout) ? 1 : 0;
}

__attribute__((section(".iram0.text")))
int32_t __wifi_semphr_give(void *semphr) {
    if (!semphr) return 0;
    rtos_sem_signal((rtos_sem_t *)semphr);
    return 1;
}

// ---------------------------------------------------------------------------
// Wi-Fi Driver State, PHY Init, Event Bridge & ZenNet L2 RX/TX
// ---------------------------------------------------------------------------
static volatile int32_t  g_wifi_state = 0; // 0=UNINIT, 1=IDLE, 2=SCANNING, 3=CONNECTING, 4=CONNECTED
static volatile bool     g_scan_done  = false;
static char              g_wifi_ssid[33];
static rtos_timer_t      s_net_tick_timer;
static volatile uint32_t s_l2_tx_ok   = 0;
static volatile uint32_t s_l2_tx_fail = 0;
static volatile uint32_t s_l2_rx_cnt  = 0;
static volatile int32_t  s_l2_last_rc = 0;
static volatile uint32_t s_l2_last_ret = 0;

static void wifi_net_tick_cb(void *arg) {
    (void)arg;
    zen_net_tick(rtos_get_tick());
}

const esp_phy_init_data_t *esp_phy_get_init_data(void) {
    return &phy_init_data;
}

void esp_phy_release_init_data(const esp_phy_init_data_t *data) {
    (void)data;
}

esp_err_t esp_event_send(system_event_t *event) {
    if (!event) return ESP_OK;
    switch (event->event_id) {
    case SYSTEM_EVENT_STA_START:
        if (g_wifi_state < 1) g_wifi_state = 1;
        break;
    case SYSTEM_EVENT_SCAN_DONE:
        g_scan_done = true;
        if (g_wifi_state == 2) g_wifi_state = 1;
        break;
    case SYSTEM_EVENT_STA_CONNECTED:
        g_wifi_state = 4;
        bsp_uart_puts("[wifi] Connected to AP!\n");
        zen_net_set_link(true);
        break;
    case SYSTEM_EVENT_STA_DISCONNECTED: {
        g_wifi_state = 1;
        char dbuf[64];
        snprintf(dbuf, sizeof(dbuf), "[wifi] Disconnected from AP (reason=%u).\n",
                 (unsigned)event->event_info[39]);
        bsp_uart_puts(dbuf);
        zen_net_set_link(false);
        break;
    }
    default:
        break;
    }
    return ESP_OK;
}

esp_err_t esp_event_post(esp_event_base_t base, int32_t id, void *data, size_t sz, uint32_t ticks) {
    (void)base; (void)data; (void)sz; (void)ticks;
    system_event_t ev;
    memset(&ev, 0, sizeof(ev));
    ev.event_id = (system_event_id_t)id;
    return esp_event_send(&ev);
}

static esp_err_t wifi_sta_rx_cb(void *buffer, uint16_t len, void *eb) {
    s_l2_rx_cnt++;
    if (buffer && len >= 14U) {
        zen_net_rx_frame((const uint8_t *)buffer, len);
    }
    if (eb) {
        esp_wifi_internal_free_rx_buffer(eb);
    } else if (buffer) {
        wifi_heap_free(buffer);
    }
    return ESP_OK;
}

static int wifi_tx_done_cb(esp_aio_t *aio) {
    if (aio) {
        s_l2_last_ret = (uint32_t)aio->ret;
        if (aio->arg) {
            wifi_heap_free(aio->arg);
        }
    }
    return ESP_OK;
}

// Low-level L2 TX used by both ZenNet and WPA2 EAPOL 4-way handshake
int esp_wifi_internal_tx(wifi_interface_t ifx, void *buffer, uint16_t len) {
    if (!buffer || len == 0 || g_wifi_state < 1) return -1;
    const uint8_t *u8buf = (const uint8_t *)buffer;
    if (len >= 18U && u8buf[12] == 0x88U && u8buf[13] == 0x8EU) {
        uint16_t elen = (uint16_t)(len - 14U);
        if (elen <= sizeof(s_last_eapol_body)) {
            memcpy(s_last_eapol_body, u8buf + 14U, elen);
            s_last_eapol_len = elen;
        }
    }
    uint8_t *raw = (uint8_t *)wifi_heap_malloc(len + EP_OFFSET);
    if (!raw) return -2;
    uint8_t *payload = raw + EP_OFFSET;
    memcpy(payload, buffer, len);
    esp_aio_t aio;
    aio.arg  = (char *)raw;
    aio.cb   = wifi_tx_done_cb;
    aio.fd   = (wifi_interface_t)ifx;
    aio.pbuf = (char *)payload;
    aio.len  = len;
    aio.ret  = 0;
    int rc = ieee80211_output_pbuf(&aio);
    if (rc != 0) {
        wifi_heap_free(raw);
        return -3;
    }
    return 0;
}

// ZenNet L2 TX hook
int32_t bsp_wifi_tx_frame(const uint8_t *frame, uint16_t len) {
    if (g_wifi_state != 4) return -1;
    int rc = esp_wifi_internal_tx((int)WIFI_IF_STA, (void *)frame, len);
    s_l2_last_rc = (int32_t)rc;
    if (rc == 0) {
        s_l2_tx_ok++;
    } else {
        s_l2_tx_fail++;
    }
    return (int32_t)rc;
}

void bsp_wifi_get_l2_stats(uint32_t out[5]) {
    if (!out) return;
    out[0] = s_l2_tx_ok;
    out[1] = s_l2_tx_fail;
    out[2] = s_l2_rx_cnt;
    out[3] = (uint32_t)s_l2_last_rc;
    out[4] = s_l2_last_ret;
}

// Public BSP Wi-Fi API called by bsp/esp8266/wifi.zc
int32_t bsp_wifi_init(void) {
    if (g_wifi_state >= 1) return 0;

    // Match ESP8266_RTOS_SDK v3.4 startup.c order: esp_phy_init_clk() + base_gpio_init() BEFORE esp_wifi_init()
    {
        while (((*(volatile uint32_t *)0x6000001CUL >> 16) & 0xFFU) != 0U) {}
        memset(s_phy_init_data, 0, sizeof(s_phy_init_data));
        memcpy(s_phy_init_data, phy_init_data.params, 128);
        (void)rtc_init();
        rtc_init_clk(s_phy_init_data);
        *(volatile uint32_t *)0x60000014UL = (80000000UL + 57600UL) / 115200UL;
        (void)base_gpio_init();
    }

    mac_init();
    esp_wifi_set_rx_pbuf_mem_type(WIFI_RX_PBUF_DRAM);

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    cfg.nvs_enable = 0;
    esp_err_t err = esp_wifi_init_internal(&cfg);
    if (err != ESP_OK) return (int32_t)err;
    (void)esp_wifi_internal_set_log_level((wifi_log_level_t)2);
    (void)esp_wifi_internal_set_log_mod(0xFFFFFFFFU);

    // Register pure Zen-C WPA2-PSK supplicant callbacks (ESP8266 v3.4 struct wpa_funcs layout)
    for (uint32_t i = 0; i < 32U; i++) {
        s_wpa_funcs[i] = 0U;
    }
    s_wpa_funcs[0]  = (uint32_t)(uintptr_t)wifi_wpa2_sta_init;
    s_wpa_funcs[1]  = (uint32_t)(uintptr_t)wifi_wpa2_sta_deinit;
    s_wpa_funcs[2]  = (uint32_t)(uintptr_t)wifi_wpa2_sta_connect;
    s_wpa_funcs[3]  = (uint32_t)(uintptr_t)wifi_wpa2_sta_disconnected;
    s_wpa_funcs[4]  = (uint32_t)(uintptr_t)wifi_wpa2_sta_rx_eapol;
    s_wpa_funcs[5]  = (uint32_t)(uintptr_t)wifi_wpa2_sta_in_4way;
    s_wpa_funcs[13] = (uint32_t)(uintptr_t)wpa_parse_ie_esp8266;
    (void)esp_wifi_register_wpa_cb_internal(s_wpa_funcs);

    err = esp_wifi_set_mode(WIFI_MODE_STA);
    if (err != ESP_OK) return (int32_t)err;

    err = esp_wifi_start();
    if (err != ESP_OK) return (int32_t)err;

    // Limit peak PA burst current (~80 mA vs ~370 mA at +20.5 dBm) for USB-UART SOT-23 3.3V LDO adapters
    (void)esp_wifi_set_max_tx_power(20);
    (void)esp_wifi_set_ps(WIFI_PS_NONE);

    (void)esp_wifi_internal_reg_rxcb(WIFI_IF_STA, wifi_sta_rx_cb);

    uint8_t mac[6];
    esp8266_read_factory_mac(mac);
    zen_net_init(mac, (void *)bsp_wifi_tx_frame);
    rtos_timer_init(&s_net_tick_timer, wifi_net_tick_cb, NULL);
    rtos_timer_start(&s_net_tick_timer, 50U, true);

    g_wifi_state = 1;
    rtos_delay(100U); // Let ppT finish STA_START initialization
    return 0;
}

int32_t bsp_wifi_get_state(void) { return g_wifi_state; }

void bsp_wifi_get_mac(uint8_t out_mac[6]) {
    esp8266_read_factory_mac(out_mac);
}

int32_t bsp_wifi_scan(wifi_ap_record_t *out_aps, uint16_t max_aps) {
    if (bsp_wifi_init() != 0) return -1;
    g_scan_done = false;
    g_wifi_state = 2;
    wifi_scan_config_t sc;
    memset(&sc, 0, sizeof(sc));
    esp_err_t err = esp_wifi_scan_start(&sc, false);
    if (err != ESP_OK) {
        g_wifi_state = 1;
        return -2;
    }
    uint32_t start = rtos_get_tick();
    while (!g_scan_done && (rtos_get_tick() - start) < 5000U) {
        rtos_delay(50U);
    }
    uint16_t num = max_aps;
    if (esp_wifi_scan_get_ap_records(&num, out_aps) != ESP_OK) {
        return 0;
    }
    return (int32_t)num;
}

int32_t bsp_wifi_connect(const char *ssid, const char *pass) {
    if (!ssid || ssid[0] == '\0') return -1;
    if (bsp_wifi_init() != 0) return -2;

    if (g_wifi_state == 3 || g_wifi_state == 4) {
        (void)esp_wifi_disconnect();
        wifi_wpa2_reset();
        rtos_delay(30U);
    }

    wifi_config_t wcfg;
    memset(&wcfg, 0, sizeof(wcfg));
    wcfg.sta.threshold.authmode = (pass && pass[0]) ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
    strncpy((char *)wcfg.sta.ssid, ssid, sizeof(wcfg.sta.ssid) - 1);
    if (pass && pass[0] != '\0') {
        strncpy((char *)wcfg.sta.password, pass, sizeof(wcfg.sta.password) - 1);
    }
    strncpy(g_wifi_ssid, ssid, sizeof(g_wifi_ssid) - 1);

    esp_err_t err = esp_wifi_set_config(WIFI_IF_STA, &wcfg);
    if (err != ESP_OK) return (int32_t)err;

    g_wifi_state = 3;
    return (int32_t)esp_wifi_connect();
}

int32_t bsp_wifi_disconnect(void) {
    if (g_wifi_state < 1) return 0;
    g_wifi_state = 1;
    return (int32_t)esp_wifi_disconnect();
}

int32_t bsp_wifi_set_txpwr(int32_t pwr) {
    if (bsp_wifi_init() != 0) return -1;
    return (int32_t)esp_wifi_set_max_tx_power((int8_t)pwr);
}
