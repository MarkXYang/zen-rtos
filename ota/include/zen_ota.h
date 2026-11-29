#ifndef ZEN_OTA_H
#define ZEN_OTA_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ZEN_OTA_SLOT_B_ADDR   0x180000UL
#define ZEN_OTA_MAX_SIZE      0x180000UL // 1.5 MB

// Low-level .iram1 atomic committer (bsp/esp32c6/flash_hal.c or host test mock)
int32_t bsp_ota_commit_and_reboot(uint32_t image_size);

// ZenOTA Streaming Staging & Verification API (ota/zen_ota.zc)
int32_t zen_ota_begin(void);
int32_t zen_ota_write(const uint8_t *data, uint32_t len);
int32_t zen_ota_finish(const char *expected_sha256_hex);
bool    zen_ota_verify_staged(uint32_t *out_size, uint8_t out_sha256[32]);
int32_t zen_ota_apply(void);
int32_t zen_ota_fetch(bool use_tls, const char *host, uint16_t port,
                      const char *path, const char *expected_sha256_hex,
                      uint32_t timeout_ms);
void    zen_ota_get_last_sha256(uint8_t out_sha256[32]);
uint32_t zen_ota_get_last_size(void);

#ifdef __cplusplus
}
#endif

#endif // ZEN_OTA_H
