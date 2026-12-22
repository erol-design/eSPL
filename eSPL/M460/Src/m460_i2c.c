/* I2C master driver, see Inc/m460_i2c.h and Docs/v0.1_I2C_CONTRACT.md. */
#define SPL_LIBRARY_BUILD 1
#include "m460_i2c.h"
#include "m460_priv.h"

#define I2C_DIVIDER_MIN 4U /* TRM I2C_CLKDIV note */
#define I2C_DIVIDER_MAX 1023U
#define I2C_FILTER_BASE 3U /* filter width: 3 + filter PCLK clocks */
#define I2C_PENDING (I2C_CTL0_STA_Msk | I2C_CTL0_STO_Msk | I2C_CTL0_SI_Msk)
#define I2C_KEPT (I2C_CTL0_I2CEN_Msk | I2C_CTL0_INTEN_Msk)
/* Controller off, its write-1-to-clear flags cleared. */
#define I2C_OFF (I2C_CTL0_SI_Msk | I2C_CTL0_SARCIF_Msk | I2C_CTL0_DPCIF_Msk)

/* I2C_STATUS0 codes, master (TRM 6.30.5). */
#define I2C_CODE_BUS_ERROR 0x00U
#define I2C_CODE_START 0x08U
#define I2C_CODE_RESTART 0x10U
#define I2C_CODE_WRITE_ACK 0x18U
#define I2C_CODE_WRITE_NACK 0x20U
#define I2C_CODE_TX_ACK 0x28U
#define I2C_CODE_TX_NACK 0x30U
#define I2C_CODE_ARBITRATION 0x38U
#define I2C_CODE_READ_ACK 0x40U
#define I2C_CODE_READ_NACK 0x48U
#define I2C_CODE_RX_ACK 0x50U
#define I2C_CODE_RX_NACK 0x58U
#define I2C_CODE_OUT_OF_PHASE 0x100U /* not a chip code (8 bits): event that does not fit */

/* SPL_OK; PARAM: not an I2C instance; STATE: its module clock is off. */
static SPL_Status I2C_Check(const I2C_T *i2c)
{
    uint32_t enabled;

    if (i2c == I2C0)
    {
        enabled = CLK->APBCLK0 & CLK_APBCLK0_I2C0CKEN_Msk;
    }
    else if (i2c == I2C1)
    {
        enabled = CLK->APBCLK0 & CLK_APBCLK0_I2C1CKEN_Msk;
    }
    else if (i2c == I2C2)
    {
        enabled = CLK->APBCLK0 & CLK_APBCLK0_I2C2CKEN_Msk;
    }
    else if (i2c == I2C3)
    {
        enabled = CLK->APBCLK0 & CLK_APBCLK0_I2C3CKEN_Msk;
    }
    else if (i2c == I2C4)
    {
        enabled = CLK->APBCLK1 & CLK_APBCLK1_I2C4CKEN_Msk;
    }
    else
    {
        return SPL_ERR_PARAM;
    }
    return (enabled != 0U) ? SPL_OK : SPL_ERR_STATE;
}

/* Divider for a bus clock at or below busHz, 0 when the chip cannot make it. */
static uint32_t I2C_Divider(uint32_t clockHz, uint32_t busHz)
{
    uint32_t divider;

    if ((clockHz == 0U) || (busHz == 0U) || (busHz > I2C_BUS_HZ_MAX))
    {
        return 0U;
    }
    divider = (clockHz - 1U) / (4U * busHz); /* = rounded up quotient - 1 */
    if ((divider < I2C_DIVIDER_MIN) || (divider > I2C_DIVIDER_MAX))
    {
        divider = 0U;
    }
    return divider;
}

SPL_Status I2C_StructInit(I2C_InitTypeDef *cfg)
{
    SPL_REQUIRE(cfg != NULL, SPL_ERR_PARAM);
    cfg->clockHz = 0U;
    cfg->busHz = 100000U;
    cfg->filter = 0U;
    cfg->interrupt = 0U;
    return SPL_OK;
}

SPL_Status I2C_Init(I2C_T *i2c, const I2C_InitTypeDef *cfg)
{
    uint32_t divider;
    uint32_t control;

    M460_REQUIRE_OK(I2C_Check(i2c));
    SPL_REQUIRE(cfg != NULL, SPL_ERR_PARAM);
    divider = I2C_Divider(cfg->clockHz, cfg->busHz);
    if ((divider == 0U) || (cfg->filter > I2C_FILTER_MAX) || (cfg->interrupt > 1U) ||
        ((cfg->filter + I2C_FILTER_BASE) >= (2U * (divider + 1U))))
    {
        return SPL_ERR_PARAM; /* bus clock above the request, SCL filtered away, or another field */
    }
    divider |= cfg->filter << I2C_CLKDIV_NFCNT_Pos;
    control = I2C_CTL0_I2CEN_Msk | (cfg->interrupt << I2C_CTL0_INTEN_Pos);
    i2c->CTL0 = I2C_OFF;
    i2c->CLKDIV = divider;
    i2c->TOCTL = I2C_TOCTL_TOIF_Msk; /* time-out counter off, its flag cleared */
    i2c->CTL1 = 0U;
    i2c->TMCTL = 0U;
    i2c->BUSCTL = 0U;
    i2c->BUSTCTL = 0U;
    i2c->WKCTL = 0U;
    i2c->WKSTS =
        I2C_WKSTS_WKAKDONE_Msk | I2C_WKSTS_WKIF_Msk; /* write-1-to-clear (TRM: WKCTL note) */
    i2c->ADDR0 = 0U;                                 /* no slave address, no general call */
    i2c->ADDR1 = 0U;
    i2c->ADDR2 = 0U;
    i2c->ADDR3 = 0U;
    i2c->ADDRMSK0 = 0U;
    i2c->ADDRMSK1 = 0U;
    i2c->ADDRMSK2 = 0U;
    i2c->ADDRMSK3 = 0U;
    if ((i2c->CTL0 != 0U) || (i2c->CLKDIV != divider) || (i2c->TOCTL != 0U))
    {
        return SPL_ERR_HW; /* an old event still pending, or a wrong bus clock */
    }
    i2c->CTL0 = control;
    if (i2c->CTL0 != control)
    {
        i2c->CTL0 = I2C_OFF;
        return SPL_ERR_HW;
    }
    return SPL_OK;
}

SPL_Status I2C_Disable(I2C_T *i2c)
{
    M460_REQUIRE_OK(I2C_Check(i2c));
    if (((i2c->CTL0 & I2C_PENDING) | (i2c->STATUS1 & I2C_STATUS1_ONBUSY_Msk)) != 0U)
    {
        return SPL_BUSY; /* also inside a byte: the bus would stay occupied without a STOP */
    }
    i2c->CTL0 = 0U;
    return SPL_OK;
}

SPL_Status I2C_IsBusy(I2C_T *i2c, uint8_t *busy)
{
    M460_REQUIRE_OK(I2C_Check(i2c));
    SPL_REQUIRE(busy != NULL, SPL_ERR_PARAM);
    *busy = (((i2c->CTL0 & I2C_PENDING) | (i2c->STATUS1 & I2C_STATUS1_ONBUSY_Msk)) != 0U) ? 1U : 0U;
    return SPL_OK;
}

SPL_Status I2C_MasterStart(I2C_T *i2c, I2C_TransferTypeDef *transfer)
{
    uint32_t control;

    M460_REQUIRE_OK(I2C_Check(i2c));
    SPL_REQUIRE(transfer != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE((transfer->txLength == 0U) || (transfer->tx != NULL), SPL_ERR_PARAM);
    SPL_REQUIRE((transfer->rxLength == 0U) || (transfer->rx != NULL), SPL_ERR_PARAM);
    if ((transfer->address < I2C_ADDRESS_MIN) || (transfer->address > I2C_ADDRESS_MAX))
    {
        return SPL_ERR_PARAM; /* reserved, or the shifted notation: another slave would answer */
    }
    control = i2c->CTL0;
    if ((control & I2C_CTL0_I2CEN_Msk) == 0U)
    {
        return SPL_ERR_STATE; /* the START would never come */
    }
    if (((control & I2C_PENDING) | (i2c->STATUS1 & I2C_STATUS1_ONBUSY_Msk)) != 0U)
    {
        return SPL_BUSY; /* own transfer or another master */
    }
    transfer->txDone = 0U;
    transfer->rxDone = 0U;
    transfer->result = I2C_RESULT_RUNNING;
    __DMB(); /* the interrupt handler must see the new transfer */
    i2c->CTL0 = (control & I2C_KEPT) | I2C_CTL0_STA_Msk;
    return SPL_OK;
}

/* Answer of the driver to the pending event: bits for I2C_CTL0 besides SI. Sets result. */
static uint32_t I2C_Serve(I2C_T *i2c, I2C_TransferTypeDef *t)
{
    uint32_t code = i2c->STATUS0;
    uint32_t left = t->rxLength - t->rxDone; /* rxDone <= rxLength always */
    uint32_t result = I2C_RESULT_RUNNING;
    uint32_t bits = 0U;
    uint32_t readPhase = (t->txDone == t->txLength) ? 1U : 0U;
    uint32_t readOnly = ((t->txLength == 0U) && (t->rxLength != 0U)) ? 1U : 0U;

    if ((readOnly != 0U) && ((code == I2C_CODE_WRITE_ACK) || (code == I2C_CODE_TX_ACK)))
    {
        code = I2C_CODE_OUT_OF_PHASE; /* the address went out with the read bit */
    }
    if ((readPhase == 0U) &&
        ((code == I2C_CODE_READ_ACK) || (code == I2C_CODE_RX_ACK) || (code == I2C_CODE_RX_NACK)))
    {
        code = I2C_CODE_OUT_OF_PHASE; /* bytes of the write part are still to go */
    }
    if ((code == I2C_CODE_TX_ACK) && (t->txDone < t->txLength))
    {
        t->txDone++;
    }
    switch (code)
    {
    case I2C_CODE_START:
        i2c->DAT = (t->address << 1) | (((t->txLength == 0U) && (t->rxLength != 0U)) ? 1U : 0U);
        break;
    case I2C_CODE_RESTART:
        i2c->DAT = (t->address << 1) | 1U;
        break;
    case I2C_CODE_WRITE_ACK:
    case I2C_CODE_TX_ACK:
        if (t->txDone < t->txLength)
        {
            i2c->DAT = t->tx[t->txDone];
        }
        else if (left != 0U)
        {
            bits = I2C_CTL0_STA_Msk; /* repeated START, the bus is not given up */
        }
        else
        {
            result = I2C_RESULT_DONE;
        }
        break;
    case I2C_CODE_READ_ACK:
        bits = (left > 1U) ? I2C_CTL0_AA_Msk : 0U; /* the only byte is not acknowledged */
        break;
    case I2C_CODE_RX_ACK:
    case I2C_CODE_RX_NACK:
        if ((left == 0U) || ((left == 1U) != (code == I2C_CODE_RX_NACK)))
        {
            result = I2C_RESULT_UNEXPECTED; /* would pass the end of rx */
        }
        else
        {
            t->rx[t->rxDone] = (uint8_t)i2c->DAT;
            __DMB(); /* the byte is in memory before the count and the result tell of it */
            t->rxDone++;
            bits = (left > 2U) ? I2C_CTL0_AA_Msk : 0U; /* last byte: no acknowledge */
            result = (left == 1U) ? I2C_RESULT_DONE : I2C_RESULT_RUNNING;
        }
        break;
    case I2C_CODE_WRITE_NACK:
    case I2C_CODE_READ_NACK:
        result = I2C_RESULT_NACK_ADDRESS;
        break;
    case I2C_CODE_TX_NACK:
        result = I2C_RESULT_NACK_DATA;
        break;
    case I2C_CODE_ARBITRATION:
        result = I2C_RESULT_ARBITRATION;
        break;
    case I2C_CODE_BUS_ERROR:
        result = I2C_RESULT_BUS_ERROR;
        break;
    default:
        result = I2C_RESULT_UNEXPECTED;
        break;
    }
    if ((result != I2C_RESULT_RUNNING) && (result != I2C_RESULT_ARBITRATION))
    {
        bits = I2C_CTL0_STO_Msk;
    }
    t->result = result;
    return bits;
}

SPL_Status I2C_MasterStep(I2C_T *i2c, I2C_TransferTypeDef *transfer)
{
    uint32_t control;
    uint32_t bits;

    M460_REQUIRE_OK(I2C_Check(i2c));
    SPL_REQUIRE(transfer != NULL, SPL_ERR_PARAM);
    control = i2c->CTL0;
    if (transfer->result == I2C_RESULT_RUNNING)
    {
        if ((control & I2C_CTL0_I2CEN_Msk) == 0U)
        {
            return SPL_ERR_STATE; /* I2C_Init failed or I2C_Disable: no event will come */
        }
        if ((control & I2C_CTL0_SI_Msk) == 0U)
        {
            return SPL_BUSY; /* no event */
        }
        bits = I2C_Serve(i2c, transfer);
        i2c->CTL0 = (control & I2C_KEPT) | I2C_CTL0_SI_Msk | bits; /* clears SI, next action */
        if (transfer->result == I2C_RESULT_BUS_ERROR)
        {
            /* TRM 6.30.5: no STOP is recognised now, STO is taken back to release the bus */
            i2c->CTL0 = (control & I2C_KEPT) | I2C_CTL0_SI_Msk;
        }
        (void)i2c->CTL0; /* read-back: the clear has reached the register (METHOD 1.7) */
        if (transfer->result == I2C_RESULT_RUNNING)
        {
            return SPL_BUSY;
        }
    }
    else if ((control & I2C_CTL0_SI_Msk) != 0U)
    {
        /* event after the end, such as an arbitration lost at the STOP: cleared, the bus released,
         * else the interrupt comes again at once */
        if (i2c->STATUS0 == I2C_CODE_BUS_ERROR)
        {
            i2c->CTL0 = (control & I2C_KEPT) | I2C_CTL0_SI_Msk | I2C_CTL0_STO_Msk; /* as above */
        }
        i2c->CTL0 = (control & I2C_KEPT) | I2C_CTL0_SI_Msk;
        (void)i2c->CTL0;
    }
    else
    {
        /* finished, nothing waits */
    }
    return (transfer->result == I2C_RESULT_DONE) ? SPL_OK : SPL_ERR_HW;
}
