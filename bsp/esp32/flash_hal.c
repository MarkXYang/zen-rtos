// ZenRTOS ESP-WROOM-32 (ESP32 Xtensa LX6) XIP-Safe SPI NOR Flash HAL (Phase 6)
// Wraps ESP32 Mask ROM SPI Flash routines in IRAM (.iram0.text) with Xtensa Level 1..3
// interrupts masked and optional PRO_CPU Flash Cache suspend/resume so ZenKV, ZenFS,
// and ZenOTA operate safely in both IRAM-only and Flash-Cache XIP builds.

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

// Official ESP32 Mask ROM function addresses (esp32.rom.ld / esp32.rom.spiflash_legacy.ld)
typedef void (*rom_spiflash_attach_fn)(uint32_t ishspi, bool legacy);
typedef int  (*rom_spiflash_config_param_fn)(uint32_t device_id, uint32_t chip_size,
                                             uint32_t block_size, uint32_t sector_size,
                                             uint32_t page_size, uint32_t status_mask);
typedef int  (*rom_spiflash_erase_sector_fn)(uint32_t sector_num);
typedef int  (*rom_spiflash_write_fn)(uint32_t dest_addr, const uint32_t *src, int32_t len);
typedef int  (*rom_spiflash_read_fn)(uint32_t src_addr, uint32_t *dest, int32_t len);
typedef void (*rom_cache_ctrl_fn)(uint32_t cpu_no);
typedef void (*rom_sw_reset_fn)(void);

#define ROM_SPIFLASH_ATTACH        ((rom_spiflash_attach_fn)0x40062A6CUL)
#define ROM_SPIFLASH_CONFIG_PARAM  ((rom_spiflash_config_param_fn)0x40063238UL)
#define ROM_SPIFLASH_ERASE_SECTOR  ((rom_spiflash_erase_sector_fn)0x40062CCCUL)
#define ROM_SPIFLASH_WRITE         ((rom_spiflash_write_fn)0x40062D50UL)
#define ROM_SPIFLASH_READ          ((rom_spiflash_read_fn)0x40062ED8UL)
#define ROM_CACHE_READ_DISABLE     ((rom_cache_ctrl_fn)0x40009AB8UL)
#define ROM_CACHE_READ_ENABLE      ((rom_cache_ctrl_fn)0x40009A84UL)
#define ROM_SOFTWARE_RESET         ((rom_sw_reset_fn)0x4000824CUL)

#define DPORT_PRO_CACHE_CTRL_REG   (*(volatile uint32_t *)0x3FF00040UL)
#define DPORT_PRO_CACHE_ENABLE_BIT (1UL << 3)

// Safety bounds: protect ESP32 Slot A bootloader/firmware region (0x000000..0x17FFFF)
// ESP32 1st-stage ROM boots 0xE9 images from Flash offset 0x001000.
#define ZEN_ESP32_SLOT_A     0x001000UL
#define ZEN_FLASH_SAFE_MIN   0x180000UL
#define ZEN_FLASH_SLOT_B     0x180000UL
#define ZEN_FLASH_SLOT_MAX   0x17F000UL // Max Slot A image size (0x001000..0x17FFFF)
#define ZEN_FLASH_TOTAL_SIZE 0x400000UL // 4 MB SPI NOR on ESP-WROOM-32
#define ZEN_FLASH_SECTOR_SZ  4096UL

#define IRAM_FN __attribute__((section(".iram0.text"), noinline))

static inline uint32_t flash_irq_disable(void) {
    uint32_t ps;
    __asm__ volatile ("rsil %0, 3" : "=r"(ps) :: "memory");
    return ps;
}

static inline void flash_irq_restore(uint32_t ps) {
    __asm__ volatile ("wsr %0, ps\n\trsync" :: "r"(ps) : "memory");
}

static bool s_flash_ready = false;

IRAM_FN static void flash_ensure_config_iram(void) {
    if (!s_flash_ready) {
        ROM_SPIFLASH_ATTACH(0UL, false);
        (void)ROM_SPIFLASH_CONFIG_PARAM(0UL, ZEN_FLASH_TOTAL_SIZE, 65536UL, 4096UL, 256UL, 0xFFFFUL);
        s_flash_ready = true;
    }
}

IRAM_FN static int32_t flash_erase_sector_iram(uint32_t sector_num) {
    uint32_t ps = flash_irq_disable();
    bool cache_was_on = (DPORT_PRO_CACHE_CTRL_REG & DPORT_PRO_CACHE_ENABLE_BIT) != 0;
    if (cache_was_on) ROM_CACHE_READ_DISABLE(0UL);
    flash_ensure_config_iram();
    int rc = ROM_SPIFLASH_ERASE_SECTOR(sector_num);
    if (cache_was_on) ROM_CACHE_READ_ENABLE(0UL);
    flash_irq_restore(ps);
    return (rc == 0) ? 0 : -13;
}

IRAM_FN static int32_t flash_write_chunk_iram(uint32_t addr, const uint32_t *ram_src, uint32_t len) {
    uint32_t ps = flash_irq_disable();
    bool cache_was_on = (DPORT_PRO_CACHE_CTRL_REG & DPORT_PRO_CACHE_ENABLE_BIT) != 0;
    if (cache_was_on) ROM_CACHE_READ_DISABLE(0UL);
    flash_ensure_config_iram();
    int rc = ROM_SPIFLASH_WRITE(addr, ram_src, (int32_t)len);
    if (cache_was_on) ROM_CACHE_READ_ENABLE(0UL);
    flash_irq_restore(ps);
    return (rc == 0) ? 0 : -14;
}

IRAM_FN static int32_t flash_read_chunk_iram(uint32_t addr, uint32_t *ram_dst, uint32_t len) {
    uint32_t ps = flash_irq_disable();
    bool cache_was_on = (DPORT_PRO_CACHE_CTRL_REG & DPORT_PRO_CACHE_ENABLE_BIT) != 0;
    if (cache_was_on) ROM_CACHE_READ_DISABLE(0UL);
    flash_ensure_config_iram();
    int rc = ROM_SPIFLASH_READ(addr, ram_dst, (int32_t)len);
    if (cache_was_on) ROM_CACHE_READ_ENABLE(0UL);
    flash_irq_restore(ps);
    return (rc == 0) ? 0 : -15;
}

// Public HAL API (shared with storage/zen_kv.zc, storage/zen_fs.zc, ota/zen_ota.zc)
int32_t bsp_flash_erase_sector(uint32_t addr) {
    if ((addr & (ZEN_FLASH_SECTOR_SZ - 1UL)) != 0UL) return -1;
    if (addr < ZEN_FLASH_SAFE_MIN || addr >= ZEN_FLASH_TOTAL_SIZE) return -1;
    return flash_erase_sector_iram(addr / ZEN_FLASH_SECTOR_SZ);
}

int32_t bsp_flash_write(uint32_t addr, const uint8_t *src, uint32_t len) {
    if (!src || len == 0UL) return 0;
    if (addr < ZEN_FLASH_SAFE_MIN || (addr + len) > ZEN_FLASH_TOTAL_SIZE) return -1;
    if ((addr & 3UL) != 0UL) return -1;

    uint32_t tmp[64]; // 256-byte aligned DRAM stack staging buffer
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

    uint32_t tmp[64];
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

// Static 4 KB DRAM sector buffer for atomic IRAM OTA commit
static uint32_t s_ota_sector_buf[1024];

// Atomic IRAM OTA Committer: copies verified Slot B (0x180000) -> ESP32 Slot A (0x001000) & reboots!
IRAM_FN int32_t bsp_ota_commit_and_reboot(uint32_t image_size) {
    if (image_size < 64UL || image_size > ZEN_FLASH_SLOT_MAX) {
        return -1;
    }
    (void)flash_irq_disable();
    if ((DPORT_PRO_CACHE_CTRL_REG & DPORT_PRO_CACHE_ENABLE_BIT) != 0) {
        ROM_CACHE_READ_DISABLE(0UL);
    }
    flash_ensure_config_iram();

    uint32_t aligned_size = (image_size + ZEN_FLASH_SECTOR_SZ - 1UL) & ~(ZEN_FLASH_SECTOR_SZ - 1UL);
    for (uint32_t off = 0; off < aligned_size; off += ZEN_FLASH_SECTOR_SZ) {
        uint32_t dst = ZEN_ESP32_SLOT_A + off;
        (void)ROM_SPIFLASH_READ(ZEN_FLASH_SLOT_B + off, s_ota_sector_buf, (int32_t)ZEN_FLASH_SECTOR_SZ);
        (void)ROM_SPIFLASH_ERASE_SECTOR(dst / ZEN_FLASH_SECTOR_SZ);
        (void)ROM_SPIFLASH_WRITE(dst, s_ota_sector_buf, (int32_t)ZEN_FLASH_SECTOR_SZ);
    }

    // Restore SOC_CLK_SEL = 0 (40 MHz XTAL) before SW reset so ROM & next image boot at 115200 baud
    *(volatile uint32_t *)0x3FF48070UL &= ~(3UL << 27);
    ROM_SOFTWARE_RESET();
    while (1) { __asm__ volatile ("waiti 0"); }
    return 0;
}
