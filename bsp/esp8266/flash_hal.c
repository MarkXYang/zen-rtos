// ZenRTOS ESP8266 / ESP-01S (Xtensa LX106 Call0) SPI NOR Flash HAL (Phase 2)
// Wraps ESP8266 Mask ROM SPI Flash routines (eagle.rom.addr.v6.ld) in IRAM
// (.iram0.text) with Xtensa interrupts masked (rsil 15) so ZenKV, ZenFS,
// and ZenOTA operate safely on 1 MB (8 Mbit) or larger ESP-01S SPI NOR flash.
//
// Universal 1 MB-Safe Physical Flash Map (works on all 1 MB & 4 MB ESP-01S):
//   0x000000 .. 0x07FFFF (512 KB) : Slot A Active Firmware (0xE9 + future XIP)
//   0x080000 .. 0x0BFFFF (256 KB) : Slot B OTA Staging   (logical 0x180000..0x1BFFFF)
//   0x0C0000 .. 0x0DFFFF (128 KB) : ZenFS (32 x 4 KB)    (logical 0x300000..0x31FFFF)
//   0x0E0000 .. 0x0FFFFF (128 KB) : ZenKV Bank 0 + 1     (logical 0x3E0000..0x3FFFFF)

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

// Official ESP8266 Mask ROM function addresses (eagle.rom.addr.v6.ld)
typedef int  (*rom_spiflash_unlock_fn)(void);
typedef int  (*rom_spiflash_param_cfg_fn)(uint32_t device_id, uint32_t chip_size,
                                          uint32_t block_size, uint32_t sector_size,
                                          uint32_t page_size, uint32_t status_mask);
typedef int  (*rom_spiflash_erase_sector_fn)(uint32_t sector_num);
typedef int  (*rom_spiflash_write_fn)(uint32_t dest_addr, const uint32_t *src, int32_t len);
typedef int  (*rom_spiflash_read_fn)(uint32_t src_addr, uint32_t *dest, int32_t len);
typedef void (*rom_cache_disable_fn)(void);
typedef void (*rom_cache_enable_fn)(uint32_t odd_even, uint32_t mb_count, uint32_t no_idea);

#define ROM_SPIFLASH_UNLOCK        ((rom_spiflash_unlock_fn)0x40004878UL)
#define ROM_SPIFLASH_PARAM_CFG     ((rom_spiflash_param_cfg_fn)0x40004C2CUL)
#define ROM_SPIFLASH_ERASE_SECTOR  ((rom_spiflash_erase_sector_fn)0x40004A00UL)
#define ROM_SPIFLASH_WRITE         ((rom_spiflash_write_fn)0x40004A4CUL)
#define ROM_SPIFLASH_READ          ((rom_spiflash_read_fn)0x40004B1CUL)
#define ROM_CACHE_READ_DISABLE     ((rom_cache_disable_fn)0x400047F0UL)
#define ROM_CACHE_READ_ENABLE      ((rom_cache_enable_fn)0x40004678UL)

#define DPORT_SPI_CACHE_CTRL_REG   (*(volatile uint32_t *)0x3FF0000CUL)
#define DPORT_SPI_CACHE_ENABLE_BIT (1UL << 8)

// GPIO & WDT registers for clean boot-strap-safe reboot after OTA commit
#define GPIO_OUT_W1TS_REG          (*(volatile uint32_t *)0x60000304UL)
#define GPIO_ENABLE_W1TC_REG       (*(volatile uint32_t *)0x60000314UL)
#define WDT_CTL_REG                (*(volatile uint32_t *)0x60000900UL)
#define WDT_OP_REG                 (*(volatile uint32_t *)0x60000904UL)
#define WDT_OP_ND_REG              (*(volatile uint32_t *)0x60000908UL)
#define WDT_RST_REG                (*(volatile uint32_t *)0x60000914UL)

// Physical 1 MB Flash Partition Layout
#define ZEN_ESP8266_SLOT_A         0x000000UL
#define ZEN_ESP8266_PHYS_SLOT_B    0x080000UL
#define ZEN_ESP8266_SLOT_B_MAX     0x040000UL // 256 KB
#define ZEN_ESP8266_PHYS_FS        0x0C0000UL
#define ZEN_ESP8266_FS_SIZE        0x020000UL // 128 KB (32 x 4 KB)
#define ZEN_ESP8266_PHYS_KV        0x0E0000UL
#define ZEN_ESP8266_KV_SIZE        0x020000UL // 128 KB (Bank 0 + Bank 1)
#define ZEN_ESP8266_FLASH_SIZE     0x100000UL // 1 MB (8 Mbit) universal ESP-01S size
#define ZEN_FLASH_SECTOR_SZ        4096UL

// Logical addresses used by shared storage/zen_kv.zc, zen_fs.zc, ota/zen_ota.zc
#define ZEN_LOGICAL_SLOT_B         0x180000UL
#define ZEN_LOGICAL_FS             0x300000UL
#define ZEN_LOGICAL_KV             0x3E0000UL

#define IRAM_FN __attribute__((section(".iram0.text"), noinline))

static inline uint32_t flash_irq_disable(void) {
    uint32_t ps;
    __asm__ volatile ("rsil %0, 15" : "=r"(ps) :: "memory");
    return ps;
}

static inline void flash_irq_restore(uint32_t ps) {
    __asm__ volatile ("wsr %0, ps\n\trsync" :: "r"(ps) : "memory");
}

// Translate logical ZenStorage/ZenOTA partition address to 1 MB-safe physical flash address
static bool flash_map_logical_to_phys(uint32_t logical, uint32_t len, bool write_op, uint32_t *out_phys) {
    if (logical >= ZEN_LOGICAL_KV && (logical + len) <= (ZEN_LOGICAL_KV + ZEN_ESP8266_KV_SIZE)) {
        *out_phys = ZEN_ESP8266_PHYS_KV + (logical - ZEN_LOGICAL_KV);
        return true;
    }
    if (logical >= ZEN_LOGICAL_FS && (logical + len) <= (ZEN_LOGICAL_FS + ZEN_ESP8266_FS_SIZE)) {
        *out_phys = ZEN_ESP8266_PHYS_FS + (logical - ZEN_LOGICAL_FS);
        return true;
    }
    if (logical >= ZEN_LOGICAL_SLOT_B && (logical + len) <= (ZEN_LOGICAL_SLOT_B + ZEN_ESP8266_SLOT_B_MAX)) {
        *out_phys = ZEN_ESP8266_PHYS_SLOT_B + (logical - ZEN_LOGICAL_SLOT_B);
        return true;
    }
    // Allow read-only access to Slot A (0x000000..0x07FFFF) if ever needed, never write/erase!
    if (!write_op && (logical + len) <= ZEN_ESP8266_PHYS_SLOT_B) {
        *out_phys = logical;
        return true;
    }
    return false;
}

static bool s_flash_ready = false;

IRAM_FN static void flash_ensure_config_iram(void) {
    if (!s_flash_ready) {
        (void)ROM_SPIFLASH_PARAM_CFG(0UL, ZEN_ESP8266_FLASH_SIZE, 65536UL, 4096UL, 256UL, 0xFFFFUL);
        (void)ROM_SPIFLASH_UNLOCK();
        s_flash_ready = true;
    }
}

#ifdef ESP8266_IRAM_48K
#define ESP8266_CACHE_SIZE_FLAG 0UL
#else
#define ESP8266_CACHE_SIZE_FLAG 1UL
#endif

// Weak freestanding memset/memcpy (overridden by wifi_libc.c in esp8266-wifi builds)
__attribute__((weak)) void *memset(void *dst, int val, size_t len) {
    uint8_t *p = (uint8_t *)dst;
    for (size_t i = 0; i < len; i++) p[i] = (uint8_t)val;
    return dst;
}

__attribute__((weak)) void *memcpy(void *dst, const void *src, size_t len) {
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    for (size_t i = 0; i < len; i++) d[i] = s[i];
    return dst;
}

// Weak WDEV NMI lock hooks (overridden by wifi_osi.c in esp8266-wifi builds)
IRAM_FN __attribute__((weak)) void vPortETSIntrLock(void) {}
IRAM_FN __attribute__((weak)) void vPortETSIntrUnlock(void) {}

#define DPORT_NMI_INT_ENA_REG      (*(volatile uint32_t *)0x3FF00000UL)

IRAM_FN static uint32_t flash_nmi_mask_begin(void) {
    uint32_t prev = DPORT_NMI_INT_ENA_REG;
    DPORT_NMI_INT_ENA_REG = 0UL;
    (void)DPORT_NMI_INT_ENA_REG;
    __asm__ volatile ("memw\n\trsync" ::: "memory");
    return prev;
}

IRAM_FN static void flash_nmi_mask_end(uint32_t prev) {
    DPORT_NMI_INT_ENA_REG = prev;
    __asm__ volatile ("memw\n\trsync" ::: "memory");
}

IRAM_FN static int32_t flash_erase_sector_iram(uint32_t sector_num) {
    vPortETSIntrLock();
    uint32_t nmi_prev = flash_nmi_mask_begin();
    uint32_t ps = flash_irq_disable();
    bool cache_was_on = (DPORT_SPI_CACHE_CTRL_REG & DPORT_SPI_CACHE_ENABLE_BIT) != 0;
    if (cache_was_on) ROM_CACHE_READ_DISABLE();
    flash_ensure_config_iram();
    int rc = ROM_SPIFLASH_ERASE_SECTOR(sector_num);
    if (cache_was_on) ROM_CACHE_READ_ENABLE(0UL, 0UL, ESP8266_CACHE_SIZE_FLAG);
    flash_irq_restore(ps);
    flash_nmi_mask_end(nmi_prev);
    vPortETSIntrUnlock();
    return (rc == 0) ? 0 : -13;
}

IRAM_FN static int32_t flash_write_chunk_iram(uint32_t addr, const uint32_t *ram_src, uint32_t len) {
    vPortETSIntrLock();
    uint32_t nmi_prev = flash_nmi_mask_begin();
    uint32_t ps = flash_irq_disable();
    bool cache_was_on = (DPORT_SPI_CACHE_CTRL_REG & DPORT_SPI_CACHE_ENABLE_BIT) != 0;
    if (cache_was_on) ROM_CACHE_READ_DISABLE();
    flash_ensure_config_iram();
    int rc = ROM_SPIFLASH_WRITE(addr, ram_src, (int32_t)len);
    if (cache_was_on) ROM_CACHE_READ_ENABLE(0UL, 0UL, ESP8266_CACHE_SIZE_FLAG);
    flash_irq_restore(ps);
    flash_nmi_mask_end(nmi_prev);
    vPortETSIntrUnlock();
    return (rc == 0) ? 0 : -14;
}

IRAM_FN static int32_t flash_read_chunk_iram(uint32_t addr, uint32_t *ram_dst, uint32_t len) {
    vPortETSIntrLock();
    uint32_t nmi_prev = flash_nmi_mask_begin();
    uint32_t ps = flash_irq_disable();
    bool cache_was_on = (DPORT_SPI_CACHE_CTRL_REG & DPORT_SPI_CACHE_ENABLE_BIT) != 0;
    if (cache_was_on) ROM_CACHE_READ_DISABLE();
    flash_ensure_config_iram();
    int rc = ROM_SPIFLASH_READ(addr, ram_dst, (int32_t)len);
    if (cache_was_on) ROM_CACHE_READ_ENABLE(0UL, 0UL, ESP8266_CACHE_SIZE_FLAG);
    flash_irq_restore(ps);
    flash_nmi_mask_end(nmi_prev);
    vPortETSIntrUnlock();
    return (rc == 0) ? 0 : -15;
}

// Public HAL API (shared with storage/zen_kv.zc, storage/zen_fs.zc, ota/zen_ota.zc)
int32_t bsp_flash_erase_sector(uint32_t addr) {
    if ((addr & (ZEN_FLASH_SECTOR_SZ - 1UL)) != 0UL) return -1;
    uint32_t phys = 0;
    if (!flash_map_logical_to_phys(addr, ZEN_FLASH_SECTOR_SZ, true, &phys)) return -1;
    return flash_erase_sector_iram(phys / ZEN_FLASH_SECTOR_SZ);
}

int32_t bsp_flash_write(uint32_t addr, const uint8_t *src, uint32_t len) {
    if (!src || len == 0UL) return 0;
    if ((addr & 3UL) != 0UL) return -1;
    uint32_t phys = 0;
    if (!flash_map_logical_to_phys(addr, len, true, &phys)) return -1;

    uint32_t tmp[64]; // 256-byte aligned DRAM staging buffer
    uint8_t *tmp_b = (uint8_t *)tmp;
    uint32_t off = 0;
    while (off < len) {
        uint32_t chunk = len - off;
        if (chunk > 256UL) chunk = 256UL;
        uint32_t aligned = (chunk + 3UL) & ~3UL;
        for (uint32_t i = 0; i < chunk; i++) tmp_b[i] = src[off + i];
        for (uint32_t i = chunk; i < aligned; i++) tmp_b[i] = 0xFFU;
        int32_t rc = flash_write_chunk_iram(phys + off, tmp, aligned);
        if (rc != 0) return rc;
        off += chunk;
    }
    return 0;
}

int32_t bsp_flash_read(uint32_t addr, uint8_t *dst, uint32_t len) {
    if (!dst || len == 0UL) return 0;
    uint32_t phys = 0;
    if (!flash_map_logical_to_phys(addr, len, false, &phys)) return -1;

    uint32_t tmp[64];
    uint8_t *tmp_b = (uint8_t *)tmp;
    uint32_t off = 0;
    while (off < len) {
        uint32_t cur_addr = phys + off;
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

// Static 256 B DRAM buffer for atomic IRAM OTA commit (fits 80 KB ESP8266 Wi-Fi DRAM)
static uint32_t s_ota_sector_buf[64];

// Atomic IRAM OTA Committer: copies verified Slot B (0x080000) -> ESP8266 Slot A (0x000000) & reboots!
IRAM_FN int32_t bsp_ota_commit_and_reboot(uint32_t image_size) {
    if (image_size < 64UL || image_size > ZEN_ESP8266_SLOT_B_MAX) {
        return -1;
    }
    vPortETSIntrLock();
    (void)flash_nmi_mask_begin();
    (void)flash_irq_disable();
    WDT_CTL_REG = 0UL;
    if ((DPORT_SPI_CACHE_CTRL_REG & DPORT_SPI_CACHE_ENABLE_BIT) != 0) {
        ROM_CACHE_READ_DISABLE();
    }
    flash_ensure_config_iram();

    uint32_t aligned_size = (image_size + ZEN_FLASH_SECTOR_SZ - 1UL) & ~(ZEN_FLASH_SECTOR_SZ - 1UL);
    for (uint32_t off = 0; off < aligned_size; off += ZEN_FLASH_SECTOR_SZ) {
        uint32_t dst = ZEN_ESP8266_SLOT_A + off;
        (void)ROM_SPIFLASH_ERASE_SECTOR(dst / ZEN_FLASH_SECTOR_SZ);
        for (uint32_t sub = 0; sub < ZEN_FLASH_SECTOR_SZ; sub += sizeof(s_ota_sector_buf)) {
            (void)ROM_SPIFLASH_READ(ZEN_ESP8266_PHYS_SLOT_B + off + sub,
                                    s_ota_sector_buf, (int32_t)sizeof(s_ota_sector_buf));
            (void)ROM_SPIFLASH_WRITE(dst + sub,
                                     s_ota_sector_buf, (int32_t)sizeof(s_ota_sector_buf));
        }
    }

    // Restore 80 MHz CPU divider & release GPIO2 HIGH before WDT reset into SPI Flash boot mode
    (*(volatile uint32_t *)0x3FF00014UL) &= ~1UL;
    GPIO_OUT_W1TS_REG = (1UL << 2);
    GPIO_ENABLE_W1TC_REG = (1UL << 2);

    // Trigger clean hardware WDT reset into newly committed Slot A image
    WDT_CTL_REG = 0UL;
    WDT_OP_REG = 1UL;
    WDT_OP_ND_REG = 1UL;
    WDT_RST_REG = 0x73UL;
    WDT_CTL_REG = 1UL;
    while (1) { __asm__ volatile ("waiti 0"); }
    return 0;
}
