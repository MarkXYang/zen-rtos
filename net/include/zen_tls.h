#ifndef ZEN_TLS_H
#define ZEN_TLS_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

// RFC 8446 TLS 1.3 Client API (TLS_CHACHA20_POLY1305_SHA256 + X25519 over ZenTCP)
int32_t  zen_tls_connect(const char *host, uint16_t port, uint32_t timeout_ms);
int32_t  zen_tls_send(const uint8_t *data, uint16_t len, uint32_t timeout_ms);
int32_t  zen_tls_recv(uint8_t *buf, uint16_t cap, uint32_t timeout_ms);
void     zen_tls_close(void);
bool     zen_tls_is_connected(void);

// HTTPS/1.1 GET Client Helper (default port 443)
int32_t  zen_https_get(const char *host, uint16_t port, const char *path,
                       uint8_t *out_buf, uint16_t cap, uint32_t timeout_ms);

#ifdef __cplusplus
}
#endif

#endif // ZEN_TLS_H
