/* EADC driver, see Inc/m460_eadc.h and Docs/v0.1_EADC_CONTRACT.md. */
#define SPL_LIBRARY_BUILD 1
#include "m460_eadc.h"
#include "m460_priv.h"

#define EADC_EXTERNAL_COUNT 16U /* modules with channel, trigger and averaging */
#define EADC_CALSEL_MSK 0x000F0000U
#define EADC_CALSEL_MSB1                                                                           \
    0x00020000U /* value of the vendor BSP; the TRM does not describe the field */
#define EADC_LINE_ENABLE ((uint32_t)EADC_CTL_ADCIEN0_Msk)
#define EADC_LINE_FLAG ((uint32_t)(EADC_STATUS2_ADIF0_Msk | EADC_STATUS2_ADOVIF0_Msk))
#define EADC_LINE_FLAGS 0x00000F0FU /* ADIF0..3, ADOVIF0..3 */
#define EADC_LINES_ENABLE                                                                          \
    (EADC_CTL_ADCIEN0_Msk | EADC_CTL_ADCIEN1_Msk | EADC_CTL_ADCIEN2_Msk | EADC_CTL_ADCIEN3_Msk)
#define EADC_MODULE_MARK EADC_SCTL_TRGDLYCNT_Msk /* SCTL after HW of EADC_ModuleConfig (R9) */
#define EADC_CLOCK_HCLK 2U
#define EADC_MCTL1_OFFSET 0x140U

/* SPL_OK; PARAM: not an EADC instance; STATE: its module clock is off. */
static SPL_Status EADC_Check(const EADC_T *eadc)
{
    uint32_t enabled;

    if (eadc == EADC0)
    {
        enabled = CLK->APBCLK0 & CLK_APBCLK0_EADC0CKEN_Msk;
    }
    else if (eadc == EADC1)
    {
        enabled = CLK->APBCLK1 & CLK_APBCLK1_EADC1CKEN_Msk;
    }
    else if (eadc == EADC2)
    {
        enabled = CLK->APBCLK2 & CLK_APBCLK2_EADC2CKEN_Msk;
    }
    else
    {
        return SPL_ERR_PARAM;
    }
    return (enabled != 0U) ? SPL_OK : SPL_ERR_STATE;
}

/* 1: clock from HCLK and not safe beside PCLK1: PCLK1 is divided and the clock is above half of it
 * (HW-077). A PLL clock is not known here. */
static uint32_t EADC_ClockTooFast(const EADC_T *eadc)
{
    uint32_t apb = (CLK->PCLKDIV & CLK_PCLKDIV_APB1DIV_Msk) >> CLK_PCLKDIV_APB1DIV_Pos;
    uint32_t source;
    uint32_t divider;

    if (eadc == EADC0)
    {
        source = (CLK->CLKSEL0 & CLK_CLKSEL0_EADC0SEL_Msk) >> CLK_CLKSEL0_EADC0SEL_Pos;
        divider = (CLK->CLKDIV0 & CLK_CLKDIV0_EADC0DIV_Msk) >> CLK_CLKDIV0_EADC0DIV_Pos;
    }
    else if (eadc == EADC1)
    {
        source = (CLK->CLKSEL0 & CLK_CLKSEL0_EADC1SEL_Msk) >> CLK_CLKSEL0_EADC1SEL_Pos;
        divider = (CLK->CLKDIV2 & CLK_CLKDIV2_EADC1DIV_Msk) >> CLK_CLKDIV2_EADC1DIV_Pos;
    }
    else
    {
        source = (CLK->CLKSEL0 & CLK_CLKSEL0_EADC2SEL_Msk) >> CLK_CLKSEL0_EADC2SEL_Pos;
        divider = (CLK->CLKDIV5 & CLK_CLKDIV5_EADC2DIV_Msk) >> CLK_CLKDIV5_EADC2DIV_Pos;
    }
    return ((source == EADC_CLOCK_HCLK) && (apb != 0U) && ((divider + 1U) < (2U << apb))) ? 1U : 0U;
}

/* MnCTL1 of module 0..15; the vendor header declares 15 of the 16 registers. */
static volatile uint32_t *EADC_AverageRegister(const EADC_T *eadc, uint32_t module)
{
    return (volatile uint32_t *)((uintptr_t)eadc + EADC_MCTL1_OFFSET + (4U * module));
}

static uint32_t EADC_Calibrated(const EADC_T *eadc)
{
    return (((eadc->CTL & EADC_CTL_ADCEN_Msk) != 0U) &&
            ((eadc->CALSR & EADC_CALSR_CALIF_Msk) != 0U))
               ? 1U
               : 0U;
}

/* VALID bits of modules 0..18 (STATUS0 bits 15..0, STATUS1 bits 2..0): results not read yet. */
static uint32_t EADC_Unread(const EADC_T *eadc)
{
    return (uint32_t)((eadc->STATUS0 & EADC_STATUS0_VALID_Msk) |
                      ((eadc->STATUS1 & EADC_STATUS1_VALID_Msk) << EADC_EXTERNAL_COUNT));
}

/* Modules of the mask that carry the mark of a failed EADC_ModuleConfig (R9): a trigger delay,
 * which a good EADC_ModuleConfig never writes. Modules 16..18 have no such field. */
static uint32_t EADC_Marked(const EADC_T *eadc, uint32_t modules)
{
    uint32_t marked = 0U;
    uint32_t n;

    for (n = 0U; n < EADC_EXTERNAL_COUNT; n++)
    {
        if (((modules & (1U << n)) != 0U) && ((eadc->SCTL[n] & EADC_SCTL_TRGDLYCNT_Msk) != 0U))
        {
            marked |= 1U << n;
        }
    }
    return marked;
}

/* Reading a result register clears VALID and OV. */
static void EADC_DropResults(const EADC_T *eadc, uint32_t modules)
{
    uint32_t n;

    for (n = 0U; n < EADC_MODULE_COUNT; n++)
    {
        if ((modules & (1U << n)) != 0U)
        {
            (void)eadc->DAT[n];
        }
    }
}

static uint32_t EADC_TriggerValid(uint32_t trigger)
{
    return (((trigger <= EADC_TRIGGER_BPWM1) && (trigger != 1U)) ||
            (trigger == EADC_TRIGGER_PIN_RISING) || (trigger == EADC_TRIGGER_PIN_FALLING) ||
            (trigger == EADC_TRIGGER_PIN_BOTH))
               ? 1U
               : 0U;
}

static uint32_t EADC_ModuleValid(uint32_t module, const EADC_ModuleTypeDef *config)
{
    uint32_t valid = 0U;

    if ((config->sampleClocks == 0U) || (config->sampleClocks > 256U))
    {
        valid = 0U;
    }
    else if (module < EADC_EXTERNAL_COUNT)
    {
        valid = ((config->channel <= 15U) && (config->average <= EADC_AVERAGE_256)) ? 1U : 0U;
        valid &= EADC_TriggerValid(config->trigger);
    }
    else if (module < EADC_MODULE_COUNT)
    {
        valid = ((config->channel | config->trigger | config->average) == 0U) ? 1U : 0U;
    }
    else
    {
        valid = 0U;
    }
    return valid;
}

SPL_Status EADC_Init(EADC_T *eadc)
{
    uint32_t n;

    M460_REQUIRE_OK(EADC_Check(eadc));
    if (((eadc->CTL & EADC_CTL_ADCEN_Msk) != 0U) || ((eadc->STATUS2 & EADC_STATUS2_BUSY_Msk) != 0U))
    {
        return SPL_ERR_STATE; /* triggers and PDMA of other code may be running */
    }
    if (EADC_ClockTooFast(eadc) != 0U)
    {
        return SPL_ERR_STATE; /* calibration and results would be wrong */
    }
    eadc->CTL = 0U; /* interrupts off first */
    eadc->PDMACTL = 0U;
    eadc->CTL1 = 0U; /* 12 bits */
    for (n = 0U; n < EADC_MODULE_COUNT; n++)
    {
        eadc->SCTL[n] = 0U; /* software trigger only */
    }
    for (n = 0U; n < EADC_EXTERNAL_COUNT; n++)
    {
        *EADC_AverageRegister(eadc, n) = 0U;
    }
    for (n = 0U; n < EADC_LINE_COUNT; n++)
    {
        eadc->INTSRC[n] = 0U;
        eadc->CMP[n] = 0U;
    }
    eadc->CTL = EADC_CTL_ADCEN_Msk;
    if (eadc->CTL != EADC_CTL_ADCEN_Msk)
    {
        eadc->CTL = 0U;
        return SPL_ERR_HW; /* not enabled */
    }
    /* The calibration flag clears only while the converter is enabled (HW-037). */
    eadc->CALSR = EADC_CALSR_CALIF_Msk;
    eadc->PENDSTS = EADC_MODULES_ALL; /* write-1-to-clear: cancels the conversions */
    eadc->OVSTS = EADC_MODULES_ALL;   /* write-1-to-clear */
    eadc->STATUS2 = EADC_LINE_FLAGS | EADC_STATUS2_ADCMPF0_Msk | EADC_STATUS2_ADCMPF1_Msk |
                    EADC_STATUS2_ADCMPF2_Msk | EADC_STATUS2_ADCMPF3_Msk;
    EADC_DropResults(eadc, EADC_MODULES_ALL);
    eadc->CALCTL = (eadc->CALCTL & ~(EADC_CALSEL_MSK | EADC_CALCTL_CALIE_Msk)) | EADC_CALSEL_MSB1;
    eadc->CALCTL |= EADC_CALCTL_CAL_Msk;
    return SPL_OK;
}

SPL_Status EADC_PollReady(EADC_T *eadc)
{
    M460_REQUIRE_OK(EADC_Check(eadc));
    if ((eadc->CTL & EADC_CTL_ADCEN_Msk) == 0U)
    {
        return SPL_ERR_STATE; /* would never be ready */
    }
    return (EADC_Calibrated(eadc) != 0U) ? SPL_OK : SPL_BUSY;
}

SPL_Status EADC_Disable(EADC_T *eadc)
{
    M460_REQUIRE_OK(EADC_Check(eadc));
    eadc->PDMACTL = 0U;
    eadc->PENDSTS = EADC_MODULES_ALL; /* write-1-to-clear: cancels the conversions */
    eadc->CTL = 0U;
    if (((eadc->CTL & EADC_CTL_ADCEN_Msk) != 0U) || ((eadc->STATUS2 & EADC_STATUS2_BUSY_Msk) != 0U))
    {
        return SPL_BUSY; /* the last conversion ends */
    }
    return SPL_OK;
}

SPL_Status EADC_ModuleStructInit(EADC_ModuleTypeDef *config)
{
    SPL_REQUIRE(config != NULL, SPL_ERR_PARAM);
    config->channel = 0U;
    config->trigger = EADC_TRIGGER_SOFTWARE;
    config->sampleClocks = 1U;
    config->average = EADC_AVERAGE_1;
    return SPL_OK;
}

SPL_Status EADC_ModuleConfig(EADC_T *eadc, uint32_t module, const EADC_ModuleTypeDef *config)
{
    uint32_t control;
    uint32_t average;

    M460_REQUIRE_OK(EADC_Check(eadc));
    SPL_REQUIRE(config != NULL, SPL_ERR_PARAM);
    if (EADC_ModuleValid(module, config) == 0U)
    {
        return SPL_ERR_PARAM; /* another register or another field */
    }
    if (EADC_Calibrated(eadc) == 0U)
    {
        return SPL_ERR_STATE; /* a trigger could disturb the calibration */
    }
    /* old trigger off, or it starts the new setting half written; marked, so that after BUSY
     * EADC_Start refuses the module instead of converting channel 0 (CCL-2 rerun) */
    eadc->SCTL[module] = EADC_MODULE_MARK;
    if (((eadc->PENDSTS & (1U << module)) != 0U) ||
        (((eadc->STATUS2 & EADC_STATUS2_BUSY_Msk) != 0U) &&
         ((eadc->STATUS3 & EADC_STATUS3_CURSPL_Msk) == module)))
    {
        return SPL_BUSY; /* the result would belong to the old setting */
    }
    control = config->channel | (config->trigger << EADC_SCTL_TRGSEL_Pos) |
              ((config->sampleClocks - 1U) << EADC_SCTL_EXTSMPT_Pos);
    if (module < EADC_EXTERNAL_COUNT)
    {
        average = config->average << EADC_MCTL1_ACU_Pos;
        average |= (config->average != EADC_AVERAGE_1) ? EADC_MCTL1_AVG_Msk : 0U;
        *EADC_AverageRegister(eadc, module) = average;
        if (*EADC_AverageRegister(eadc, module) != average)
        {
            return SPL_ERR_HW; /* results would have more than 12 bits or less averaging; the mark
                                  written above stays: EADC_Start refuses the module */
        }
    }
    EADC_DropResults(eadc, 1U << module);
    eadc->SCTL[module] = control;
    if (eadc->SCTL[module] != control)
    {
        eadc->SCTL[module] = EADC_MODULE_MARK; /* no hardware trigger, EADC_Start refuses */
        return SPL_ERR_HW;                     /* another channel or trigger */
    }
    return SPL_OK;
}

SPL_Status EADC_Start(EADC_T *eadc, uint32_t modules)
{
    M460_REQUIRE_OK(EADC_Check(eadc));
    if ((modules == 0U) || (modules > EADC_MODULES_ALL))
    {
        return SPL_ERR_PARAM; /* nothing would start, or a reserved bit is written */
    }
    if (EADC_Calibrated(eadc) == 0U)
    {
        return SPL_ERR_STATE; /* no conversion, or a wrong one */
    }
    if (EADC_Marked(eadc, modules) != 0U)
    {
        return SPL_ERR_STATE; /* EADC_ModuleConfig failed: the setting is not the asked one */
    }
    if (((eadc->PENDSTS & modules) != 0U) ||
        (((eadc->STATUS2 & EADC_STATUS2_BUSY_Msk) != 0U) &&
         (((1U << (eadc->STATUS3 & EADC_STATUS3_CURSPL_Msk)) & modules) != 0U)))
    {
        return SPL_BUSY; /* the trigger would be lost, or the result taken for the new one */
    }
    if ((EADC_Unread(eadc) & modules & ~eadc->PDMACTL) != 0U)
    {
        return SPL_ERR_STATE; /* an old result: the next EADC_ReadResult would give it */
    }
    eadc->SWTRG = modules;
    return SPL_OK;
}

SPL_Status EADC_ReadResult(EADC_T *eadc, uint32_t module, uint32_t *value, uint32_t *lost)
{
    uint32_t data;

    M460_REQUIRE_OK(EADC_Check(eadc));
    SPL_REQUIRE((value != NULL) && (lost != NULL), SPL_ERR_PARAM);
    if (module >= EADC_MODULE_COUNT)
    {
        return SPL_ERR_PARAM; /* another register */
    }
    data = eadc->DAT[module]; /* one read: it clears VALID and OV */
    if ((data & EADC_DAT_VALID_Msk) == 0U)
    {
        return SPL_WOULD_BLOCK; /* old or no result */
    }
    *value = data & EADC_DAT_RESULT_Msk;
    *lost = (data & EADC_DAT_OV_Msk) >> EADC_DAT_OV_Pos;
    return SPL_OK;
}

SPL_Status EADC_LineConfig(EADC_T *eadc, uint32_t line, uint32_t modules)
{
    uint32_t enable;

    M460_REQUIRE_OK(EADC_Check(eadc));
    if ((line >= EADC_LINE_COUNT) || (modules > EADC_MODULES_ALL))
    {
        return SPL_ERR_PARAM; /* another register */
    }
    if ((eadc->CTL & EADC_CTL_ADCEN_Msk) == 0U)
    {
        return SPL_ERR_STATE; /* EADC_Init would clear the setting */
    }
    if ((modules != 0U) && (eadc->PDMACTL != 0U))
    {
        return SPL_ERR_STATE; /* PDMA requests need every line off (TRM PDMACTL) */
    }
    enable = EADC_LINE_ENABLE << line;
    /* ADCRST is never written back as 1: a stale 1 would reset the converter (KSM-34) */
    eadc->CTL &= ~(enable | EADC_CTL_ADCRST_Msk);
    eadc->INTSRC[line] = modules;
    eadc->STATUS2 = EADC_LINE_FLAG << line; /* write-1-to-clear: old conversions */
    if (modules != 0U)
    {
        eadc->CTL |= enable; /* ADCRST read 0 after the first write */
        if ((eadc->CTL & enable) == 0U)
        {
            return SPL_ERR_HW; /* no interrupt */
        }
    }
    if (eadc->INTSRC[line] != modules)
    {
        eadc->CTL &= ~enable;
        return SPL_ERR_HW; /* other sources */
    }
    return SPL_OK;
}

SPL_Status EADC_ReadFlags(EADC_T *eadc, uint32_t *flags)
{
    M460_REQUIRE_OK(EADC_Check(eadc));
    SPL_REQUIRE(flags != NULL, SPL_ERR_PARAM);
    *flags = eadc->STATUS2 & EADC_FLAGS_ALL;
    return SPL_OK;
}

SPL_Status EADC_ClearFlags(EADC_T *eadc, uint32_t flags)
{
    M460_REQUIRE_OK(EADC_Check(eadc));
    if ((flags == 0U) || ((flags & ~EADC_FLAGS_ALL) != 0U))
    {
        return SPL_ERR_PARAM; /* such a flag does not exist */
    }
    if ((flags & EADC_FLAG_TRIGGER_LOST) != 0U)
    {
        eadc->OVSTS = EADC_MODULES_ALL; /* write-1-to-clear: STOVF is the sum of these bits */
    }
    eadc->STATUS2 = flags & EADC_LINE_FLAGS; /* write-1-to-clear */
    (void)eadc->STATUS2; /* read-back: the clear has reached the register (METHOD 1.7) */
    return SPL_OK;
}

SPL_Status EADC_DmaConfig(EADC_T *eadc, uint32_t modules)
{
    M460_REQUIRE_OK(EADC_Check(eadc));
    if (modules > EADC_MODULES_ALL)
    {
        return SPL_ERR_PARAM; /* module does not exist */
    }
    if (EADC_Calibrated(eadc) == 0U)
    {
        return SPL_ERR_STATE; /* EADC_Init would clear the setting */
    }
    if ((modules != 0U) && ((eadc->CTL & EADC_LINES_ENABLE) != 0U))
    {
        return SPL_ERR_STATE; /* the TRM asks for every interrupt line off (PDMACTL) */
    }
    EADC_DropResults(eadc, modules); /* each would be a request at once */
    eadc->PDMACTL = modules;
    if (eadc->PDMACTL != modules)
    {
        eadc->PDMACTL = 0U;
        return SPL_ERR_HW; /* other requests */
    }
    return SPL_OK;
}
