/* OPAMP driver, v0.7e (Docs/v0.7_OPAMP_CONTRACT.md). OPAMP1 / OPAMP2. No static state, no waits. Classes (METHOD 1.12):
 * argument checks and the "wrong state" checks on software-written bits (OPAEN, CALON) are SPL_REQUIRE (FULL only). CSR is
 * read-modify-write; TSTREF, FORCE_VP and the reserved bits are never written; OTR / HSOTR keep their reserved bits. */
#define SPL_LIBRARY_BUILD 1
#include <stddef.h>
#include "stm32h7_opamp.h"

#define OPAMP_CFG_MASK (OPAMP_CSR_VPSEL_Msk | OPAMP_CSR_VMSEL_Msk | OPAMP_CSR_PGGAIN_Msk | OPAMP_CSR_OPAHSM_Msk)
#define OPAMP_TRIM_MAX 31U
#define OPAMP_CALSEL_N 3U
#define OPAMP_CALSEL_P 1U
#define OPAMP_P_POS 8U
#define OPAMP_FIELD_MASK 0x1FU

static uint32_t Opamp_Valid(const OPAMP_TypeDef *opamp)
{
    return ((opamp == OPAMP1) || (opamp == OPAMP2)) ? 1U : 0U;
}

/* OTR (normal mode) or HSOTR (high speed). */
static volatile uint32_t *Opamp_TrimReg(OPAMP_TypeDef *opamp, uint32_t hs)
{
    return (hs != 0U) ? &opamp->HSOTR : &opamp->OTR;
}

static void Opamp_CsrModify(OPAMP_TypeDef *opamp, uint32_t clear, uint32_t set)
{
    opamp->CSR = (opamp->CSR & ~clear) | set;
}

SPL_Status OPAMP_Config(OPAMP_TypeDef *opamp, const OPAMP_ConfigTypeDef *config)
{
    uint32_t csr;

    SPL_REQUIRE(Opamp_Valid(opamp) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(config != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE((config->vm_sel <= 3U) && (config->vp_sel <= 1U), SPL_ERR_PARAM);
    SPL_REQUIRE((config->pga_gain <= 15U) && (config->high_speed <= 1U), SPL_ERR_PARAM);
    SPL_REQUIRE((config->pga_gain == 0U) || (config->vm_sel == OPAMP_VM_PGA), SPL_ERR_PARAM);
    SPL_REQUIRE((opamp->CSR & (OPAMP_CSR_OPAMPxEN | OPAMP_CSR_CALON)) == 0U, SPL_ERR_STATE);
    csr = ((uint32_t)config->vp_sel << OPAMP_CSR_VPSEL_Pos) | ((uint32_t)config->vm_sel << OPAMP_CSR_VMSEL_Pos) |
          ((uint32_t)config->pga_gain << OPAMP_CSR_PGGAIN_Pos) | ((uint32_t)config->high_speed << OPAMP_CSR_OPAHSM_Pos);
    Opamp_CsrModify(opamp, OPAMP_CFG_MASK, csr);
    return SPL_OK;
}

SPL_Status OPAMP_Enable(OPAMP_TypeDef *opamp)
{
    SPL_REQUIRE(Opamp_Valid(opamp) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE((opamp->CSR & OPAMP_CSR_CALON) == 0U, SPL_ERR_STATE);
    Opamp_CsrModify(opamp, 0U, OPAMP_CSR_OPAMPxEN);
    return SPL_OK;
}

SPL_Status OPAMP_Disable(OPAMP_TypeDef *opamp)
{
    SPL_REQUIRE(Opamp_Valid(opamp) != 0U, SPL_ERR_PARAM);
    Opamp_CsrModify(opamp, OPAMP_CSR_OPAMPxEN, 0U);
    return SPL_OK;
}

SPL_Status OPAMP_SetUserTrim(OPAMP_TypeDef *opamp, uint32_t hs, uint32_t trim_p, uint32_t trim_n)
{
    volatile uint32_t *reg;
    uint32_t keep;

    SPL_REQUIRE(Opamp_Valid(opamp) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(hs <= 1U, SPL_ERR_PARAM);
    SPL_REQUIRE((trim_p <= OPAMP_TRIM_MAX) && (trim_n <= OPAMP_TRIM_MAX), SPL_ERR_PARAM);
    SPL_REQUIRE((opamp->CSR & OPAMP_CSR_CALON) == 0U, SPL_ERR_STATE);
    reg = Opamp_TrimReg(opamp, hs);
    keep = *reg & ~((OPAMP_FIELD_MASK << OPAMP_P_POS) | OPAMP_FIELD_MASK);
    *reg = keep | (trim_p << OPAMP_P_POS) | trim_n;
    Opamp_CsrModify(opamp, 0U, OPAMP_CSR_USERTRIM);
    return SPL_OK;
}

SPL_Status OPAMP_GetTrim(OPAMP_TypeDef *opamp, uint32_t hs, uint32_t *trim_p, uint32_t *trim_n)
{
    uint32_t word;

    SPL_REQUIRE(Opamp_Valid(opamp) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(hs <= 1U, SPL_ERR_PARAM);
    SPL_REQUIRE((trim_p != NULL) && (trim_n != NULL), SPL_ERR_PARAM);
    word = *Opamp_TrimReg(opamp, hs);
    *trim_p = (word >> OPAMP_P_POS) & OPAMP_FIELD_MASK;
    *trim_n = word & OPAMP_FIELD_MASK;
    return SPL_OK;
}

SPL_Status OPAMP_UseFactoryTrim(OPAMP_TypeDef *opamp)
{
    SPL_REQUIRE(Opamp_Valid(opamp) != 0U, SPL_ERR_PARAM);
    Opamp_CsrModify(opamp, OPAMP_CSR_USERTRIM, 0U);
    return SPL_OK;
}

SPL_Status OPAMP_CalibrationEnter(OPAMP_TypeDef *opamp, uint32_t pair)
{
    uint32_t calsel;

    SPL_REQUIRE(Opamp_Valid(opamp) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(pair <= OPAMP_PAIR_P, SPL_ERR_PARAM);
    SPL_REQUIRE((opamp->CSR & (OPAMP_CSR_OPAMPxEN | OPAMP_CSR_CALON)) == OPAMP_CSR_OPAMPxEN, SPL_ERR_STATE);
    calsel = (pair == OPAMP_PAIR_N) ? OPAMP_CALSEL_N : OPAMP_CALSEL_P;
    Opamp_CsrModify(opamp, OPAMP_CSR_CALSEL_Msk, (calsel << OPAMP_CSR_CALSEL_Pos) | OPAMP_CSR_USERTRIM);
    Opamp_CsrModify(opamp, 0U, OPAMP_CSR_CALON);
    return SPL_OK;
}

SPL_Status OPAMP_CalibrationSelect(OPAMP_TypeDef *opamp, uint32_t pair)
{
    uint32_t calsel;

    SPL_REQUIRE(Opamp_Valid(opamp) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(pair <= OPAMP_PAIR_P, SPL_ERR_PARAM);
    SPL_REQUIRE((opamp->CSR & OPAMP_CSR_CALON) != 0U, SPL_ERR_STATE);
    calsel = (pair == OPAMP_PAIR_N) ? OPAMP_CALSEL_N : OPAMP_CALSEL_P;
    Opamp_CsrModify(opamp, OPAMP_CSR_CALSEL_Msk, calsel << OPAMP_CSR_CALSEL_Pos);
    return SPL_OK;
}

SPL_Status OPAMP_CalibrationSetTrim(OPAMP_TypeDef *opamp, uint32_t pair, uint32_t trim)
{
    volatile uint32_t *reg;
    uint32_t shift;

    SPL_REQUIRE(Opamp_Valid(opamp) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE((pair <= OPAMP_PAIR_P) && (trim <= OPAMP_TRIM_MAX), SPL_ERR_PARAM);
    SPL_REQUIRE((opamp->CSR & OPAMP_CSR_CALON) != 0U, SPL_ERR_STATE);
    reg = Opamp_TrimReg(opamp, (opamp->CSR & OPAMP_CSR_OPAHSM) >> OPAMP_CSR_OPAHSM_Pos);
    shift = (pair == OPAMP_PAIR_P) ? OPAMP_P_POS : 0U;
    *reg = (*reg & ~(OPAMP_FIELD_MASK << shift)) | (trim << shift);
    return SPL_OK;
}

SPL_Status OPAMP_CalibrationOutput(OPAMP_TypeDef *opamp, uint32_t *calout)
{
    SPL_REQUIRE(Opamp_Valid(opamp) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(calout != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE((opamp->CSR & OPAMP_CSR_CALON) != 0U, SPL_ERR_STATE);
    *calout = ((opamp->CSR & OPAMP_CSR_CALOUT) != 0U) ? 1U : 0U;
    return SPL_OK;
}

SPL_Status OPAMP_CalibrationExit(OPAMP_TypeDef *opamp)
{
    SPL_REQUIRE(Opamp_Valid(opamp) != 0U, SPL_ERR_PARAM);
    Opamp_CsrModify(opamp, OPAMP_CSR_CALON, 0U);
    return SPL_OK;
}
