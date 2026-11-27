/* VREFBUF driver, v0.7d (Docs/v0.7_VREFBUF_CONTRACT.md). One instance. No static state, no waits. Classes (METHOD 1.12):
 * argument checks and the STATE checks on software bits (ENVR, HIZ) are SPL_REQUIRE (FULL only); UNSUPPORTED and the answers
 * that report hardware state (VRR, a reserved VRS code) are plain returns. CSR is stored as (CSR & VRS) | ENVR / HIZ bits:
 * VRR is read only and never written back. */
#define SPL_LIBRARY_BUILD 1
#include <stddef.h>
#include "stm32h7_vrefbuf.h"

#define VREFBUF_SCALE_MAX 3U
#define VREFBUF_MODE_MAX 3U
#define VREFBUF_TRIM_MASK 0x3FU

/* ENVR / HIZ of a CSR word as a VREFBUF_MODE_* code. */
static uint32_t Vrefbuf_ModeCode(uint32_t csr)
{
    uint32_t envr = ((csr & VREFBUF_CSR_ENVR) != 0U) ? 1U : 0U;
    uint32_t hiz = ((csr & VREFBUF_CSR_HIZ) != 0U) ? 1U : 0U;
    uint32_t mode;

    if (envr != 0U)
    {
        mode = (hiz != 0U) ? VREFBUF_MODE_HOLD : VREFBUF_MODE_INTERNAL;
    }
    else
    {
        mode = (hiz != 0U) ? VREFBUF_MODE_EXTERNAL : VREFBUF_MODE_OFF_PULLDOWN;
    }
    return mode;
}

SPL_Status VREFBUF_SetScale(uint32_t scale)
{
    SPL_REQUIRE(scale <= VREFBUF_SCALE_MAX, SPL_ERR_PARAM);
    SPL_REQUIRE((VREFBUF->CSR & VREFBUF_CSR_ENVR) == 0U, SPL_ERR_STATE);
    VREFBUF->CSR = (VREFBUF->CSR & (VREFBUF_CSR_ENVR | VREFBUF_CSR_HIZ)) | (scale << VREFBUF_CSR_VRS_Pos);
    return SPL_OK;
}

SPL_Status VREFBUF_SetMode(uint32_t mode)
{
    uint32_t bits;

    SPL_REQUIRE(mode <= VREFBUF_MODE_MAX, SPL_ERR_PARAM);
    if (mode == VREFBUF_MODE_HOLD)
    {
        return SPL_ERR_UNSUPPORTED;
    }
    SPL_REQUIRE((mode != VREFBUF_MODE_INTERNAL) || (Vrefbuf_ModeCode(VREFBUF->CSR) != VREFBUF_MODE_HOLD), SPL_ERR_STATE);
    if (mode == VREFBUF_MODE_INTERNAL)
    {
        bits = VREFBUF_CSR_ENVR;
    }
    else if (mode == VREFBUF_MODE_EXTERNAL)
    {
        bits = VREFBUF_CSR_HIZ;
    }
    else
    {
        bits = 0U; /* OFF_PULLDOWN */
    }
    VREFBUF->CSR = (VREFBUF->CSR & VREFBUF_CSR_VRS_Msk) | bits;
    return SPL_OK;
}

SPL_Status VREFBUF_ReadyStatus(void)
{
    uint32_t csr = VREFBUF->CSR;

    if (Vrefbuf_ModeCode(csr) != VREFBUF_MODE_INTERNAL)
    {
        return SPL_ERR_STATE;
    }
    return ((csr & VREFBUF_CSR_VRR) != 0U) ? SPL_OK : SPL_BUSY;
}

SPL_Status VREFBUF_GetTrim(uint32_t *trim)
{
    SPL_REQUIRE(trim != NULL, SPL_ERR_PARAM);
    *trim = VREFBUF->CCR & VREFBUF_TRIM_MASK;
    return SPL_OK;
}

SPL_Status VREFBUF_GetScale(uint32_t *scale)
{
    uint32_t vrs;

    SPL_REQUIRE(scale != NULL, SPL_ERR_PARAM);
    vrs = (VREFBUF->CSR & VREFBUF_CSR_VRS_Msk) >> VREFBUF_CSR_VRS_Pos;
    if (vrs > VREFBUF_SCALE_MAX)
    {
        return SPL_ERR_HW;
    }
    *scale = vrs;
    return SPL_OK;
}

SPL_Status VREFBUF_GetMode(uint32_t *mode)
{
    SPL_REQUIRE(mode != NULL, SPL_ERR_PARAM);
    *mode = Vrefbuf_ModeCode(VREFBUF->CSR);
    return SPL_OK;
}
