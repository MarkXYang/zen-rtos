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

// Single-connection handler (also directly callable by host unit tests)
void     zen_httpd_handle_conn(int32_t slot);

#ifdef __cplusplus
}
#endif

#endif // ZEN_HTTPD_H
