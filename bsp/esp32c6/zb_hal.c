// ZenRTOS ESP32-C6 Bare-Metal IEEE 802.15.4 (ZB_MAC @ 0x600A3000) HAL (Phase 13)
// Zero extra binary blobs — drives the open ESP32-C6 ZB_MAC registers directly
// atop the shared 2.4 GHz PHY + BTBB baseband.

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "rtos.h"

extern void bsp_modem_phy_bt_enable(void);
extern void bsp_coex_zb_enable(void);
extern void bt_bb_set_zb_tx_on_delay(uint16_t delay);
extern void wifi_drv_read_mac(uint8_t mac_out[6]);

// ESP32-C6 Modem Syscon Clock & Reset Registers (exact offsets from modem_syscon_reg.h)
#define MODEM_SYSCON_CLK_CONF_REG      (*(volatile uint32_t *)0x600A9804UL)
#define MODEM_SYSCON_CLK_FORCE_ON_REG  (*(volatile uint32_t *)0x600A9808UL)
#define MODEM_SYSCON_CLK_POWER_ST_REG  (*(volatile uint32_t *)0x600A980CUL)
#define MODEM_SYSCON_RST_CONF_REG      (*(volatile uint32_t *)0x600A9810UL)

// ESP32-C6 IEEE 802.15.4 ZB_MAC Base (0x600A3000)
#define ZB_BASE                  0x600A3000UL
#define ZB_REG(off)              (*(volatile uint32_t *)(ZB_BASE + (off)))

#define ZB_CMD_REG               ZB_REG(0x00)
#define ZB_CONF_REG              ZB_REG(0x04)
#define ZB_MP0_SHORT_REG         ZB_REG(0x08)
#define ZB_MP0_PAN_REG           ZB_REG(0x0C)
#define ZB_MP0_EXT0_REG          ZB_REG(0x10)
#define ZB_MP0_EXT1_REG          ZB_REG(0x14)
#define ZB_CHANNEL_REG           ZB_REG(0x48)
#define ZB_TX_POWER_REG          ZB_REG(0x4C)
#define ZB_ED_DURATION_REG       ZB_REG(0x50)
#define ZB_ED_CFG_REG            ZB_REG(0x54)
#define ZB_EVENT_EN_REG          ZB_REG(0x60)
#define ZB_EVENT_STATUS_REG      ZB_REG(0x64)
#define ZB_PTI_REG               ZB_REG(0x70)
#define ZB_TXRX_STATUS_REG       ZB_REG(0x88)
#define ZB_DMA_TX_ADDR_REG       ZB_REG(0xD0)
#define ZB_DMA_RX_ADDR_REG       ZB_REG(0xE0)
#define ZB_RXON_DELAY_REG        ZB_REG(0x110)
#define ZB_DBG_ED_COEX_REG       ZB_REG(0x168)
#define ZB_DBG_TX_COEX_REG       ZB_REG(0x174)
#define ZB_VERSION_REG           ZB_REG(0x184)

// ZB_MAC Commands & Event Bits
#define ZB_CMD_TX_START          0x41UL
#define ZB_CMD_RX_START          0x42UL
#define ZB_CMD_CCA_TX_START      0x43UL
#define ZB_CMD_ED_START          0x44UL
#define ZB_CMD_STOP              0x45UL

#define ZB_EVT_TX_DONE           (1UL << 0)
#define ZB_EVT_RX_DONE           (1UL << 1)
#define ZB_EVT_RX_ABORT          (1UL << 4)
#define ZB_EVT_TX_ABORT          (1UL << 5)
#define ZB_EVT_ED_DONE           (1UL << 6)

// Static 4-byte-aligned DMA buffers in HP SRAM
static uint8_t s_zb_tx_buf[132] __attribute__((aligned(4)));
static uint8_t s_zb_rx_buf[132] __attribute__((aligned(4)));
static bool    s_zb_inited = false;
static uint8_t s_zb_channel = 15;

int32_t zb_hal_init(void) {
    if (s_zb_inited) return 0;

    // Bring up shared 2.4 GHz PHY + BT/ZB baseband
    bsp_modem_phy_bt_enable();

    // Enable ZB power state + ZB APB (bit 23) + ZB MAC (bit 24) clocks & force-on
    MODEM_SYSCON_CLK_POWER_ST_REG |= (0x6UL << 24); // ZB_ST_MAP = ACTIVE | MODEM
    MODEM_SYSCON_CLK_CONF_REG     |= (1UL << 23) | (1UL << 24);
    MODEM_SYSCON_CLK_FORCE_ON_REG |= (1UL << 23) | (1UL << 24);

    // Pulse ZB MAC reset (RST_ZBMAC = bit 24 @ 0x600A9810)
    MODEM_SYSCON_RST_CONF_REG |= (1UL << 24);
    MODEM_SYSCON_RST_CONF_REG &= ~(1UL << 24);

    ZB_CMD_REG          = ZB_CMD_STOP;
    // Enable ZB_MAC event status bits (EVENT_STATUS is gated by EVENT_EN on ESP32-C6)
    ZB_EVENT_EN_REG     = 0x1CFFUL;
    ZB_EVENT_STATUS_REG = 0x1FFFUL;
    // Configure ED sample mode = AVG, BTBB TX/RX turn-on delays, and Coex RF grant
    ZB_ED_CFG_REG      |= (1UL << 13);
    bt_bb_set_zb_tx_on_delay(50);
    ZB_RXON_DELAY_REG   = 50UL;
    bsp_coex_zb_enable();
    ZB_PTI_REG          = 0xFFUL; // Force max PTI=15 after coex init (never leave 0!)

    // Program EUI-64 derived from factory 48-bit MAC (MAC[0..2] || FF:FE || MAC[3..5])
    uint8_t mac[6];
    wifi_drv_read_mac(mac);
    uint8_t eui[8] = { mac[5], mac[4], mac[3], 0xFE, 0xFF, mac[2], mac[1], mac[0] };
    ZB_MP0_EXT0_REG = (uint32_t)eui[0] | ((uint32_t)eui[1] << 8) | ((uint32_t)eui[2] << 16) | ((uint32_t)eui[3] << 24);
    ZB_MP0_EXT1_REG = (uint32_t)eui[4] | ((uint32_t)eui[5] << 8) | ((uint32_t)eui[6] << 16) | ((uint32_t)eui[7] << 24);

    // Default PAN ID 0xCAFE, Short Addr 0x0001, Channel 15 (2425 MHz), TX Power 15
    // IMPORTANT: preserve reset default of ZB_CONF_REG (especially coex_arb_delay bits 16..23!)
    ZB_MP0_PAN_REG   = 0xCAFEUL;
    ZB_MP0_SHORT_REG = 0x0001UL;
    ZB_CONF_REG     |= (1UL << 28) | (1UL << 0) | (1UL << 3); // multipan0 | auto_ack_tx | auto_ack_rx
    ZB_CHANNEL_REG   = (uint32_t)((15 - 11) * 5 + 3);
    ZB_TX_POWER_REG  = 15UL;
    s_zb_channel     = 15;
    s_zb_inited      = true;
    return 0;
}

bool zb_hal_is_inited(void) { return s_zb_inited; }

uint32_t zb_hal_get_version(void) {
    return s_zb_inited ? ZB_VERSION_REG : 0UL;
}

int32_t zb_hal_set_channel(uint8_t ch) {
    if (!s_zb_inited || ch < 11 || ch > 26) return -1;
    ZB_CMD_REG     = ZB_CMD_STOP;
    ZB_CHANNEL_REG = (uint32_t)((ch - 11) * 5 + 3);
    s_zb_channel   = ch;
    return 0;
}

uint8_t zb_hal_get_channel(void) { return s_zb_channel; }

int32_t zb_hal_set_pan_short(uint16_t pan_id, uint16_t short_addr) {
    if (!s_zb_inited) return -1;
    ZB_MP0_PAN_REG   = (uint32_t)pan_id;
    ZB_MP0_SHORT_REG = (uint32_t)short_addr;
    return 0;
}

int32_t zb_hal_ed_scan(uint8_t ch, int8_t *out_rssi) {
    if (!s_zb_inited || ch < 11 || ch > 26) return -1;
    ZB_CMD_REG          = ZB_CMD_STOP;
    ZB_CHANNEL_REG      = (uint32_t)((ch - 11) * 5 + 3);
    ZB_ED_DURATION_REG  = 250UL; // ~4 ms Energy Detection window
    ZB_EVENT_STATUS_REG = 0x1FFFUL;
    ZB_CMD_REG          = ZB_CMD_ED_START;

    uint32_t start = rtos_get_tick();
    while ((ZB_EVENT_STATUS_REG & ZB_EVT_ED_DONE) == 0UL) {
        if ((rtos_get_tick() - start) >= 50UL) {
            ZB_CMD_REG = ZB_CMD_STOP;
            return -2;
        }
        rtos_delay(1);
    }
    int8_t rssi = (int8_t)((ZB_ED_CFG_REG >> 16) & 0xFFUL);
    ZB_EVENT_STATUS_REG = ZB_EVT_ED_DONE;
    // Restore active channel
    ZB_CHANNEL_REG = (uint32_t)((s_zb_channel - 11) * 5 + 3);
    if (out_rssi) *out_rssi = rssi;
    return 0;
}

int32_t zb_hal_tx_frame(const uint8_t *mpdu, uint8_t len) {
    if (!s_zb_inited || !mpdu || len < 3 || len > 125) return -1;
    // PHR byte = len + 2 (hardware appends 2-byte ITU-T CRC-16 FCS)
    s_zb_tx_buf[0] = (uint8_t)(len + 2U);
    for (uint8_t i = 0; i < len; i++) {
        s_zb_tx_buf[1 + i] = mpdu[i];
    }
    ZB_CMD_REG          = ZB_CMD_STOP;
    ZB_DMA_TX_ADDR_REG  = (uint32_t)s_zb_tx_buf;
    ZB_EVENT_STATUS_REG = 0x1FFFUL;
    ZB_CMD_REG          = ZB_CMD_TX_START;

    uint32_t start = rtos_get_tick();
    while ((ZB_EVENT_STATUS_REG & (ZB_EVT_TX_DONE | ZB_EVT_TX_ABORT)) == 0UL) {
        if ((rtos_get_tick() - start) >= 100UL) {
            ZB_CMD_REG = ZB_CMD_STOP;
            return -2;
        }
        rtos_delay(1);
    }
    uint32_t ev = ZB_EVENT_STATUS_REG;
    ZB_EVENT_STATUS_REG = ev;
    return (ev & ZB_EVT_TX_DONE) ? 0 : -3;
}

int32_t zb_hal_rx_poll(uint8_t *out_mpdu, uint8_t cap, int8_t *out_rssi, uint32_t timeout_ms) {
    if (!s_zb_inited || !out_mpdu || cap == 0) return -1;
    ZB_CMD_REG          = ZB_CMD_STOP;
    ZB_CONF_REG        |= (1UL << 7); // Enable promiscuous mode for sniffer
    ZB_DMA_RX_ADDR_REG  = (uint32_t)s_zb_rx_buf;
    ZB_EVENT_STATUS_REG = 0x1FFFUL;
    ZB_CMD_REG          = ZB_CMD_RX_START;

    uint32_t start = rtos_get_tick();
    while ((ZB_EVENT_STATUS_REG & ZB_EVT_RX_DONE) == 0UL) {
        if ((ZB_EVENT_STATUS_REG & ZB_EVT_RX_ABORT) != 0UL) {
            ZB_EVENT_STATUS_REG = ZB_EVT_RX_ABORT;
            ZB_CMD_REG = ZB_CMD_RX_START;
        }
        if ((rtos_get_tick() - start) >= timeout_ms) {
            ZB_CMD_REG = ZB_CMD_STOP;
            return 0; // Timeout (no frame)
        }
        rtos_delay(2);
    }
    ZB_EVENT_STATUS_REG = ZB_EVT_RX_DONE;
    ZB_CMD_REG = ZB_CMD_STOP;

    uint8_t phr = s_zb_rx_buf[0];
    if (phr < 3 || phr > 127) return 0;
    uint8_t mpdu_len = (uint8_t)(phr - 2U); // Strip 2-byte RSSI/LQI trailer
    if (mpdu_len > cap) mpdu_len = cap;
    for (uint8_t i = 0; i < mpdu_len; i++) {
        out_mpdu[i] = s_zb_rx_buf[1 + i];
    }
    if (out_rssi) {
        *out_rssi = (int8_t)s_zb_rx_buf[phr - 1U];
    }
    return (int32_t)mpdu_len;
}
