#ifndef ZEN_MQTT_H
#define ZEN_MQTT_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

// MQTT v3.1.1 Control Packet Types (high nibble of fixed header byte 0)
#define ZEN_MQTT_PKT_CONNECT      1
#define ZEN_MQTT_PKT_CONNACK      2
#define ZEN_MQTT_PKT_PUBLISH      3
#define ZEN_MQTT_PKT_PUBACK       4
#define ZEN_MQTT_PKT_SUBSCRIBE    8
#define ZEN_MQTT_PKT_SUBACK       9
#define ZEN_MQTT_PKT_UNSUBSCRIBE 10
#define ZEN_MQTT_PKT_UNSUBACK    11
#define ZEN_MQTT_PKT_PINGREQ     12
#define ZEN_MQTT_PKT_PINGRESP    13
#define ZEN_MQTT_PKT_DISCONNECT  14

// Callback invoked when a PUBLISH message arrives during zen_mqtt_poll()
typedef void (*zen_mqtt_msg_cb_t)(const char *topic, const uint8_t *payload, uint16_t len);

// Low-level MQTT v3.1.1 packet codec & wildcard topic filter matcher
size_t      zen_mqtt_encode_len(uint32_t rem_len, uint8_t *out);
int32_t     zen_mqtt_decode_len(const uint8_t *buf, size_t cap, uint32_t *out_len);
bool        zen_mqtt_topic_match(const char *filter, const char *topic);

size_t      zen_mqtt_build_connect(uint8_t *buf, size_t cap,
                                   const char *client_id, const char *user, const char *pass,
                                   uint16_t keepalive_sec);
size_t      zen_mqtt_build_publish(uint8_t *buf, size_t cap,
                                   const char *topic, const uint8_t *payload, uint16_t plen,
                                   uint8_t qos, bool retain, uint16_t pkt_id);
size_t      zen_mqtt_build_subscribe(uint8_t *buf, size_t cap,
                                     uint16_t pkt_id, const char *topic, uint8_t qos);
size_t      zen_mqtt_build_unsubscribe(uint8_t *buf, size_t cap,
                                       uint16_t pkt_id, const char *topic);

// High-level MQTT v3.1.1 client session API (runs over ZenTCP)
void        zen_mqtt_set_callback(void *cb);
int32_t     zen_mqtt_connect(const char *host, uint16_t port,
                             const char *client_id, const char *user, const char *pass,
                             uint16_t keepalive_sec, uint32_t timeout_ms);
int32_t     zen_mqtt_connect_tls(const char *host, uint16_t port,
                                 const char *client_id, const char *user, const char *pass,
                                 uint16_t keepalive_sec, uint32_t timeout_ms);
int32_t     zen_mqtt_publish(const char *topic, const uint8_t *payload, uint16_t len,
                             uint8_t qos, bool retain, uint32_t timeout_ms);
int32_t     zen_mqtt_subscribe(const char *topic, uint8_t qos, uint32_t timeout_ms);
int32_t     zen_mqtt_unsubscribe(const char *topic, uint32_t timeout_ms);
int32_t     zen_mqtt_ping(uint32_t timeout_ms);
int32_t     zen_mqtt_poll(uint32_t timeout_ms);
void        zen_mqtt_disconnect(void);

// Session status helpers
bool        zen_mqtt_is_connected(void);
const char *zen_mqtt_get_broker(void);
uint16_t    zen_mqtt_get_port(void);
const char *zen_mqtt_get_client_id(void);
uint16_t    zen_mqtt_get_keepalive(void);
uint32_t    zen_mqtt_get_tx_count(void);
uint32_t    zen_mqtt_get_rx_count(void);

#ifdef __cplusplus
}
#endif

#endif // ZEN_MQTT_H
