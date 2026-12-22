/* Programmable serial I/O driver, see Inc/m460_psio.h and Docs/v0.1_PSIO_CONTRACT.md. */
#define SPL_LIBRARY_BUILD 1
#include "m460_psio.h"
#include "m460_priv.h"

/* SCCTL: slots and repetition. START, STOP and IDLE act when written as 1 and are never kept. */
#define PSIO_SEQUENCE                                                                              \
    (PSIO_SCCT_SCCTL_INISLOT_Msk | PSIO_SCCT_SCCTL_ENDSLOT_Msk | PSIO_SCCT_SCCTL_SPLCNT_Msk |      \
     PSIO_SCCT_SCCTL_REPEAT_Msk)
#define PSIO_TICKS_MAX 15U
#define PSIO_TRANSFER_ERRORS 0xAU /* overflow and underflow in the four status bits of a pin */
#define PSIO_SLOT_EVENT_FIELD 0x30FU

/* Pure. */
static SPL_Status PSIO_Check(const PSIO_T *psio)
{
    if (psio == PSIO)
    {
        return ((CLK->APBCLK1 & CLK_APBCLK1_PSIOCKEN_Msk) != 0U) ? SPL_OK : SPL_ERR_STATE;
    }
    return SPL_ERR_PARAM;
}

/* OK: the settings of the controller and its pins may change. Pure. */
static SPL_Status PSIO_Resting(const PSIO_T *psio, uint32_t controller)
{
    uint32_t control = psio->SCCT[controller].SCCTL;

    if ((control & PSIO_SCCT_SCCTL_BUSY_Msk) != 0U)
    {
        return SPL_BUSY;
    }
    return ((control & PSIO_SCCT_SCCTL_TRIGSRC_Msk) != 0U) ? SPL_ERR_STATE : SPL_OK;
}

static uint32_t PSIO_PinInUse(const PSIO_T *psio, uint32_t pin)
{
    return ((psio->GNCT[pin].GENCTL & PSIO_GNCT_GENCTL_PINEN_Msk) != 0U) ? 1U : 0U;
}

/* OK also for a pin that follows no controller yet. Pure. */
static SPL_Status PSIO_PinResting(const PSIO_T *psio, uint32_t pin)
{
    uint32_t control = psio->GNCT[pin].GENCTL;

    if ((control & PSIO_GNCT_GENCTL_PINEN_Msk) == 0U)
    {
        return SPL_OK;
    }
    return PSIO_Resting(psio, (control & PSIO_GNCT_GENCTL_SCSEL_Msk) >> PSIO_GNCT_GENCTL_SCSEL_Pos);
}

SPL_Status PSIO_SequenceStructInit(PSIO_SequenceTypeDef *cfg)
{
    uint32_t n;

    SPL_REQUIRE(cfg != NULL, SPL_ERR_PARAM);
    cfg->ticks[0] = 1U;
    for (n = 1U; n < PSIO_SLOT_COUNT; n++)
    {
        cfg->ticks[n] = 0U;
    }
    cfg->repeat = 0U;
    cfg->firstSlot = 0U;
    cfg->lastSlot = 0U;
    cfg->cyclic = 0U;
    return SPL_OK;
}

SPL_Status PSIO_PinStructInit(PSIO_PinTypeDef *cfg)
{
    uint32_t n;

    SPL_REQUIRE(cfg != NULL, SPL_ERR_PARAM);
    cfg->controller = 0U;
    cfg->mode = PSIO_IO_INPUT;
    cfg->initial = PSIO_REST_LOW;
    cfg->interval = PSIO_REST_LOW;
    for (n = 0U; n < PSIO_SLOT_COUNT; n++)
    {
        cfg->action[n] = PSIO_ACTION_NONE;
    }
    for (n = 0U; n < 2U; n++)
    {
        cfg->switchSlot[n] = PSIO_SLOT_NONE;
        cfg->switchMode[n] = PSIO_IO_INPUT;
    }
    cfg->outWidth = 8U;
    cfg->outDepth = 1U;
    cfg->inWidth = 8U;
    cfg->inDepth = 1U;
    cfg->msbFirst = 0U;
    return SPL_OK;
}

/* Number of used slots, 0: a length or the order is wrong. */
static uint32_t PSIO_UsedSlots(const PSIO_SequenceTypeDef *cfg)
{
    uint32_t used = 0U;
    uint32_t n;

    for (n = 0U; n < PSIO_SLOT_COUNT; n++)
    {
        if (cfg->ticks[n] > PSIO_TICKS_MAX)
        {
            return 0U;
        }
        if (cfg->ticks[n] != 0U)
        {
            if (used != n)
            {
                return 0U; /* the chip ends at the first slot of length 0 */
            }
            used++;
        }
    }
    return used;
}

SPL_Status PSIO_SequenceConfig(PSIO_T *psio, uint32_t controller, const PSIO_SequenceTypeDef *cfg)
{
    SPL_Status status;
    uint32_t used;
    uint32_t slots = 0U;
    uint32_t control;
    uint32_t n;

    M460_REQUIRE_OK(PSIO_Check(psio));
    SPL_REQUIRE(cfg != NULL, SPL_ERR_PARAM);
    used = PSIO_UsedSlots(cfg);
    if ((controller >= PSIO_CONTROLLER_COUNT) || (used == 0U) ||
        (cfg->repeat > PSIO_REPEAT_ENDLESS) || (cfg->cyclic > 1U) ||
        ((cfg->repeat != 0U) && ((cfg->firstSlot > cfg->lastSlot) || (cfg->lastSlot >= used))))
    {
        return SPL_ERR_PARAM;
    }
    status = PSIO_Resting(psio, controller);
    if (status != SPL_OK)
    {
        return status;
    }
    control = (cfg->cyclic != 0U) ? PSIO_SCCT_SCCTL_REPEAT_Msk : 0U;
    if (cfg->repeat != 0U)
    {
        control |= cfg->repeat << PSIO_SCCT_SCCTL_SPLCNT_Pos;
        control |= (cfg->firstSlot + 1U) << PSIO_SCCT_SCCTL_INISLOT_Pos;
        control |= (cfg->lastSlot + 1U) << PSIO_SCCT_SCCTL_ENDSLOT_Pos;
    }
    for (n = 0U; n < PSIO_SLOT_COUNT; n++)
    {
        slots |= (uint32_t)cfg->ticks[n] << (4U * n);
    }
    psio->SCCT[controller].SCSLOT = slots;
    psio->SCCT[controller].SCCTL = control; /* IDLE stays: HW-060 */
    if ((psio->SCCT[controller].SCSLOT != slots) ||
        ((psio->SCCT[controller].SCCTL & PSIO_SEQUENCE) != control))
    {
        psio->SCCT[controller].SCSLOT = 0U; /* PSIO_StartSequence: STATE */
        return SPL_ERR_HW;
    }
    return SPL_OK;
}

/* 1: the pin can do the action in this mode (TRM 6.32.7, note of CKPTnACT). Open-drain and quasi
 * pins drive and read. */
static uint32_t PSIO_ActionFits(uint32_t action, uint32_t mode)
{
    uint32_t reads = (action >= PSIO_ACTION_RECEIVE) ? 1U : 0U;

    if (action == PSIO_ACTION_NONE)
    {
        return 1U;
    }
    return (((mode == PSIO_IO_INPUT) && (reads == 0U)) ||
            ((mode == PSIO_IO_PUSH_PULL) && (reads != 0U)))
               ? 0U
               : 1U;
}

static uint32_t PSIO_DataValid(uint32_t width, uint32_t depth)
{
    uint32_t most = 4U;

    if (width > 16U)
    {
        most = 1U;
    }
    else if (width > 8U)
    {
        most = 2U;
    }
    else
    {
        /* four words fit */
    }
    return ((width != 0U) && (width <= 32U) && (depth != 0U) && (depth <= most)) ? 1U : 0U;
}

static uint32_t PSIO_PinValid(const PSIO_PinTypeDef *cfg)
{
    uint32_t mode;
    uint32_t n;

    if ((cfg->controller >= PSIO_CONTROLLER_COUNT) || (cfg->mode > PSIO_IO_QUASI) ||
        (cfg->initial > PSIO_REST_TOGGLE) || (cfg->interval > PSIO_REST_TOGGLE) ||
        (cfg->msbFirst > 1U) || (PSIO_DataValid(cfg->outWidth, cfg->outDepth) == 0U) ||
        (PSIO_DataValid(cfg->inWidth, cfg->inDepth) == 0U))
    {
        return 0U;
    }
    for (n = 0U; n < PSIO_SLOT_COUNT; n++)
    {
        if (cfg->action[n] > PSIO_ACTION_SAMPLE_UPDATE)
        {
            return 0U;
        }
    }
    for (n = 0U; n < 2U; n++)
    {
        uint32_t slot = cfg->switchSlot[n];

        if ((slot > PSIO_SLOT_NONE) || (cfg->switchMode[n] > PSIO_IO_QUASI))
        {
            return 0U;
        }
        if ((slot != PSIO_SLOT_NONE) && (cfg->action[slot] == PSIO_ACTION_NONE))
        {
            return 0U; /* the check point would not be linked: the mode would never change */
        }
    }
    if ((cfg->switchSlot[0] != PSIO_SLOT_NONE) && (cfg->switchSlot[0] == cfg->switchSlot[1]))
    {
        return 0U; /* two modes for one slot */
    }
    mode = cfg->mode;
    for (n = 0U; n < PSIO_SLOT_COUNT; n++)
    {
        if (n == cfg->switchSlot[0])
        {
            mode = cfg->switchMode[0];
        }
        if (n == cfg->switchSlot[1])
        {
            mode = cfg->switchMode[1];
        }
        if (PSIO_ActionFits(cfg->action[n], mode) == 0U)
        {
            return 0U;
        }
    }
    return 1U;
}

SPL_Status PSIO_PinConfig(PSIO_T *psio, uint32_t pin, const PSIO_PinTypeDef *cfg)
{
    SPL_Status status;
    uint32_t general;
    uint32_t format;
    uint32_t points = 0U;
    uint32_t actions = 0U;
    uint32_t n;

    M460_REQUIRE_OK(PSIO_Check(psio));
    SPL_REQUIRE(cfg != NULL, SPL_ERR_PARAM);
    if ((pin >= PSIO_PIN_COUNT) || (PSIO_PinValid(cfg) == 0U))
    {
        return SPL_ERR_PARAM;
    }
    status = PSIO_PinResting(psio, pin);
    if (status == SPL_OK)
    {
        status = PSIO_Resting(psio, cfg->controller);
    }
    if (status != SPL_OK)
    {
        return status;
    }
    /* check point n belongs to slot n */
    for (n = 0U; n < PSIO_SLOT_COUNT; n++)
    {
        if (cfg->action[n] != PSIO_ACTION_NONE)
        {
            points |= (n + 1U) << (4U * n);
            actions |= ((uint32_t)cfg->action[n] - 1U) << (4U * n);
        }
    }
    format = (cfg->outWidth - 1U) << PSIO_GNCT_DATCTL_OUTDATWD_Pos;
    format |= (cfg->inWidth - 1U) << PSIO_GNCT_DATCTL_INDATWD_Pos;
    format |= (cfg->outDepth - 1U) << PSIO_GNCT_DATCTL_OUTDEPTH_Pos;
    format |= (cfg->inDepth - 1U) << PSIO_GNCT_DATCTL_INDEPTH_Pos;
    format |= cfg->msbFirst << PSIO_GNCT_DATCTL_ORDER_Pos;
    general = PSIO_GNCT_GENCTL_PINEN_Msk | (cfg->controller << PSIO_GNCT_GENCTL_SCSEL_Pos);
    general |= cfg->mode << PSIO_GNCT_GENCTL_IOMODE_Pos;
    general |= cfg->initial << PSIO_GNCT_GENCTL_INITIAL_Pos;
    general |= cfg->interval << PSIO_GNCT_GENCTL_INTERVAL_Pos;
    if (cfg->switchSlot[0] != PSIO_SLOT_NONE)
    {
        general |= (cfg->switchSlot[0] + 1U) << PSIO_GNCT_GENCTL_SW0CP_Pos;
        general |= cfg->switchMode[0] << PSIO_GNCT_GENCTL_MODESW0_Pos;
    }
    if (cfg->switchSlot[1] != PSIO_SLOT_NONE)
    {
        general |= (cfg->switchSlot[1] + 1U) << PSIO_GNCT_GENCTL_SW1CP_Pos;
        general |= cfg->switchMode[1] << PSIO_GNCT_GENCTL_MODESW1_Pos;
    }
    psio->GNCT[pin].GENCTL = 0U;
    psio->GNCT[pin].DATCTL = format;
    psio->GNCT[pin].CPCTL0 = points;
    psio->GNCT[pin].CPCTL1 = actions;
    psio->GNCT[pin].GENCTL = general;
    if ((psio->GNCT[pin].GENCTL != general) || (psio->GNCT[pin].DATCTL != format) ||
        (psio->GNCT[pin].CPCTL0 != points) || (psio->GNCT[pin].CPCTL1 != actions))
    {
        psio->GNCT[pin].GENCTL = 0U;
        return SPL_ERR_HW;
    }
    (void)psio->GNCT[pin].INDAT; /* the reads empty what a run before has left (HW-060) */
    (void)psio->GNCT[pin].INSTS;
    return SPL_OK;
}

SPL_Status PSIO_PinDisable(PSIO_T *psio, uint32_t pin)
{
    SPL_Status status;

    M460_REQUIRE_OK(PSIO_Check(psio));
    if (pin >= PSIO_PIN_COUNT)
    {
        return SPL_ERR_PARAM;
    }
    status = PSIO_PinResting(psio, pin);
    if (status == SPL_OK)
    {
        psio->GNCT[pin].GENCTL = 0U;
    }
    return status;
}

SPL_Status PSIO_StartSequence(PSIO_T *psio, uint32_t controller, uint32_t start)
{
    SPL_Status status;
    uint32_t control;

    M460_REQUIRE_OK(PSIO_Check(psio));
    if ((controller >= PSIO_CONTROLLER_COUNT) || (start > PSIO_START_ANY_EDGE))
    {
        return SPL_ERR_PARAM;
    }
    status = PSIO_Resting(psio, controller);
    if (status != SPL_OK)
    {
        return status;
    }
    if (psio->SCCT[controller].SCSLOT == 0U)
    {
        return SPL_ERR_STATE; /* nothing to count: it would not end */
    }
    psio->INTSTS = PSIO_FLAG_DONE(controller); /* write-1-to-clear */
    control = psio->SCCT[controller].SCCTL & PSIO_SEQUENCE;
    control |= (start == PSIO_START_NOW) ? PSIO_SCCT_SCCTL_START_Msk
                                         : (start << PSIO_SCCT_SCCTL_TRIGSRC_Pos);
    psio->SCCT[controller].SCCTL = control;
    return SPL_OK;
}

SPL_Status PSIO_StopSequence(PSIO_T *psio, uint32_t controller)
{
    M460_REQUIRE_OK(PSIO_Check(psio));
    if (controller >= PSIO_CONTROLLER_COUNT)
    {
        return SPL_ERR_PARAM;
    }
    psio->SCCT[controller].SCCTL =
        (psio->SCCT[controller].SCCTL & PSIO_SEQUENCE) | PSIO_SCCT_SCCTL_STOP_Msk;
    return SPL_OK;
}

SPL_Status PSIO_RestPins(PSIO_T *psio, uint32_t controller)
{
    uint32_t control;

    M460_REQUIRE_OK(PSIO_Check(psio));
    if (controller >= PSIO_CONTROLLER_COUNT)
    {
        return SPL_ERR_PARAM;
    }
    control = psio->SCCT[controller].SCCTL;
    if ((control & PSIO_SCCT_SCCTL_BUSY_Msk) != 0U)
    {
        return SPL_BUSY;
    }
    if ((control & PSIO_SCCT_SCCTL_TRIGSRC_Msk) != 0U)
    {
        return SPL_ERR_STATE; /* an edge right after it would spoil the first round (HW-060) */
    }
    psio->SCCT[controller].SCCTL = (control & PSIO_SEQUENCE) | PSIO_SCCT_SCCTL_IDLE_Msk;
    return SPL_OK;
}

SPL_Status PSIO_GetState(PSIO_T *psio, uint32_t controller, uint32_t *state)
{
    uint32_t control;
    uint32_t value;

    M460_REQUIRE_OK(PSIO_Check(psio));
    SPL_REQUIRE(state != NULL, SPL_ERR_PARAM);
    if (controller >= PSIO_CONTROLLER_COUNT)
    {
        return SPL_ERR_PARAM;
    }
    control = psio->SCCT[controller].SCCTL;
    value = ((control & PSIO_SCCT_SCCTL_BUSY_Msk) != 0U) ? PSIO_STATE_RUNNING : 0U;
    value |= ((control & PSIO_SCCT_SCCTL_TRIGSRC_Msk) != 0U) ? PSIO_STATE_ARMED : 0U;
    value |= ((control & PSIO_SCCT_SCCTL_IDLE_Msk) != 0U) ? PSIO_STATE_INITIAL : 0U;
    *state = value;
    return SPL_OK;
}

SPL_Status PSIO_WritePin(PSIO_T *psio, uint32_t pin, uint32_t data)
{
    M460_REQUIRE_OK(PSIO_Check(psio));
    if (pin >= PSIO_PIN_COUNT)
    {
        return SPL_ERR_PARAM;
    }
    if (PSIO_PinInUse(psio, pin) == 0U)
    {
        return SPL_ERR_STATE;
    }
    if ((psio->TRANSTS & (PSIO_TRANSTS_OUTEPY0_Msk << (4U * pin))) == 0U)
    {
        return SPL_WOULD_BLOCK; /* the waiting word would be replaced */
    }
    psio->GNCT[pin].OUTDAT = data;
    return SPL_OK;
}

SPL_Status PSIO_ReadPin(PSIO_T *psio, uint32_t pin, uint32_t *data)
{
    M460_REQUIRE_OK(PSIO_Check(psio));
    SPL_REQUIRE(data != NULL, SPL_ERR_PARAM);
    if (pin >= PSIO_PIN_COUNT)
    {
        return SPL_ERR_PARAM;
    }
    if (PSIO_PinInUse(psio, pin) == 0U)
    {
        return SPL_ERR_STATE;
    }
    if ((psio->TRANSTS & (PSIO_TRANSTS_INFULL0_Msk << (4U * pin))) == 0U)
    {
        return SPL_WOULD_BLOCK;
    }
    *data = psio->GNCT[pin].INDAT; /* the read empties the buffer */
    return SPL_OK;
}

SPL_Status PSIO_ReadLevels(PSIO_T *psio, uint32_t pin, uint32_t *levels)
{
    M460_REQUIRE_OK(PSIO_Check(psio));
    SPL_REQUIRE(levels != NULL, SPL_ERR_PARAM);
    if (pin >= PSIO_PIN_COUNT)
    {
        return SPL_ERR_PARAM;
    }
    if (PSIO_PinInUse(psio, pin) == 0U)
    {
        return SPL_ERR_STATE;
    }
    if ((psio->ISSTS & (PSIO_ISSTS_VALID0_Msk << (2U * pin))) == 0U)
    {
        return SPL_WOULD_BLOCK;
    }
    *levels = psio->GNCT[pin].INSTS & PSIO_GNCT_INSTS_INSTS_Msk; /* the read clears VALID */
    return SPL_OK;
}

SPL_Status PSIO_ReadPinErrors(PSIO_T *psio, uint32_t pin, uint32_t *errors)
{
    uint32_t transfer;
    uint32_t value;

    M460_REQUIRE_OK(PSIO_Check(psio));
    SPL_REQUIRE(errors != NULL, SPL_ERR_PARAM);
    if (pin >= PSIO_PIN_COUNT)
    {
        return SPL_ERR_PARAM;
    }
    transfer = psio->TRANSTS >> (4U * pin);
    value = ((transfer & PSIO_TRANSTS_INOVER0_Msk) != 0U) ? PSIO_ERROR_OVERFLOW : 0U;
    value |= ((transfer & PSIO_TRANSTS_OUTUF0_Msk) != 0U) ? PSIO_ERROR_UNDERFLOW : 0U;
    value |=
        ((psio->ISSTS & (PSIO_ISSTS_INSTSOV0_Msk << (2U * pin))) != 0U) ? PSIO_ERROR_LEVELS : 0U;
    *errors = value;
    return SPL_OK;
}

SPL_Status PSIO_ClearPinErrors(PSIO_T *psio, uint32_t pin)
{
    M460_REQUIRE_OK(PSIO_Check(psio));
    if (pin >= PSIO_PIN_COUNT)
    {
        return SPL_ERR_PARAM;
    }
    psio->TRANSTS = PSIO_TRANSFER_ERRORS << (4U * pin);            /* write-1-to-clear */
    psio->ISSTS = (uint32_t)PSIO_ISSTS_INSTSOV0_Msk << (2U * pin); /* write-1-to-clear */
    (void)psio->ISSTS; /* read-back: the clear has reached the register (METHOD 1.7) */
    return SPL_OK;
}

SPL_Status PSIO_SetSlotEvent(PSIO_T *psio, uint32_t event, uint32_t controller, uint32_t slot)
{
    uint32_t control;

    M460_REQUIRE_OK(PSIO_Check(psio));
    if ((event > 1U) || (controller >= PSIO_CONTROLLER_COUNT) || (slot > PSIO_SLOT_NONE))
    {
        return SPL_ERR_PARAM;
    }
    control = psio->INTCTL & ~(PSIO_SLOT_EVENT_FIELD << (4U * event));
    if (slot != PSIO_SLOT_NONE)
    {
        control |= ((slot + 1U) | (controller << PSIO_INTCTL_CONI0SCS_Pos)) << (4U * event);
    }
    psio->INTCTL = control;
    return (psio->INTCTL == control) ? SPL_OK : SPL_ERR_HW;
}

SPL_Status PSIO_SetInterrupts(PSIO_T *psio, uint32_t flags)
{
    M460_REQUIRE_OK(PSIO_Check(psio));
    if ((flags & ~PSIO_FLAGS_ALL) != 0U)
    {
        return SPL_ERR_PARAM;
    }
    psio->INTEN = flags;
    return (psio->INTEN == flags) ? SPL_OK : SPL_ERR_HW;
}

SPL_Status PSIO_ReadFlags(PSIO_T *psio, uint32_t *flags)
{
    M460_REQUIRE_OK(PSIO_Check(psio));
    SPL_REQUIRE(flags != NULL, SPL_ERR_PARAM);
    *flags = psio->INTSTS & PSIO_FLAGS_ALL;
    return SPL_OK;
}

SPL_Status PSIO_ClearFlags(PSIO_T *psio, uint32_t flags)
{
    M460_REQUIRE_OK(PSIO_Check(psio));
    if ((flags & ~(PSIO_FLAGS_ALL & ~PSIO_FLAG_ERROR)) != 0U)
    {
        return SPL_ERR_PARAM; /* not a flag to clear */
    }
    psio->INTSTS = flags; /* write-1-to-clear */
    (void)psio->INTSTS;   /* read-back: the clear has reached the register (METHOD 1.7) */
    return SPL_OK;
}
