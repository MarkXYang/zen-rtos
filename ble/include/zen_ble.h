#ifndef ZEN_BLE_H
#define ZEN_BLE_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ZEN_BLE_MAX_SCAN_RESULTS 16

// Core ZenBLE Host Lifecycle & HCI Event Entry Point
int32_t     zen_ble_init(void);
void        zen_ble_rx_hci_evt(const uint8_t *ev, uint16_t len);
bool        zen_ble_parse_ad_name(const uint8_t *ad, size_t ad_len, char *out_name, size_t cap);

// GAP Observer / Scanner
int32_t     zen_ble_scan_start(void);
int32_t     zen_ble_scan_stop(void);
uint32_t    zen_ble_scan_count(void);
bool        zen_ble_scan_get_entry(uint32_t idx, uint8_t out_addr[6], uint8_t *out_type,
                                   int8_t *out_rssi, char *out_name, size_t name_cap);

// GAP Broadcaster / Connectable Peripheral
int32_t     zen_ble_adv_start(const char *dev_name);
int32_t     zen_ble_adv_stop(void);
bool        zen_ble_is_advertising(void);
const char *zen_ble_get_adv_name(void);

// GAP Connection State
bool        zen_ble_is_connected(void);
uint16_t    zen_ble_get_conn_handle(void);
void        zen_ble_get_peer_addr(uint8_t out_addr[6]);
uint8_t     zen_ble_get_peer_addr_type(void);

// Phase B3: L2CAP + ATT + GATT Server & Nordic UART Service (NUS)
void        zen_ble_rx_hci_acl(const uint8_t *acl, uint16_t len);
void        zen_ble_gatt_on_disconnect(void);
void        zen_ble_nus_set_rx_cb(void *cb);
int32_t     zen_ble_nus_notify(const uint8_t *data, uint16_t len);
uint16_t    zen_ble_gatt_get_mtu(void);
bool        zen_ble_nus_is_subscribed(void);
uint32_t    zen_ble_nus_rx_count(void);
uint32_t    zen_ble_nus_tx_count(void);

#ifdef __cplusplus
}
#endif

#endif // ZEN_BLE_H
