#ifndef ZEN_WS_H
#define ZEN_WS_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

// RFC 6455 WebSocket Frame Opcodes
#define ZEN_WS_OP_CONT   0x0
#define ZEN_WS_OP_TEXT   0x1
#define ZEN_WS_OP_BIN    0x2
#define ZEN_WS_OP_CLOSE  0x8
#define ZEN_WS_OP_PING   0x9
#define ZEN_WS_OP_PONG   0xA

// Low-level RFC 6455 primitives (also unit-tested directly)
size_t      zen_base64_encode(const uint8_t *in, size_t in_len, char *out, size_t out_cap);
bool        zen_ws_compute_accept(const char *sec_key, char *out_accept, size_t out_cap);
size_t      zen_ws_build_frame(uint8_t *out, size_t out_cap, uint8_t opcode,
                               const uint8_t *payload, uint16_t plen,
                               const uint8_t mask_key[4]);
int32_t     zen_ws_parse_frame(const uint8_t *in, size_t in_len,
                               uint8_t *out_opcode, uint8_t *out_payload,
                               uint16_t out_cap, uint16_t *out_plen);

// High-level RFC 6455 WebSocket Client API (ws://host[:port]/path over ZenTCP)
int32_t     zen_ws_connect(const char *host, uint16_t port, const char *path, uint32_t timeout_ms);
int32_t     zen_ws_connect_tls(const char *host, uint16_t port, const char *path, uint32_t timeout_ms);
int32_t     zen_ws_send(uint8_t opcode, const uint8_t *data, uint16_t len, uint32_t timeout_ms);
int32_t     zen_ws_send_text(const char *text, uint32_t timeout_ms);
int32_t     zen_ws_send_bin(const uint8_t *data, uint16_t len, uint32_t timeout_ms);
int32_t     zen_ws_ping(const uint8_t *data, uint16_t len, uint32_t timeout_ms);
// Returns >=0 payload length on Text/Binary frame, 0 on clean Close, -2 on timeout, -1 on error
int32_t     zen_ws_recv(uint8_t *out_opcode, uint8_t *buf, uint16_t cap, uint32_t timeout_ms);
void        zen_ws_close(void);

// Session status helpers
bool        zen_ws_is_connected(void);
const char *zen_ws_get_host(void);
uint16_t    zen_ws_get_port(void);
const char *zen_ws_get_path(void);
uint32_t    zen_ws_get_tx_count(void);
uint32_t    zen_ws_get_rx_count(void);

#ifdef __cplusplus
}
#endif

#endif // ZEN_WS_H
