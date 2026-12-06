// ZenRTOS ESP32-C6 XIP-Safe SPI NOR Flash HAL (Phase 10)
// All flash erase/write/read operations run from HP SRAM (.iram1) with interrupts
// masked and ICache suspended via ESP32-C6 ROM routines so Flash XIP never faults.

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

// ESP32-C6 ROM SPI Flash & Cache routines (linked via esp32c6.rom.ld)
extern void     esp_rom_spiflash_attach(uint32_t ishspi, bool legacy);
extern int      esp_rom_spiflash_config_param(uint32_t device_id, uint32_t chip_size,
                                              uint32_t block_size, uint32_t sector_size,
                                              uint32_t page_size, uint32_t status_mask);
extern int      esp_rom_spiflash_unlock(void);
extern int      esp_rom_spiflash_erase_sector(uint32_t sector_num);
extern int      esp_rom_spiflash_write(uint32_t dest_addr, const uint32_t *src, int32_t len);
extern int      esp_rom_spiflash_read(uint32_t src_addr, uint32_t *dest, int32_t len);
extern uint32_t Cache_Suspend_ICache(void);
extern void     Cache_Resume_ICache(uint32_t val);
extern void     esp_rom_software_reset_system(void);

// Safety bounds: protect Active XIP Slot A (0x000000..0x17FFFF)
#define ZEN_FLASH_SAFE_MIN   0x180000UL
#define ZEN_FLASH_SLOT_B     0x180000UL
#define ZEN_FLASH_SLOT_MAX   0x180000UL // 1.5 MB max firmware image
#define ZEN_FLASH_TOTAL_SIZE 0x400000UL
#define ZEN_FLASH_SECTOR_SZ  4096UL

#define IRAM_FN __attribute__((section(".iram1"), noinline))

static inline uint32_t flash_irq_disable(void) {
    uint32_t mstatus;
    __asm__ volatile("csrrci %0, mstatus, 8" : "=r"(mstatus) :: "memory");
    return mstatus;
}

static inline void flash_irq_restore(uint32_t mstatus) {
    if (mstatus & 8U) {
        __asm__ volatile("csrsi mstatus, 8" ::: "memory");
    }
}

static bool s_flash_unlocked = false;

IRAM_FN static void flash_ensure_config_iram(void) {
    if (!s_flash_unlocked) {
        // On cold Direct-Boot reset, attach SPI1 flash pads and configure 4 MB geometry
        esp_rom_spiflash_attach(0UL, false);
        (void)esp_rom_spiflash_config_param(0UL, ZEN_FLASH_TOTAL_SIZE, 65536UL, 4096UL, 256UL, 0xFFFFUL);
        (void)esp_rom_spiflash_unlock();
        s_flash_unlocked = true;
    }
}

IRAM_FN static int32_t flash_erase_sector_iram(uint32_t sector_num) {
    uint32_t flags = flash_irq_disable();
    uint32_t cache_state = Cache_Suspend_ICache();
    flash_ensure_config_iram();
    int rc = esp_rom_spiflash_erase_sector(sector_num);
    Cache_Resume_ICache(cache_state);
    flash_irq_restore(flags);
    return (rc == 0) ? 0 : -13;
}

IRAM_FN static int32_t flash_write_chunk_iram(uint32_t addr, const uint32_t *ram_src, uint32_t len) {
    uint32_t flags = flash_irq_disable();
    uint32_t cache_state = Cache_Suspend_ICache();
    flash_ensure_config_iram();
    int rc = esp_rom_spiflash_write(addr, ram_src, (int32_t)len);
    Cache_Resume_ICache(cache_state);
    flash_irq_restore(flags);
    return (rc == 0) ? 0 : -14;
}

IRAM_FN static int32_t flash_read_chunk_iram(uint32_t addr, uint32_t *ram_dst, uint32_t len) {
    uint32_t flags = flash_irq_disable();
    uint32_t cache_state = Cache_Suspend_ICache();
    flash_ensure_config_iram();
    int rc = esp_rom_spiflash_read(addr, ram_dst, (int32_t)len);
    Cache_Resume_ICache(cache_state);
    flash_irq_restore(flags);
    return (rc == 0) ? 0 : -15;
}

// Public HAL API (matches host test RAM emulator signatures)
int32_t bsp_flash_erase_sector(uint32_t addr) {
    if ((addr & (ZEN_FLASH_SECTOR_SZ - 1UL)) != 0UL) return -1;
    if (addr < ZEN_FLASH_SAFE_MIN || addr >= ZEN_FLASH_TOTAL_SIZE) return -1;
    return flash_erase_sector_iram(addr / ZEN_FLASH_SECTOR_SZ);
}

int32_t bsp_flash_write(uint32_t addr, const uint8_t *src, uint32_t len) {
    if (!src || len == 0UL) return 0;
    if (addr < ZEN_FLASH_SAFE_MIN || (addr + len) > ZEN_FLASH_TOTAL_SIZE) return -1;
    if ((addr & 3UL) != 0UL) return -1; // Require 4-byte aligned flash offset

    // Stage through aligned RAM buffer so .rodata sources & non-4B-multiple tail lengths are safe
    uint32_t tmp[64]; // 256 bytes in HP SRAM stack
    uint8_t *tmp_b = (uint8_t *)tmp;
    uint32_t off = 0;
    while (off < len) {
        uint32_t chunk = len - off;
        if (chunk > 256UL) chunk = 256UL;
        uint32_t aligned = (chunk + 3UL) & ~3UL;
        for (uint32_t i = 0; i < chunk; i++) tmp_b[i] = src[off + i];
        for (uint32_t i = chunk; i < aligned; i++) tmp_b[i] = 0xFFU;
        int32_t rc = flash_write_chunk_iram(addr + off, tmp, aligned);
        if (rc != 0) return rc;
        off += chunk;
    }
    return 0;
}

int32_t bsp_flash_read(uint32_t addr, uint8_t *dst, uint32_t len) {
    if (!dst || len == 0UL) return 0;
    if ((addr + len) > ZEN_FLASH_TOTAL_SIZE) return -1;

    uint32_t tmp[64]; // 256 bytes in HP SRAM stack
    uint8_t *tmp_b = (uint8_t *)tmp;
    uint32_t off = 0;
    while (off < len) {
        uint32_t cur_addr = addr + off;
        uint32_t aligned_addr = cur_addr & ~3UL;
        uint32_t lead = cur_addr - aligned_addr;
        uint32_t chunk = len - off;
        if (chunk > (256UL - lead)) chunk = 256UL - lead;
        uint32_t read_len = (lead + chunk + 3UL) & ~3UL;
        int32_t rc = flash_read_chunk_iram(aligned_addr, tmp, read_len);
        if (rc != 0) return rc;
        for (uint32_t i = 0; i < chunk; i++) dst[off + i] = tmp_b[lead + i];
        off += chunk;
    }
    return 0;
}

// Static 4 KB HP SRAM sector buffer for atomic .iram1 OTA commit
static uint32_t s_ota_iram_buf[1024];

// Atomic .iram1 OTA Committer: copies verified Slot B (0x180000) -> Slot A (0x000000) & reboots!
// Never returns to Flash XIP once Cache_Suspend_ICache() is invoked.
IRAM_FN int32_t bsp_ota_commit_and_reboot(uint32_t image_size) {
    if (image_size < 64UL || image_size > ZEN_FLASH_SLOT_MAX) {
        return -1;
    }
    (void)flash_irq_disable();
    // Disable TIMG0 hardware WDT so a ~750 KB+ Slot B -> Slot A copy (~9-15 s) cannot be interrupted mid-flash!
    *(volatile uint32_t *)0x60008064UL = 0x50D83AA1UL;
    *(volatile uint32_t *)0x60008048UL = 0UL;
    (void)Cache_Suspend_ICache();
    flash_ensure_config_iram();

    uint32_t aligned_size = (image_size + ZEN_FLASH_SECTOR_SZ - 1UL) & ~(ZEN_FLASH_SECTOR_SZ - 1UL);
    for (uint32_t off = 0; off < aligned_size; off += ZEN_FLASH_SECTOR_SZ) {
        (void)esp_rom_spiflash_read(ZEN_FLASH_SLOT_B + off, s_ota_iram_buf, (int32_t)ZEN_FLASH_SECTOR_SZ);
        (void)esp_rom_spiflash_erase_sector(off / ZEN_FLASH_SECTOR_SZ);
        (void)esp_rom_spiflash_write(off, s_ota_iram_buf, (int32_t)ZEN_FLASH_SECTOR_SZ);
    }

    esp_rom_software_reset_system();
    while (1) { __asm__ volatile("wfi"); }
    return 0;
}
