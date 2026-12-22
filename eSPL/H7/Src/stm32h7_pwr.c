/* Power control driver (Docs/v0.2_PWR_CONTRACT.md). No static state. The only wait of the library
 * is the bounded ACTVOSRDY poll in PWR_ConfigSupply (Run* forbids RAM writes, RM0433 6.4.1). */
/* Library unit: spl_check.h link guard reference is produced here too (CHECK_LEVEL.md 3.2). */
#define SPL_LIBRARY_BUILD 1
#include "stm32h7_pwr.h"
#include "stm32h7_rcc.h"
#include "stm32h7_rcc_up.h"
#include "stm32h7_flash.h"
#include "stm32h7_dbgmcu.h"
#include "stm32h7_clk_limits.h"
#include "stm32h7_usart_kernel.h"
#include "stm32h7_hrtim_run.h"
#include "stm32h7_usb_run.h"

#define PWR_CR3_SUPPLY_MASK (PWR_CR3_LDOEN | PWR_CR3_BYPASS)
/* Bits kept by the single PWR_CR3 write: upper-byte r/w fields and reserved bit 6 ("Reserved,
 * must be kept at reset value", reset 1 on rev V: RM0433 6.8.4, PWR-A6). */
#define PWR_CR3_BIT6 (1UL << 6U)
#define PWR_CR3_KEEP                                                                               \
    (PWR_CR3_USB33DEN | PWR_CR3_USBREGEN | PWR_CR3_VBE | PWR_CR3_VBRS | PWR_CR3_BIT6)

/* PWR_D3CR.VOS / PWR_CSR1.ACTVOS codes: 01 VOS3, 10 VOS2, 11 VOS1, 00 reserved. */
static uint32_t PWR_VosToCode(PWR_Vos vos)
{
    return (vos == PWR_VOS3) ? 1U : ((vos == PWR_VOS2) ? 2U : 3U);
}

static PWR_Vos PWR_CodeToVos(uint32_t code)
{
    return (code == 1U) ? PWR_VOS3 : ((code == 2U) ? PWR_VOS2 : PWR_VOS1);
}

SPL_Status PWR_ConfigSupply(PWR_Supply supply, uint32_t budget)
{
    uint32_t r;
    uint32_t cur;
    uint32_t want;
    uint32_t i;

    SPL_REQUIRE(!((supply != PWR_SUPPLY_LDO) && (supply != PWR_SUPPLY_BYPASS)), SPL_ERR_PARAM);
    SPL_REQUIRE(budget != 0U, SPL_ERR_PARAM);
    want = (supply == PWR_SUPPLY_LDO) ? PWR_CR3_LDOEN : PWR_CR3_BYPASS;
    r = PWR->CR3; /* the only read used to build the write */
    cur = r & PWR_CR3_SUPPLY_MASK;
    if ((cur == 0U) || (cur == PWR_CR3_SUPPLY_MASK))
    {
        return SPL_ERR_HW; /* illegal combination cannot be stored (RM0433 Table 34) */
    }
    if ((r & PWR_CR3_SCUEN) == 0U)
    {
        SPL_REQUIRE(cur == want,
                    SPL_ERR_STATE); /* already locked with another supply: power cycle needed */
    }
    else
    {
        /* Single 32-bit write of the write-once lower byte; SCUEN written 0 (PWR-A4). */
        PWR->CR3 = (r & PWR_CR3_KEEP) | want;
        (void)PWR->CR3;
    }
    for (i = 0U; i < budget; i++)
    {
        if ((PWR->CSR1 & PWR_CSR1_ACTVOSRDY) != 0U)
        {
            return SPL_OK;
        }
    }
    return SPL_ERR_TIMEOUT; /* write done; do not touch RAM, inspect PWR_GetSupplyStatus */
}

SPL_Status PWR_GetSupplyStatus(PWR_SupplyStatus *st)
{
    uint32_t r;
    uint32_t cur;

    SPL_REQUIRE(st != NULL, SPL_ERR_PARAM);
    r = PWR->CR3;
    cur = r & PWR_CR3_SUPPLY_MASK;
    if ((cur == 0U) || (cur == PWR_CR3_SUPPLY_MASK))
    {
        return SPL_ERR_HW;
    }
    st->locked = ((r & PWR_CR3_SCUEN) == 0U) ? 1U : 0U;
    st->supply = (cur == PWR_CR3_LDOEN) ? PWR_SUPPLY_LDO : PWR_SUPPLY_BYPASS;
    st->act_vos_ready = ((PWR->CSR1 & PWR_CSR1_ACTVOSRDY) != 0U) ? 1U : 0U;
    return SPL_OK;
}

SPL_Status PWR_GetVoltageScaling(PWR_VosStatus *st)
{
    uint32_t d3;
    uint32_t csr;
    uint32_t code;
    uint32_t act;
    uint32_t oden;

    SPL_REQUIRE(st != NULL, SPL_ERR_PARAM);
    d3 = PWR->D3CR;
    csr = PWR->CSR1;
    oden = SYSCFG->PWRCR & SYSCFG_PWRCR_ODEN;
    code = (d3 & PWR_D3CR_VOS) >> PWR_D3CR_VOS_Pos;
    act = (csr & PWR_CSR1_ACTVOS) >> PWR_CSR1_ACTVOS_Pos;
    if ((code == 0U) || (act == 0U) || ((oden != 0U) && (code != 3U)))
    {
        return SPL_ERR_HW;
    }
    st->vos = (oden != 0U) ? PWR_VOS0 : PWR_CodeToVos(code);
    st->vos_ready = ((d3 & PWR_D3CR_VOSRDY) != 0U) ? 1U : 0U;
    st->act_vos = PWR_CodeToVos(act);
    st->act_vos_ready = ((csr & PWR_CSR1_ACTVOSRDY) != 0U) ? 1U : 0U;
    return SPL_OK;
}

/* RCCK-5 (Docs/v0.3_RCC_KERNEL_CONTRACT.md): the kernel clock of every running USART group must
 * fit RM0433 Table 60 at target scale t. VOS does not change any source frequency, so only the
 * ceiling is checked. HSIDIVF = 0 -> SPL_BUSY forwarded; a group without a computable kernel clock
 * (source off, PLL2Q/PLL3Q, reserved code) has nothing to exceed and is skipped. */
static SPL_Status PWR_CheckUsartKernel(PWR_Vos t, const RCC_ClocksTypeDef *c)
{
    uint32_t g;
    uint32_t hz;
    SPL_Status st;

    for (g = 0U; g < UKER_NGROUP; g++)
    {
        if (UsartKer_GroupRunning(g) != 0U)
        {
            hz = 0U;
            st = UsartKer_Hz(g, UsartKer_Sel(g), c, &hz);
            if (st == SPL_BUSY)
            {
                return st;
            }
            SPL_REQUIRE(!((st == SPL_OK) && (hz > ClkLim_UsartKernel(t))),
                        SPL_ERR_STATE); /* RCCK-5: running USART above Table 60 at the target */
        }
    }
    return SPL_OK;
}

/* Lowering check: current clocks, PLL1 P output and FLASH latency must fit target scale t. */
static SPL_Status PWR_CheckLower(PWR_Vos t, uint32_t hse_hz)
{
    RCC_ClocksTypeDef c;
    uint32_t lat;
    uint32_t wrhf;
    uint32_t ws;
    uint32_t code;
    uint32_t vcol = ((RCC->PLLCFGR & RCC_PLLCFGR_PLL1VCOSEL) != 0U) ? 1U : 0U;
    /* rounded up: "clock <= limit" and the wait states judge the exact clock (M460-015 propagation, Q-014) */
    SPL_Status st = Rcc_GetClocksUp(hse_hz, &c);

    if (st != SPL_OK)
    {
        return st;
    }
    SPL_REQUIRE(c.sysclk_hz <= ClkLim_Cpu(t), SPL_ERR_STATE);
    SPL_REQUIRE(c.cpu_hz <= ClkLim_Cpu(t), SPL_ERR_STATE);
    SPL_REQUIRE(c.pll1_p_hz <= ClkLim_PllP(t, vcol), SPL_ERR_STATE);
    SPL_REQUIRE(c.hclk_hz <= ClkLim_Hclk(t), SPL_ERR_STATE);
    SPL_REQUIRE(c.pclk1_hz <= ClkLim_Pclk(t), SPL_ERR_STATE);
    SPL_REQUIRE(c.pclk2_hz <= ClkLim_Pclk(t), SPL_ERR_STATE);
    SPL_REQUIRE(c.pclk3_hz <= ClkLim_Pclk(t), SPL_ERR_STATE);
    SPL_REQUIRE(c.pclk4_hz <= ClkLim_Pclk(t), SPL_ERR_STATE);
    st = PWR_CheckUsartKernel(t, &c);
    if (st != SPL_OK)
    {
        return st;
    }
    st = FLASH_GetLatency(&lat, &wrhf);
    if (st != SPL_OK)
    {
        return st;
    }
    if (FLASH_CalcLatency(c.hclk_hz, t, &ws, &code) != SPL_OK)
    {
        return SPL_ERR_STATE; /* AXI clock above Table 17 for the target */
    }
    SPL_REQUIRE(lat >= ws, SPL_ERR_STATE);
    SPL_REQUIRE(wrhf >= code, SPL_ERR_STATE);
    return SPL_OK;
}

SPL_Status PWR_StartVoltageScaling(PWR_Vos vos, uint32_t hse_hz)
{
    uint32_t d3;
    uint32_t code;
    uint32_t oden;
    PWR_Vos cur;
    SPL_Status st;
    uint16_t rev = 0U;

    SPL_REQUIRE((uint32_t)vos <= (uint32_t)PWR_VOS3, SPL_ERR_PARAM);
    SPL_REQUIRE((PWR->CR3 & PWR_CR3_SCUEN) == 0U,
                SPL_ERR_STATE); /* supply not configured (RM0433 6.4.2) */
    d3 = PWR->D3CR;
    oden = SYSCFG->PWRCR & SYSCFG_PWRCR_ODEN;
    code = (d3 & PWR_D3CR_VOS) >> PWR_D3CR_VOS_Pos;
    if ((code == 0U) || ((oden != 0U) && (code != 3U)))
    {
        return SPL_ERR_HW; /* reserved code, or ODEN left set after Stop (RM0433 6.6.2) */
    }
    if (((d3 & PWR_D3CR_VOSRDY) == 0U) || ((PWR->CSR1 & PWR_CSR1_ACTVOSRDY) == 0U))
    {
        return SPL_BUSY; /* scale transition in progress */
    }
    cur = (oden != 0U) ? PWR_VOS0 : PWR_CodeToVos(code);
    if (vos == cur)
    {
        return SPL_OK;
    }
    if (Hrtim_Running() != 0U)
    {
        return SPL_ERR_STATE; /* U-3: a VOS change under a running HRTIM */
    }
    if (vos == PWR_VOS0)
    {
        /* ERRATA ES0392 2.2.21: VOS0 / 480 MHz only on 0x2001 and 0x2003. */
        st = DBGMCU_GetRevision(&rev);
        if (st != SPL_OK)
        {
            return st;
        }
        if (rev == DBGMCU_REV_T)
        {
            return SPL_ERR_UNSUPPORTED; /* T: at most 400 MHz (PLAN section 5 question 2) */
        }
        SPL_REQUIRE((PWR->CR3 & PWR_CR3_LDOEN) != 0U,
                    SPL_ERR_STATE); /* VOS0 only with the LDO (DS12110 Table 112 note 4) */
        SPL_REQUIRE(cur == PWR_VOS1, SPL_ERR_STATE); /* ODEN only in VOS1 (RM0433 12.3.10) */
        SPL_REQUIRE((RCC->APB4ENR & RCC_APB4ENR_SYSCFGEN) != 0U, SPL_ERR_STATE);
        SYSCFG->PWRCR = SYSCFG_PWRCR_ODEN;
        (void)SYSCFG->PWRCR;
        return SPL_OK;
    }
    if (cur == PWR_VOS0)
    {
        SPL_REQUIRE(vos == PWR_VOS1, SPL_ERR_STATE); /* leave VOS0 through VOS1 */
        st = PWR_CheckLower(PWR_VOS1, hse_hz);
        if (st != SPL_OK)
        {
            return st;
        }
        SPL_REQUIRE((RCC->APB4ENR & RCC_APB4ENR_SYSCFGEN) != 0U, SPL_ERR_STATE);
        SYSCFG->PWRCR = 0U;
        (void)SYSCFG->PWRCR;
        return SPL_OK;
    }
    if ((uint32_t)vos > (uint32_t)cur)
    {
        st = PWR_CheckLower(vos, hse_hz); /* lowering the voltage */
        if (st != SPL_OK)
        {
            return st;
        }
    }
    PWR->D3CR = PWR_VosToCode(vos) << PWR_D3CR_VOS_Pos;
    (void)PWR->D3CR;
    return SPL_OK;
}

SPL_Status PWR_SetBackupAccess(uint32_t enable)
{
    SPL_REQUIRE(enable <= 1U, SPL_ERR_PARAM);
    PWR->CR1 = (PWR->CR1 & ~PWR_CR1_DBP) | ((enable != 0U) ? PWR_CR1_DBP : 0U);
    (void)PWR->CR1;
    return SPL_OK;
}

/* v0.11 USB supply (Docs/v0.11_USB_CRS_CONTRACT.md). PWR_CR3 lower byte is written once after POR (RM0433 6.8.4): the store
 * below is only made after the supply is locked (SCUEN = 0), so it never spends that write. */
#define PWR_CR3_USB_MASK (PWR_CR3_USB33DEN | PWR_CR3_USBREGEN)
#define PWR_USB_SUPPLY_MAX 2U

SPL_Status PWR_SetUsbSupply(PWR_UsbSupply supply)
{
    uint32_t s = (uint32_t)supply;
    uint32_t r;
    uint32_t bits;

    SPL_REQUIRE(s <= PWR_USB_SUPPLY_MAX, SPL_ERR_PARAM);
    r = PWR->CR3;
    /* SCUEN = 1: the supply byte is not written yet; this store would spend its single write (SCUEN clears only by that write). */
    SPL_REQUIRE((r & PWR_CR3_SCUEN) == 0U, SPL_ERR_STATE);
    if (s == (uint32_t)PWR_USB_SUPPLY_REGULATOR)
    {
        bits = PWR_CR3_USB33DEN | PWR_CR3_USBREGEN;
    }
    else if (s == (uint32_t)PWR_USB_SUPPLY_EXTERNAL)
    {
        bits = PWR_CR3_USB33DEN;
    }
    else
    {
        bits = 0U;
    }
    /* A running OTG core (bus clock on, FS PHY powered: Usb_Running, as RCC-61) would lose or change its transceiver supply: STATE,
     * a hardware-dependent state, so a plain return at every level. Rewriting the same supply is allowed (test plan E3). */
    if (((r & PWR_CR3_USB_MASK) != bits) && (Usb_Running() != 0U))
    {
        return SPL_ERR_STATE;
    }
    PWR->CR3 = (r & (PWR_CR3_KEEP & ~PWR_CR3_USB_MASK)) | (r & PWR_CR3_SUPPLY_MASK) | bits;
    if ((PWR->CR3 & PWR_CR3_USB_MASK) != bits)
    {
        return SPL_ERR_HW;
    }
    return SPL_OK;
}

SPL_Status PWR_GetUsbSupply(PWR_UsbSupplyStatus *st)
{
    uint32_t r;
    uint32_t bits;

    SPL_REQUIRE(st != NULL, SPL_ERR_PARAM);
    r = PWR->CR3;
    bits = r & PWR_CR3_USB_MASK;
    st->ready = ((r & PWR_CR3_USB33RDY) != 0U) ? 1U : 0U;
    if (bits == PWR_CR3_USBREGEN)
    {
        st->supply = PWR_USB_SUPPLY_REGULATOR; /* the regulator is on; its level detector is off */
        return SPL_ERR_HW;
    }
    if (bits == PWR_CR3_USB_MASK)
    {
        st->supply = PWR_USB_SUPPLY_REGULATOR;
    }
    else if (bits == PWR_CR3_USB33DEN)
    {
        st->supply = PWR_USB_SUPPLY_EXTERNAL;
    }
    else
    {
        st->supply = PWR_USB_SUPPLY_OFF;
    }
    return SPL_OK;
}

SPL_Status PWR_UsbSupplyReady(void)
{
    uint32_t r = PWR->CR3;

    if ((r & PWR_CR3_USB33DEN) == 0U)
    {
        return SPL_ERR_STATE;
    }
    return ((r & PWR_CR3_USB33RDY) != 0U) ? SPL_OK : SPL_BUSY;
}
