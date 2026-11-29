#ifndef ZEN_154_H
#define ZEN_154_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

// Low-level Bare-Metal ESP32-C6 ZB_MAC HAL (bsp/esp32c6/zb_hal.c or host test mock)
int32_t  zb_hal_init(void);
bool     zb_hal_is_inited(void);
uint32_t zb_hal_get_version(void);
int32_t  zb_hal_set_channel(uint8_t ch);
uint8_t  zb_hal_get_channel(void);
int32_t  zb_hal_set_pan_short(uint16_t pan_id, uint16_t short_addr);
int32_t  zb_hal_ed_scan(uint8_t ch, int8_t *out_rssi);
int32_t  zb_hal_tx_frame(const uint8_t *mpdu, uint8_t len);
int32_t  zb_hal_rx_poll(uint8_t *out_mpdu, uint8_t cap, int8_t *out_rssi, uint32_t timeout_ms);

// Zen154 Pure Zen-C IEEE 802.15.4-2015 MAC & RFC 6282 6LoWPAN API (ieee802154/zen_154.zc)
int32_t  zen_154_init(uint8_t ch, uint16_t pan_id, uint16_t short_addr);
uint16_t zen_154_crc16(const uint8_t *data, size_t len);
int32_t  zen_154_build_data_frame(uint8_t *out, size_t cap, uint8_t seq,
                                  uint16_t pan_id, uint16_t dst_short, uint16_t src_short,
                                  const uint8_t *payload, size_t plen);
bool     zen_154_parse_frame(const uint8_t *mpdu, size_t len,
                             uint8_t *out_type, uint8_t *out_seq,
                             uint16_t *out_pan, uint16_t *out_dst, uint16_t *out_src,
                             size_t *out_pay_off, size_t *out_pay_len);
int32_t  zen_154_tx_data(uint16_t dst_short, const uint8_t *payload, size_t plen);
uint16_t zen_154_get_pan_id(void);
uint16_t zen_154_get_short_addr(void);
uint32_t zen_154_get_tx_count(void);
uint32_t zen_154_get_rx_count(void);

// RFC 6282 6LoWPAN IPHC + UDP NHC Header Compression / Decompression
int32_t  zen_6lowpan_compress_udp(const uint8_t *ipv6_udp_pkt, size_t pkt_len,
                                  uint8_t *out_buf, size_t cap);
int32_t  zen_6lowpan_decompress_udp(const uint8_t *comp, size_t comp_len,
                                    uint8_t *out_ipv6_udp, size_t cap);

#ifdef __cplusplus
}
#endif

#endif // ZEN_154_H
