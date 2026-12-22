#ifndef M460_PRIV_H
#define M460_PRIV_H
#include <stdint.h>
#include "m460_device.h"
#include "m460_status.h"

/* Private helpers shared by the M460 drivers. Not part of the public interface. */

/* Compile-time check at file scope (C99: no _Static_assert); name makes the typedef unique. */
#define M460_STATIC_ASSERT(cond, name) typedef char m460_assert_##name[(cond) ? 1 : -1]

/* One word of memory-mapped flash; the host tests replace it (Tests/shim/core_cm4.h). */
#ifndef M460_FLASH_WORD
#define M460_FLASH_WORD(address) (*(const volatile uint32_t *)(uintptr_t)(address))
#endif

/* Number of GPIO ports (A..J) and the pins that exist on each one (TRM Rev 1.03 6.8.6: reset
 * value of Px_DOUT has a 1 for every implemented pin). */
#define M460_PORT_COUNT 10U

static inline uint32_t M460_PortPinMask(uint32_t port)
{
    static const uint16_t mask[M460_PORT_COUNT] = {0xFFFFU, 0xFFFFU, 0x7FFFU, 0x7FFFU, 0xFFFFU,
                                                   0x0FFFU, 0xFFFFU, 0xFFFFU, 0xFFC0U, 0x3FFFU};
    return (port < M460_PORT_COUNT) ? (uint32_t)mask[port] : 0U;
}

/* 1 when the register lock is open (SYS_REGLCTL bit 0 reads 1). Pure: read only. */
static inline uint32_t M460_RegistersUnlocked(void)
{
    return (uint32_t)(SYS->REGLCTL & SYS_REGLCTL_REGLCTL_Msk);
}

/* Validation through a helper that answers SPL_Status (instance, clock). Before, the drivers wrote
 * SPL_REQUIRE(X_Check(x) == SPL_OK, X_Check(x)): on the FULL failure path the helper ran twice and
 * a clock switched on in between turned the second answer into SPL_OK (external review M460-021).
 * Here it runs once at FULL and never at FAST, as SPL_REQUIRE; the helper must be pure. */
#if defined(SPL_CHECK_PURITY_ANALYSIS)
#define M460_REQUIRE_OK(call) SPL_REQUIRE((call) == SPL_OK, SPL_ERR_PARAM)
#elif SPL_CHECK_LEVEL == SPL_CHECK_FULL
#define M460_REQUIRE_OK(call)                                                                      \
    do                                                                                             \
    {                                                                                              \
        SPL_Status m460Check_ = (call);                                                            \
        if (m460Check_ != SPL_OK)                                                                  \
        {                                                                                          \
            return m460Check_;                                                                     \
        }                                                                                          \
    } while (0)
#else
#define M460_REQUIRE_OK(call) ((void)sizeof(call))
#endif

#endif /* M460_PRIV_H */
