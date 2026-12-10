/* lwIP port for Pi4000 (bare metal AArch64, big-endian, no OS) */
#ifndef PI4000_LWIP_CC_H
#define PI4000_LWIP_CC_H

#include <stdint.h>
#include <stddef.h>

#define BYTE_ORDER BIG_ENDIAN
#define LWIP_NO_INTTYPES_H 1
#define X8_F  "02x"
#define U16_F "u"
#define S16_F "d"
#define X16_F "x"
#define U32_F "u"
#define S32_F "d"
#define X32_F "x"
#define SZT_F "u"
#define LWIP_NO_CTYPE_H 1
#define LWIP_NO_LIMITS_H 0
#define LWIP_NO_UNISTD_H 1
#include <sys/types.h>

extern void kprintf(const char *fmt, ...);
#define LWIP_PLATFORM_DIAG(x) do { kprintf x; } while (0)
#define LWIP_PLATFORM_ASSERT(x) do { kprintf("[NET] lwIP assert: %s (%s:%d)\n", x, __FILE__, __LINE__); } while (0)

extern uint32_t bm_net_rand(void);
#define LWIP_RAND() (bm_net_rand())

#endif
