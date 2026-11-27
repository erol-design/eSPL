/* EXTI driver, v0.5B slice 1 (Docs/v0.5_EXTI_RTC_CONTRACT.md). No static state, no waits. Classes
 * (METHOD 1.12): the argument checks, the unsupported-line check and the "line is on / not enabled"
 * state checks are SPL_REQUIRE (V, FULL only); the same-configuration shortcut of EXTI_LineConfig
 * is a plain return at every level (structural: it avoids rewriting an edge setting, which would
 * clear PR). Registers are reached by byte offset: RTSRn / FTSRn / SWIERn 0x20 apart per bank
 * (offsets 0, 4, 8), IMRn / EMRn / PRn 0x10 apart (0x80 / 0x84 / 0x88). */
#define SPL_LIBRARY_BUILD 1
#include "stm32h7_exti.h"

#define EXTI_MAX_LINE 88U

/* Supported lines per bank (bit = line - 32 * bank). Configurable: edge detector, SWIER, PR.
 * Direct: mask only. Anything in neither set (45, 46, 77..84, 88) is unsupported. */
static const uint32_t exti_cfg[3] = {0x003FFFFFU, 0x000A0000U, 0x00600000U};
static const uint32_t exti_dir[3] = {0xFFC00000U, 0xFFF59FFFU, 0x00801FFFU};
/* CCL-2 YAP-03: the bank tables must cover EXTI_MAX_LINE. */
_Static_assert(((EXTI_MAX_LINE + 31U) / 32U) == (sizeof(exti_cfg) / sizeof(exti_cfg[0])),
               "exti_cfg must have one entry per 32 lines up to EXTI_MAX_LINE");
_Static_assert(sizeof(exti_dir) == sizeof(exti_cfg), "exti_dir and exti_cfg bank counts differ");

/* Pure helpers (Tools/pure_checks.txt): constant table lookups and plain register reads. */

static uint32_t Exti_Bank(uint32_t line)
{
    return line >> 5U;
}

static uint32_t Exti_Bit(uint32_t line)
{
    return 1U << (line & 31U);
}

static uint32_t Exti_IsCfg(uint32_t line)
{
    return ((exti_cfg[Exti_Bank(line) % 3U] & Exti_Bit(line)) != 0U) ? 1U : 0U;
}

static uint32_t Exti_IsDir(uint32_t line)
{
    return ((exti_dir[Exti_Bank(line) % 3U] & Exti_Bit(line)) != 0U) ? 1U : 0U;
}

static uint32_t Exti_Supported(uint32_t line)
{
    return ((Exti_IsCfg(line) != 0U) || (Exti_IsDir(line) != 0U)) ? 1U : 0U;
}

/* Register of bank b at a byte offset from EXTI_BASE. */
static volatile uint32_t *Exti_Reg(uint32_t offset)
{
    return (volatile uint32_t *)((uintptr_t)EXTI_BASE + offset);
}

static volatile uint32_t *Exti_Rtsr(uint32_t b)
{
    return Exti_Reg(0x20U * b);
}

static volatile uint32_t *Exti_Ftsr(uint32_t b)
{
    return Exti_Reg((0x20U * b) + 4U);
}

static volatile uint32_t *Exti_Swier(uint32_t b)
{
    return Exti_Reg((0x20U * b) + 8U);
}

static volatile uint32_t *Exti_Imr(uint32_t b)
{
    return Exti_Reg(0x80U + (0x10U * b));
}

static volatile uint32_t *Exti_Emr(uint32_t b)
{
    return Exti_Reg(0x84U + (0x10U * b));
}

static volatile uint32_t *Exti_Pr(uint32_t b)
{
    return Exti_Reg(0x88U + (0x10U * b));
}

/* The line is on: its IMR or EMR bit is set. */
static uint32_t Exti_LineOn(uint32_t line)
{
    uint32_t b = Exti_Bank(line);

    return (((*Exti_Imr(b) | *Exti_Emr(b)) & Exti_Bit(line)) != 0U) ? 1U : 0U;
}

/* The line holds exactly the asked edges and masks. */
static uint32_t Exti_Same(uint32_t line, uint32_t trigger, uint32_t mode)
{
    uint32_t b = Exti_Bank(line);
    uint32_t bit = Exti_Bit(line);
    uint32_t rise = ((trigger & 1U) != 0U) ? bit : 0U;
    uint32_t fall = ((trigger & 2U) != 0U) ? bit : 0U;
    uint32_t im = ((mode & EXTI_MODE_INTERRUPT) != 0U) ? bit : 0U;
    uint32_t em = ((mode & EXTI_MODE_EVENT) != 0U) ? bit : 0U;

    return (((*Exti_Rtsr(b) & bit) == rise) && ((*Exti_Ftsr(b) & bit) == fall) &&
            ((*Exti_Imr(b) & bit) == im) && ((*Exti_Emr(b) & bit) == em))
               ? 1U
               : 0U;
}

SPL_Status EXTI_LineConfig(uint32_t line, EXTI_Trigger trigger, uint32_t mode)
{
    uint32_t t = (uint32_t)trigger;
    uint32_t b;
    uint32_t bit;

    SPL_REQUIRE(line <= EXTI_MAX_LINE, SPL_ERR_PARAM);
    SPL_REQUIRE(t <= 3U, SPL_ERR_PARAM);
    SPL_REQUIRE((mode != 0U) && ((mode & ~3U) == 0U), SPL_ERR_PARAM);
    SPL_REQUIRE(!((Exti_IsDir(line) != 0U) && (t != 0U)), SPL_ERR_PARAM);
    SPL_REQUIRE(!((Exti_IsCfg(line) != 0U) && (t == 0U)), SPL_ERR_PARAM);
    SPL_REQUIRE(Exti_Supported(line) != 0U, SPL_ERR_UNSUPPORTED);
    b = Exti_Bank(line);
    bit = Exti_Bit(line);
    if (Exti_IsCfg(line) != 0U)
    {
        /* structural, every level: the same configuration is not rewritten (a rewritten edge
         * setting clears PR, RM 20.5.2), the PR bit stays as it is */
        if (Exti_Same(line, t, mode) != 0U)
        {
            return SPL_OK;
        }
        SPL_REQUIRE(Exti_LineOn(line) == 0U, SPL_ERR_STATE);
        *Exti_Rtsr(b) = (*Exti_Rtsr(b) & ~bit) | (((t & 1U) != 0U) ? bit : 0U);
        *Exti_Ftsr(b) = (*Exti_Ftsr(b) & ~bit) | (((t & 2U) != 0U) ? bit : 0U);
    }
    /* the masks last: an edge written first cannot raise PR while the masks are still off */
    *Exti_Imr(b) = (*Exti_Imr(b) & ~bit) | (((mode & EXTI_MODE_INTERRUPT) != 0U) ? bit : 0U);
    *Exti_Emr(b) = (*Exti_Emr(b) & ~bit) | (((mode & EXTI_MODE_EVENT) != 0U) ? bit : 0U);
    return SPL_OK;
}

SPL_Status EXTI_DisableLine(uint32_t line)
{
    uint32_t b;
    uint32_t bit;

    SPL_REQUIRE(line <= EXTI_MAX_LINE, SPL_ERR_PARAM);
    SPL_REQUIRE(Exti_Supported(line) != 0U, SPL_ERR_UNSUPPORTED);
    b = Exti_Bank(line);
    bit = Exti_Bit(line);
    /* the masks first: the CPU is no longer notified, then the edges close */
    *Exti_Imr(b) = *Exti_Imr(b) & ~bit;
    *Exti_Emr(b) = *Exti_Emr(b) & ~bit;
    if (Exti_IsCfg(line) != 0U)
    {
        *Exti_Rtsr(b) = *Exti_Rtsr(b) & ~bit;
        *Exti_Ftsr(b) = *Exti_Ftsr(b) & ~bit;
    }
    return SPL_OK;
}

SPL_Status EXTI_GenerateEvent(uint32_t line)
{
    uint32_t b;
    uint32_t bit;

    SPL_REQUIRE(line <= EXTI_MAX_LINE, SPL_ERR_PARAM);
    SPL_REQUIRE(Exti_IsDir(line) == 0U, SPL_ERR_PARAM); /* direct lines have no SWIER bit */
    SPL_REQUIRE(Exti_Supported(line) != 0U, SPL_ERR_UNSUPPORTED);
    b = Exti_Bank(line);
    bit = Exti_Bit(line);
    SPL_REQUIRE(((*Exti_Rtsr(b) | *Exti_Ftsr(b)) & bit) != 0U, SPL_ERR_STATE);
    SPL_REQUIRE(Exti_LineOn(line) != 0U, SPL_ERR_STATE);
    *Exti_Swier(b) = bit; /* one bit, a direct store: the hardware clears it */
    return SPL_OK;
}

SPL_Status EXTI_IsPending(uint32_t line, uint8_t *pending)
{
    uint32_t b;

    SPL_REQUIRE(pending != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(line <= EXTI_MAX_LINE, SPL_ERR_PARAM);
    SPL_REQUIRE(Exti_IsDir(line) == 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(Exti_Supported(line) != 0U, SPL_ERR_UNSUPPORTED);
    b = Exti_Bank(line);
    *pending = ((*Exti_Pr(b) & Exti_Bit(line)) != 0U) ? 1U : 0U;
    return SPL_OK;
}

SPL_Status EXTI_ClearPending(uint32_t line)
{
    uint32_t b;

    SPL_REQUIRE(line <= EXTI_MAX_LINE, SPL_ERR_PARAM);
    SPL_REQUIRE(Exti_IsDir(line) == 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(Exti_Supported(line) != 0U, SPL_ERR_UNSUPPORTED);
    b = Exti_Bank(line);
    *Exti_Pr(b) = Exti_Bit(line); /* rc_w1: only this bit */
    (void)*Exti_Pr(b); /* METHOD 1.7: the clear has reached the peripheral before return */
    return SPL_OK;
}
