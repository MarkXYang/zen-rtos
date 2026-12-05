#ifndef ZEN_HTTPD_H
#define ZEN_HTTPD_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

// Embedded HTTP/1.1 + RFC 6455 WebSocket Server (default port 80)
int32_t  zen_httpd_start(uint16_t port);
void     zen_httpd_stop(void);
bool     zen_httpd_is_running(void);
uint16_t zen_httpd_get_port(void);
uint32_t zen_httpd_get_req_count(void);
uint32_t zen_httpd_get_ws_count(void);

// Optional application hooks for custom routes, WebSocket commands, and status JSON
typedef bool (*zen_httpd_http_hook_t)(int32_t slot, const uint8_t *req, size_t rlen,
                                      size_t hdr_end, uint8_t *tx, size_t tx_cap);
typedef bool (*zen_httpd_ws_cmd_hook_t)(const uint8_t *payload, size_t plen);
typedef size_t (*zen_httpd_status_hook_t)(uint8_t *buf, size_t cap);

void     zen_httpd_set_app_hooks(zen_httpd_http_hook_t on_http,
                                 zen_httpd_ws_cmd_hook_t on_ws_cmd,
                                 zen_httpd_status_hook_t on_status);
void     zen_httpd_send_response(int32_t slot, const char *status, const char *ctype,
                                 const uint8_t *body, size_t blen);
void     zen_httpd_ws_notify(void);

// Single-connection handler (also directly callable by host unit tests)
void     zen_httpd_handle_conn(int32_t slot);

#ifdef __cplusplus
}
#endif

#endif // ZEN_HTTPD_H
