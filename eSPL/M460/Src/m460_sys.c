/* SYS driver, see Inc/m460_sys.h and Docs/v0.1_SYS_CONTRACT.md. */
#define SPL_LIBRARY_BUILD 1
#include "m460_sys.h"
#include "m460_priv.h"

#define SYS_REGLCTL_KEY1 0x59U
#define SYS_REGLCTL_KEY2 0x16U
#define SYS_REGLCTL_KEY3 0x88U
#define SYS_MFP_FIELD_MASK 0x1FU

/* SYS_SetPinFunction indexes the pin function registers as one array: 4 per port. */
M460_STATIC_ASSERT((offsetof(SYS_T, GPJ_MFP3) - offsetof(SYS_T, GPA_MFP0)) ==
                       (((M460_PORT_COUNT * 4U) - 1U) * 4U),
                   sys_mfp_block);

/* Reset bits offered per register SYS_IPRSTn (Inc/m460_sys.h, SYS_RESET_*). */
static uint32_t SYS_ResetBitsOffered(uint32_t reg)
{
    static const uint32_t mask[4] = {0x00F244E0U, 0x38FFFFBEU, 0xACFF75D8U, 0x00033FC0U};
    return (reg < 4U) ? mask[reg] : 0U;
}

static uint32_t SYS_ResetIdValid(uint32_t id)
{
    uint32_t reg = id >> 8;
    uint32_t bit = id & 0xFFU;
    return ((id <= 0x3FFU) && (bit < 32U) && ((SYS_ResetBitsOffered(reg) & (1U << bit)) != 0U))
               ? 1U
               : 0U;
}

static volatile uint32_t *SYS_ResetRegister(uint32_t index)
{
    volatile uint32_t *reg;
    switch (index)
    {
    case 0U:
        reg = &SYS->IPRST0;
        break;
    case 1U:
        reg = &SYS->IPRST1;
        break;
    case 2U:
        reg = &SYS->IPRST2;
        break;
    default:
        reg = &SYS->IPRST3;
        break;
    }
    return reg;
}

static uint32_t SYS_PinValid(uint32_t port, uint32_t pin)
{
    return ((pin < 16U) && ((M460_PortPinMask(port) & (1U << pin)) != 0U)) ? 1U : 0U;
}

SPL_Status SYS_UnlockRegisters(void)
{
    if (M460_RegistersUnlocked() != 0U)
    {
        return SPL_OK; /* already open: a key write is not needed (CCL-2 rerun FL-22) */
    }
    /* Write-only key register: three direct writes, never read-modify-write. */
    SYS->REGLCTL = SYS_REGLCTL_KEY1;
    SYS->REGLCTL = SYS_REGLCTL_KEY2;
    SYS->REGLCTL = SYS_REGLCTL_KEY3;
    if (M460_RegistersUnlocked() == 0U)
    {
        return SPL_ERR_HW; /* sequence had no effect */
    }
    return SPL_OK;
}

SPL_Status SYS_LockRegisters(void)
{
    SYS->REGLCTL = 0U;
    if (M460_RegistersUnlocked() != 0U)
    {
        return SPL_ERR_HW; /* lock still open */
    }
    return SPL_OK;
}

SPL_Status SYS_IsRegistersLocked(uint8_t *locked)
{
    SPL_REQUIRE(locked != NULL, SPL_ERR_PARAM);
    *locked = (uint8_t)((M460_RegistersUnlocked() != 0U) ? 0U : 1U);
    return SPL_OK;
}

SPL_Status SYS_GetResetFlags(uint32_t *flags)
{
    SPL_REQUIRE(flags != NULL, SPL_ERR_PARAM);
    *flags = SYS->RSTSTS & SYS_RESET_FLAGS_ALL;
    return SPL_OK;
}

SPL_Status SYS_ClearResetFlags(uint32_t flags)
{
    if (flags == 0U)
    {
        return SPL_ERR_PARAM; /* nothing would happen */
    }
    if ((flags & ~SYS_RESET_FLAGS_ALL) != 0U)
    {
        return SPL_ERR_PARAM; /* reserved bit: never written */
    }
    SYS->RSTSTS = flags; /* write-1-to-clear: direct write of the mask */
    (void)SYS->RSTSTS;   /* read-back: the clear has reached the register (METHOD 1.7) */
    return SPL_OK;
}

SPL_Status SYS_ResetPeripheral(uint32_t id)
{
    volatile uint32_t *reg;
    uint32_t bit;

    if (SYS_ResetIdValid(id) == 0U)
    {
        return SPL_ERR_PARAM; /* would reset another peripheral */
    }
    SPL_REQUIRE(((id >> 8) != 0U) || (M460_RegistersUnlocked() != 0U), SPL_ERR_STATE);
    bit = 1U << (id & 0xFFU);
    reg = SYS_ResetRegister(id >> 8);
    *reg |= bit;
    if ((*reg & bit) == 0U)
    {
        return SPL_ERR_HW; /* no reset was made: write refused */
    }
    *reg &= ~bit;
    if ((*reg & bit) != 0U)
    {
        return SPL_ERR_HW; /* reset not released */
    }
    return SPL_OK;
}

SPL_Status SYS_SetPinFunction(uint32_t port, uint32_t pin, uint32_t function)
{
    volatile uint32_t *reg;
    uint32_t shift;
    uint32_t current;

    if (SYS_PinValid(port, pin) == 0U)
    {
        return SPL_ERR_PARAM; /* port and pin form the register address */
    }
    if (function > SYS_PIN_FUNCTION_MAX)
    {
        return SPL_ERR_PARAM; /* would spill into the next pin field */
    }
    reg = &(&SYS->GPA_MFP0)[(port * 4U) + (pin / 4U)];
    shift = (pin % 4U) * 8U;
    current = (*reg >> shift) & SYS_MFP_FIELD_MASK;
    if ((current != SYS_PIN_FUNCTION_GPIO) && (current != function) &&
        (function != SYS_PIN_FUNCTION_GPIO))
    {
        return SPL_ERR_STATE; /* pin owned by another function */
    }
    *reg = (*reg & ~(SYS_MFP_FIELD_MASK << shift)) | (function << shift);
    if (((*reg >> shift) & SYS_MFP_FIELD_MASK) != function)
    {
        return SPL_ERR_HW; /* field did not take the value */
    }
    return SPL_OK;
}

SPL_Status SYS_GetPinFunction(uint32_t port, uint32_t pin, uint32_t *function)
{
    if (SYS_PinValid(port, pin) == 0U)
    {
        return SPL_ERR_PARAM; /* port and pin form the register address */
    }
    SPL_REQUIRE(function != NULL, SPL_ERR_PARAM);
    *function =
        ((&SYS->GPA_MFP0)[(port * 4U) + (pin / 4U)] >> ((pin % 4U) * 8U)) & SYS_MFP_FIELD_MASK;
    return SPL_OK;
}
