#ifndef ZEN_STORAGE_H
#define ZEN_STORAGE_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

// Flash Partition Constants (ESP32-C6 4 MB QSPI NOR)
#define ZEN_FLASH_SLOT_A_BASE  0x000000UL
#define ZEN_FLASH_SLOT_B_BASE  0x180000UL
#define ZEN_FLASH_FS_BASE      0x300000UL
#define ZEN_FLASH_KV_BANK0     0x3E0000UL
#define ZEN_FLASH_KV_BANK1     0x3F0000UL
#define ZEN_FLASH_SECTOR_SIZE  4096UL

// Low-level XIP-Safe Flash HAL (bsp/esp32c6/flash_hal.c or host test mock)
int32_t  bsp_flash_erase_sector(uint32_t addr);
int32_t  bsp_flash_write(uint32_t addr, const uint8_t *src, uint32_t len);
int32_t  bsp_flash_read(uint32_t addr, uint8_t *dst, uint32_t len);

// ZenKV: Dual-Bank Wear-Leveled CRC-32 Key-Value NVS (storage/zen_kv.zc)
int32_t  zen_kv_init(void);
int32_t  zen_kv_format(void);
int32_t  zen_kv_set(const char *key, const uint8_t *val, uint16_t len);
int32_t  zen_kv_get(const char *key, uint8_t *out, uint16_t cap);
int32_t  zen_kv_del(const char *key);
uint32_t zen_kv_count(void);
bool     zen_kv_get_key_at(uint32_t idx, char *out_key, size_t cap, uint16_t *out_vlen);
uint32_t zen_kv_used_bytes(void);
uint32_t zen_kv_active_bank(void);
uint32_t zen_kv_generation(void);

// ZenFS: CRC-32 Sector-Based Flash Filesystem (storage/zen_fs.zc)
int32_t  zen_fs_init(void);
int32_t  zen_fs_format(void);
int32_t  zen_fs_write(const char *name, const uint8_t *data, uint32_t len);
int32_t  zen_fs_read(const char *name, uint8_t *out, uint32_t cap);
int32_t  zen_fs_remove(const char *name);
uint32_t zen_fs_count(void);
bool     zen_fs_get_entry(uint32_t idx, char *out_name, size_t cap, uint32_t *out_size);

#ifdef __cplusplus
}
#endif

#endif // ZEN_STORAGE_H
