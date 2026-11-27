/* DAC driver, v0.7b (Docs/v0.7_DAC_CONTRACT.md). DAC1 only. No static state, no waits. Classes (METHOD 1.12): argument
 * checks and the "wrong state" checks on software-written bits (ENx, CENx, TENx, TSELx, DMAENx) are SPL_REQUIRE (FULL
 * only); UNSUPPORTED (MODE 4..7, TSEL 14 / 15) is a plain return. DAC_CR / DAC_MCR / DAC_CCR are read-modify-write
 * (channel 2 fields sit 16 bits above channel 1), DAC_SWTRIGR and DAC_SR get exactly the requested bits. */
#define SPL_LIBRARY_BUILD 1
#include <stddef.h>
#include "stm32h7_dac.h"

#define DAC_CH_SHIFT 16U
#define DAC_CR_CFG_MASK                                                                                \
    (DAC_CR_TEN1 | DAC_CR_TSEL1_Msk | DAC_CR_WAVE1_Msk | DAC_CR_MAMP1_Msk | DAC_CR_DMAEN1 | DAC_CR_DMAUDRIE1)
#define DAC_TSEL_MAX_SUPPORTED 13U
#define DAC_MODE_MAX_SUPPORTED 3U
#define DAC_MAMP_MAX 11U

/* a CMSIS mask moved to a channel's field, as a 32 bit word (a function: no cast of a composite expression, MISRA 10.8) */
static uint32_t Dac_Sh(uint32_t mask, uint32_t shift)
{
    return mask << shift;
}

static uint32_t Dac_Valid(const DAC_TypeDef *dac)
{
    return (dac == DAC1) ? 1U : 0U;
}

static uint32_t Dac_ChValid(uint32_t channel)
{
    return ((channel == DAC_CHANNEL_1) || (channel == DAC_CHANNEL_2)) ? 1U : 0U;
}

static uint32_t Dac_Shift(uint32_t channel)
{
    return (channel == DAC_CHANNEL_2) ? DAC_CH_SHIFT : 0U;
}

static volatile uint32_t *Dac_Dhr(DAC_TypeDef *dac, uint32_t channel, uint32_t align)
{
    volatile uint32_t *reg;

    if (channel == DAC_CHANNEL_1)
    {
        reg = (align == DAC_ALIGN_12R) ? &dac->DHR12R1 : ((align == DAC_ALIGN_12L) ? &dac->DHR12L1 : &dac->DHR8R1);
    }
    else
    {
        reg = (align == DAC_ALIGN_12R) ? &dac->DHR12R2 : ((align == DAC_ALIGN_12L) ? &dac->DHR12L2 : &dac->DHR8R2);
    }
    return reg;
}

/* A value is legal for the alignment (12R <= 0xFFF, 12L <= 0xFFF0 with bits 3:0 zero, 8R <= 0xFF). */
static uint32_t Dac_ValueOk(uint32_t align, uint32_t value)
{
    uint32_t ok = 0U;

    if (align == DAC_ALIGN_12R)
    {
        ok = (value <= 0xFFFU) ? 1U : 0U;
    }
    else if (align == DAC_ALIGN_12L)
    {
        ok = ((value <= 0xFFF0U) && ((value & 0xFU) == 0U)) ? 1U : 0U;
    }
    else if (align == DAC_ALIGN_8R)
    {
        ok = (value <= 0xFFU) ? 1U : 0U;
    }
    else
    {
        /* no other alignment */
    }
    return ok;
}

/* TEN = 1, TSEL = 0 and DMAEN = 0 for the channel whose CR bits start at shift. */
static uint32_t Dac_SwTriggerable(const DAC_TypeDef *dac, uint32_t shift)
{
    uint32_t cr = dac->CR >> shift;

    return (((cr & DAC_CR_TEN1) != 0U) && ((cr & DAC_CR_TSEL1_Msk) == 0U) && ((cr & DAC_CR_DMAEN1) == 0U)) ? 1U : 0U;
}

static void Dac_CrModify(DAC_TypeDef *dac, uint32_t clear, uint32_t set)
{
    dac->CR = (dac->CR & ~clear) | set;
}

SPL_Status DAC_ChannelConfig(DAC_TypeDef *dac, uint32_t channel, const DAC_ChannelConfigTypeDef *config)
{
    uint32_t sh;
    uint32_t cr;

    SPL_REQUIRE(Dac_Valid(dac) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(Dac_ChValid(channel) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(config != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(config->mode <= 7U, SPL_ERR_PARAM);
    SPL_REQUIRE((config->trigger_enable <= 1U) && (config->trigger_sel <= 15U), SPL_ERR_PARAM);
    SPL_REQUIRE((config->trigger_enable != 0U) || (config->trigger_sel == 0U), SPL_ERR_PARAM);
    SPL_REQUIRE(config->wave <= DAC_WAVE_TRIANGLE, SPL_ERR_PARAM);
    SPL_REQUIRE((config->wave == DAC_WAVE_NONE) || (config->trigger_enable != 0U), SPL_ERR_PARAM);
    SPL_REQUIRE(config->wave_amplitude <= DAC_MAMP_MAX, SPL_ERR_PARAM);
    SPL_REQUIRE((config->wave != DAC_WAVE_NONE) || (config->wave_amplitude == 0U), SPL_ERR_PARAM);
    SPL_REQUIRE(config->dma_enable <= 1U, SPL_ERR_PARAM);
    SPL_REQUIRE((config->dma_enable == 0U) || ((config->trigger_enable != 0U) && (config->trigger_sel != 0U)),
                SPL_ERR_PARAM);
    SPL_REQUIRE(config->dma_underrun_irq <= 1U, SPL_ERR_PARAM);
    SPL_REQUIRE((config->dma_underrun_irq == 0U) || (config->dma_enable != 0U), SPL_ERR_PARAM);
    if ((config->mode > DAC_MODE_MAX_SUPPORTED) || (config->trigger_sel > DAC_TSEL_MAX_SUPPORTED))
    {
        return SPL_ERR_UNSUPPORTED;
    }
    sh = Dac_Shift(channel);
    SPL_REQUIRE((dac->CR & (Dac_Sh(DAC_CR_EN1 | DAC_CR_CEN1, sh))) == 0U, SPL_ERR_STATE);

    /* ES0392 2.10.1: one write to a data register before MODE is programmed. */
    *Dac_Dhr(dac, channel, DAC_ALIGN_12R) = 0U;
    dac->MCR = (dac->MCR & ~(DAC_MCR_MODE1_Msk << sh)) | ((uint32_t)config->mode << sh);
    cr = ((config->trigger_enable != 0U) ? DAC_CR_TEN1 : 0U) | ((uint32_t)config->trigger_sel << DAC_CR_TSEL1_Pos) |
         ((uint32_t)config->wave << DAC_CR_WAVE1_Pos) | ((uint32_t)config->wave_amplitude << DAC_CR_MAMP1_Pos) |
         ((config->dma_enable != 0U) ? DAC_CR_DMAEN1 : 0U) | ((config->dma_underrun_irq != 0U) ? DAC_CR_DMAUDRIE1 : 0U);
    if (config->dma_underrun_irq != 0U)
    {
        dac->SR = Dac_Sh(DAC_SR_DMAUDR1, sh); /* an old underrun must not raise the interrupt at once */
    }
    Dac_CrModify(dac, Dac_Sh(DAC_CR_CFG_MASK, sh), cr << sh);
    return SPL_OK;
}

SPL_Status DAC_Enable(DAC_TypeDef *dac, uint32_t channel)
{
    uint32_t sh;

    SPL_REQUIRE(Dac_Valid(dac) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(Dac_ChValid(channel) != 0U, SPL_ERR_PARAM);
    sh = Dac_Shift(channel);
    SPL_REQUIRE((dac->CR & (Dac_Sh(DAC_CR_CEN1, sh))) == 0U, SPL_ERR_STATE);
    Dac_CrModify(dac, 0U, Dac_Sh(DAC_CR_EN1, sh));
    return SPL_OK;
}

SPL_Status DAC_Disable(DAC_TypeDef *dac, uint32_t channel)
{
    SPL_REQUIRE(Dac_Valid(dac) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(Dac_ChValid(channel) != 0U, SPL_ERR_PARAM);
    Dac_CrModify(dac, Dac_Sh(DAC_CR_EN1, Dac_Shift(channel)), 0U);
    return SPL_OK;
}

SPL_Status DAC_WriteData(DAC_TypeDef *dac, uint32_t channel, uint32_t align, uint32_t value)
{
    SPL_REQUIRE(Dac_Valid(dac) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(Dac_ChValid(channel) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(Dac_ValueOk(align, value) != 0U, SPL_ERR_PARAM);
    *Dac_Dhr(dac, channel, align) = value;
    return SPL_OK;
}

SPL_Status DAC_WriteDual(DAC_TypeDef *dac, uint32_t align, uint32_t value1, uint32_t value2)
{
    SPL_REQUIRE(Dac_Valid(dac) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(Dac_ValueOk(align, value1) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(Dac_ValueOk(align, value2) != 0U, SPL_ERR_PARAM);
    if (align == DAC_ALIGN_12R)
    {
        dac->DHR12RD = value1 | (value2 << 16U);
    }
    else if (align == DAC_ALIGN_12L)
    {
        dac->DHR12LD = value1 | (value2 << 16U);
    }
    else
    {
        dac->DHR8RD = value1 | (value2 << 8U);
    }
    return SPL_OK;
}

SPL_Status DAC_SoftwareTrigger(DAC_TypeDef *dac, uint32_t channel)
{
    uint32_t sh;

    SPL_REQUIRE(Dac_Valid(dac) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(Dac_ChValid(channel) != 0U, SPL_ERR_PARAM);
    sh = Dac_Shift(channel);
    SPL_REQUIRE(Dac_SwTriggerable(dac, sh) != 0U, SPL_ERR_STATE);
    dac->SWTRIGR = (channel == DAC_CHANNEL_2) ? DAC_SWTRIGR_SWTRIG2 : DAC_SWTRIGR_SWTRIG1;
    return SPL_OK;
}

SPL_Status DAC_SoftwareTriggerDual(DAC_TypeDef *dac)
{
    SPL_REQUIRE(Dac_Valid(dac) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE((Dac_SwTriggerable(dac, 0U) != 0U) && (Dac_SwTriggerable(dac, DAC_CH_SHIFT) != 0U), SPL_ERR_STATE);
    dac->SWTRIGR = DAC_SWTRIGR_SWTRIG1 | DAC_SWTRIGR_SWTRIG2;
    return SPL_OK;
}

SPL_Status DAC_ReadOutput(DAC_TypeDef *dac, uint32_t channel, uint32_t *value)
{
    SPL_REQUIRE(Dac_Valid(dac) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(Dac_ChValid(channel) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(value != NULL, SPL_ERR_PARAM);
    *value = ((channel == DAC_CHANNEL_2) ? dac->DOR2 : dac->DOR1) & 0xFFFU;
    return SPL_OK;
}

SPL_Status DAC_GetFlags(DAC_TypeDef *dac, uint32_t channel, uint32_t *flags)
{
    uint32_t sr;
    uint32_t f;
    uint32_t sh;

    SPL_REQUIRE(Dac_Valid(dac) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(Dac_ChValid(channel) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(flags != NULL, SPL_ERR_PARAM);
    sh = Dac_Shift(channel);
    sr = dac->SR >> sh;
    f = 0U;
    if ((sr & DAC_SR_DMAUDR1) != 0U)
    {
        f |= DAC_FLAG_DMAUDR;
    }
    if ((sr & DAC_SR_CAL_FLAG1) != 0U)
    {
        f |= DAC_FLAG_CALFLAG;
    }
    *flags = f;
    return SPL_OK;
}

SPL_Status DAC_ClearFlags(DAC_TypeDef *dac, uint32_t channel, uint32_t mask)
{
    SPL_REQUIRE(Dac_Valid(dac) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(Dac_ChValid(channel) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(mask == DAC_FLAG_DMAUDR, SPL_ERR_PARAM);
    dac->SR = Dac_Sh(DAC_SR_DMAUDR1, Dac_Shift(channel));
    return SPL_OK;
}

SPL_Status DAC_ITConfig(DAC_TypeDef *dac, uint32_t channel, uint32_t enable)
{
    uint32_t sh;

    SPL_REQUIRE(Dac_Valid(dac) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(Dac_ChValid(channel) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(enable <= 1U, SPL_ERR_PARAM);
    sh = Dac_Shift(channel);
    if (enable != 0U)
    {
        SPL_REQUIRE((dac->CR & (Dac_Sh(DAC_CR_DMAEN1, sh))) != 0U, SPL_ERR_STATE);
        dac->SR = Dac_Sh(DAC_SR_DMAUDR1, sh);
        Dac_CrModify(dac, 0U, Dac_Sh(DAC_CR_DMAUDRIE1, sh));
    }
    else
    {
        Dac_CrModify(dac, Dac_Sh(DAC_CR_DMAUDRIE1, sh), 0U);
    }
    return SPL_OK;
}

SPL_Status DAC_WaveReset(DAC_TypeDef *dac, uint32_t channel)
{
    uint32_t sh;

    SPL_REQUIRE(Dac_Valid(dac) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(Dac_ChValid(channel) != 0U, SPL_ERR_PARAM);
    sh = Dac_Shift(channel);
    SPL_REQUIRE((dac->CR & (Dac_Sh(DAC_CR_CEN1, sh))) == 0U, SPL_ERR_STATE);
    Dac_CrModify(dac, Dac_Sh(DAC_CR_WAVE1_Msk, sh), 0U);
    return SPL_OK;
}

SPL_Status DAC_CalibrationBegin(DAC_TypeDef *dac, uint32_t channel)
{
    uint32_t sh;

    SPL_REQUIRE(Dac_Valid(dac) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(Dac_ChValid(channel) != 0U, SPL_ERR_PARAM);
    sh = Dac_Shift(channel);
    SPL_REQUIRE((dac->CR & (Dac_Sh(DAC_CR_EN1, sh))) == 0U, SPL_ERR_STATE);
    SPL_REQUIRE(((dac->MCR >> sh) & DAC_MCR_MODE1_Msk) <= DAC_MODE_EXT_INT_BUFFERED, SPL_ERR_STATE);
    Dac_CrModify(dac, 0U, Dac_Sh(DAC_CR_CEN1, sh));
    return SPL_OK;
}

SPL_Status DAC_SetTrim(DAC_TypeDef *dac, uint32_t channel, uint32_t trim)
{
    uint32_t sh;

    SPL_REQUIRE(Dac_Valid(dac) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(Dac_ChValid(channel) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(trim <= 31U, SPL_ERR_PARAM);
    sh = Dac_Shift(channel);
    SPL_REQUIRE((dac->CR & (Dac_Sh(DAC_CR_EN1, sh))) == 0U, SPL_ERR_STATE);
    dac->CCR = (dac->CCR & ~(DAC_CCR_OTRIM1_Msk << sh)) | (trim << sh);
    return SPL_OK;
}

SPL_Status DAC_CalibrationFlag(DAC_TypeDef *dac, uint32_t channel, uint32_t *flag)
{
    uint32_t sh;

    SPL_REQUIRE(Dac_Valid(dac) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(Dac_ChValid(channel) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(flag != NULL, SPL_ERR_PARAM);
    sh = Dac_Shift(channel);
    SPL_REQUIRE((dac->CR & (Dac_Sh(DAC_CR_CEN1, sh))) != 0U, SPL_ERR_STATE);
    *flag = (((dac->SR >> sh) & DAC_SR_CAL_FLAG1) != 0U) ? 1U : 0U;
    return SPL_OK;
}

SPL_Status DAC_CalibrationEnd(DAC_TypeDef *dac, uint32_t channel)
{
    SPL_REQUIRE(Dac_Valid(dac) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(Dac_ChValid(channel) != 0U, SPL_ERR_PARAM);
    Dac_CrModify(dac, Dac_Sh(DAC_CR_CEN1, Dac_Shift(channel)), 0U);
    return SPL_OK;
}

SPL_Status DAC_GetTrim(DAC_TypeDef *dac, uint32_t channel, uint32_t *trim)
{
    SPL_REQUIRE(Dac_Valid(dac) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(Dac_ChValid(channel) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(trim != NULL, SPL_ERR_PARAM);
    *trim = (dac->CCR >> Dac_Shift(channel)) & DAC_CCR_OTRIM1_Msk;
    return SPL_OK;
}
