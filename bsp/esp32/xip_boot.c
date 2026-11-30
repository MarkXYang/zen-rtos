// ZenRTOS ESP-WROOM-32 PRO_CPU Flash Cache MMU XIP Initializer (Phase 7)
// Runs completely from IRAM (.iram0.text) before main() so IROM (0x400D0000) and
// DROM (0x3F400000) execute directly from 4 MB SPI NOR Flash with zero 2nd-stage loader.

#include <stdint.h>

typedef void (*rom_mmu_init_fn)(int cpu_no);
typedef int  (*rom_cache_mmu_set_fn)(int cpu_no, int pid, uint32_t vaddr, uint32_t paddr, int psize, int num);
typedef void (*rom_cache_ctrl_fn)(uint32_t cpu_no);

#define ROM_MMU_INIT              ((rom_mmu_init_fn)0x400095A4UL)
#define ROM_CACHE_MMU_SET         ((rom_cache_mmu_set_fn)0x400095E0UL)
#define ROM_CACHE_FLUSH           ((rom_cache_ctrl_fn)0x40009A14UL)
#define ROM_CACHE_READ_DISABLE    ((rom_cache_ctrl_fn)0x40009AB8UL)
#define ROM_CACHE_READ_ENABLE     ((rom_cache_ctrl_fn)0x40009A84UL)

#define DPORT_PRO_CACHE_CTRL_REG  (*(volatile uint32_t *)0x3FF00040UL)
#define DPORT_PRO_CACHE_CTRL1_REG (*(volatile uint32_t *)0x3FF00044UL)

__attribute__((section(".iram0.text"), noinline, used))
void bsp_init_xip_cache(void) {
    ROM_CACHE_READ_DISABLE(0);
    ROM_MMU_INIT(0);

    // Map SPI Flash 0x020000..0x0DFFFF (12 x 64 KB = 768 KB) -> IROM 0x400D0000..0x4018FFFF
    (void)ROM_CACHE_MMU_SET(0, 0, 0x400D0000UL, 0x020000UL, 64, 12);

    // Map SPI Flash 0x0E0000..0x11FFFF (4 x 64 KB = 256 KB) -> DROM 0x3F400000..0x3F43FFFF
    (void)ROM_CACHE_MMU_SET(0, 0, 0x3F400000UL, 0x0E0000UL, 64, 4);

    // Unmask IRAM0/IRAM1/IROM0/DROM0 cache bus paths in DPORT_PRO_CACHE_CTRL1
    DPORT_PRO_CACHE_CTRL1_REG &= ~((1UL << 0) | (1UL << 1) | (1UL << 2) | (1UL << 4));

    ROM_CACHE_FLUSH(0);
    ROM_CACHE_READ_ENABLE(0);
}
