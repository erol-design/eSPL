#ifndef LWIP_ARCH_CC_H
#define LWIP_ARCH_CC_H
/* Cortex-M4 / M7, little endian (lwIP default byte order), no platform diagnostics.
 *
 * RATIONALE (LWIP-009, eSPL issue #225): lwIP asserts stay compiled in. An LWIP_ASSERT is a broken invariant inside the
 * stack (memory pool, pbuf chain, netif list): continuing would turn it into silent memory corruption, so it goes to
 * lan_lwip_assert(), which records the site and must not return (LAN/common/lan_netif.c, weak default: stop; the
 * application may override it, e.g. log + reset). An LWIP_ERROR is a refused call or input that lwIP handles (it returns
 * an error); it goes to lan_lwip_error(), which counts it and records the last site, then lwIP continues. */
#define LWIP_PLATFORM_DIAG(x) do { } while (0)

/* Packed structs. lwIP's arch.h covers GCC and clang (ARM Compiler 6 defines both). ARM Compiler 5 (__CC_ARM) defines
 * neither: without this block the protocol headers are not packed and lwip_init() stops on its "Struct packing not
 * implemented correctly" assert (seen on F407_JZ_HwTest built with Keil ARMCC 5.05, 2026-12-01). ARMCC packs a struct
 * with the __packed qualifier in front of it. */
#if defined(__CC_ARM)
#define PACK_STRUCT_BEGIN __packed
#define PACK_STRUCT_STRUCT
#define PACK_STRUCT_END
#define PACK_STRUCT_FIELD(x) x
#endif

/* Byte order: lwIP calls lwip_htons / lwip_htonl as functions (def.c) unless the port maps them; the compiler built-ins
 * become one REV16 / REV instruction (Cortex-M3 / M4 / M7). Performance, F407_JZ_HwTest 2026-12-01. ARM Compiler 5 has the
 * __rev intrinsic only. */
#if defined(__GNUC__) || defined(__clang__)
#define lwip_htons(x) ((u16_t)__builtin_bswap16((u16_t)(x)))
#define lwip_htonl(x) ((u32_t)__builtin_bswap32((u32_t)(x)))
#elif defined(__CC_ARM)
#define lwip_htons(x) ((u16_t)(__rev((unsigned int)(u16_t)(x)) >> 16))
#define lwip_htonl(x) ((u32_t)__rev((unsigned int)(x)))
#endif

/* LWIP-012 (eSPL issue #228): random numbers from the hardware RNG (LAN/common/lan_rand.c) */
#include <stdint.h>
uint32_t lan_rand(void);
#define LWIP_RAND() ((u32_t)lan_rand())

void lan_lwip_assert(const char *msg, const char *file, int line);
void lan_lwip_error(const char *msg, const char *file, int line);

#define LWIP_PLATFORM_ASSERT(x) lan_lwip_assert((x), __FILE__, __LINE__)
#define LWIP_ERROR(message, expression, handler)                                                                        \
    do                                                                                                                  \
    {                                                                                                                   \
        if (!(expression))                                                                                              \
        {                                                                                                               \
            lan_lwip_error((message), __FILE__, __LINE__);                                                              \
            handler;                                                                                                    \
        }                                                                                                               \
    } while (0)
#endif /* LWIP_ARCH_CC_H */
