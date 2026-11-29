#ifndef ZEN_MDNS_H
#define ZEN_MDNS_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ZEN_MDNS_PORT     5353
#define ZEN_MDNS_MCAST_IP 0xE00000FBU /* 224.0.0.251 */

// Internal hooks called by net/zen_net.zc
void        zen_mdns_init(void);
void        zen_mdns_rx(uint32_t src_ip, uint16_t src_port, const uint8_t *pkt, size_t len);

// Public mDNS Responder & .local Resolver API (RFC 6762 / DNS-SD RFC 6763)
void        zen_mdns_set_hostname(const char *name);
const char *zen_mdns_get_hostname(void);
bool        zen_mdns_is_local_name(const char *host);
int32_t     zen_mdns_announce(void);
bool        zen_mdns_resolve(const char *host, uint32_t *out_ip, uint32_t timeout_ms);
bool        zen_mdns_resolve6(const char *host, uint8_t out_ip6[16], uint32_t timeout_ms);

// Diagnostics
uint32_t    zen_mdns_get_rx_queries(void);
uint32_t    zen_mdns_get_tx_responses(void);

#ifdef __cplusplus
}
#endif

#endif // ZEN_MDNS_H
