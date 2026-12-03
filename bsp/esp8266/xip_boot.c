// ZenRTOS ESP8266 / ESP-01S SPI Flash Cache XIP Initializer (Phase 3)
// Runs completely from IRAM (.iram0.text) before main() so IROM (0x40210000)
// executes directly from SPI NOR Flash (offset 0x010000) via the 32 KB I-Cache.

#include <stdint.h>

typedef void (*rom_cache_disable_fn)(void);
typedef void (*rom_cache_enable_fn)(uint32_t odd_even, uint32_t mb_count, uint32_t no_idea);

#define ROM_CACHE_READ_DISABLE  ((rom_cache_disable_fn)0x400047F0UL)
#define ROM_CACHE_READ_ENABLE   ((rom_cache_enable_fn)0x40004678UL)

__attribute__((section(".iram0.text"), noinline, used))
void bsp_init_xip_cache(void) {
    ROM_CACHE_READ_DISABLE();
#ifdef ESP8266_IRAM_48K
    // Map SPI Flash 0x000000..0x0FFFFF (1 MB) -> CPU 0x40200000..0x402FFFFF (16 KB I-Cache, 48 KB IRAM)
    ROM_CACHE_READ_ENABLE(0UL, 0UL, 0UL);
#else
    // Map SPI Flash 0x000000..0x0FFFFF (1 MB) -> CPU 0x40200000..0x402FFFFF (32 KB I-Cache, 32 KB IRAM)
    ROM_CACHE_READ_ENABLE(0UL, 0UL, 1UL);
#endif
}
