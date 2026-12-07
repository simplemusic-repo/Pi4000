#include <stdint.h>
#define MMU_ACCESS 0
#define MMU_ISHARE 0
#define MMU_ALLOW_EL0 0
#define MMU_ATTR_UNCACHED 0
static inline uintptr_t mmu_virt2phys(uintptr_t v) { return v; }
static inline void mmu_map(uintptr_t p, uintptr_t v, uint32_t s, int f, int x) { (void)p; (void)v; (void)s; (void)f; (void)x; }
