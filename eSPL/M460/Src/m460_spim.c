/* Serial memory controller driver, see Inc/m460_spim.h and Docs/v0.1_SPIM_CONTRACT.md. */
#define SPL_LIBRARY_BUILD 1
#include "m460_spim.h"
#include "m460_priv.h"

#define SPIM_SRAM_FIRST 0x20000000U /* SRAM bank 0..2, 512 Kbyte */
#define SPIM_SRAM_END 0x20080000U
#define SPIM_LENGTH_MAX 0xFFFFFCU
#define SPIM_RANGE_3_BYTES 0x01000000U
#define SPIM_RANGE_4_BYTES 0x02000000U

/* Operation modes, SPIM_CTL0.OPMODE. */
#define SPIM_MODE_FRAME (0U << SPIM_CTL0_OPMODE_Pos)
#define SPIM_MODE_WRITE (1U << SPIM_CTL0_OPMODE_Pos)
#define SPIM_MODE_READ (2U << SPIM_CTL0_OPMODE_Pos)
#define SPIM_MODE_MAP (3U << SPIM_CTL0_OPMODE_Pos)
#define SPIM_CTL0_KEPT (SPIM_CTL0_B4ADDREN_Msk | 2U) /* address size, reserved bit 1 reads 1 */
#define SPIM_CTL2_OWN (SPIM_CTL2_USETEN_Msk | SPIM_CTL2_DTRMPOFF_Msk)
#define SPIM_FRAME_FIELDS (SPIM_CTL0_DWIDTH_Msk | SPIM_CTL0_BURSTNUM_Msk)

/* SPIM_Init never writes divider 0; it is the reset value and the mark of a failed SPIM_Init. */
static uint32_t SPIM_IsConfigured(void)
{
    return ((SPIM->CTL1 & SPIM_CTL1_DIVIDER_Msk) != 0U) ? 1U : 0U;
}

/* SPL_OK; STATE: configuration missing or window open; BUSY. */
static SPL_Status SPIM_Ready(void)
{
    if ((SPIM_IsConfigured() == 0U) || ((SPIM->CTL0 & SPIM_CTL0_OPMODE_Msk) == SPIM_MODE_MAP))
    {
        return SPL_ERR_STATE; /* SPIM_Init missing or failed, or a mapped access may be running */
    }
    return ((SPIM->CTL1 & SPIM_CTL1_SPIMEN_Msk) != 0U) ? SPL_BUSY : SPL_OK;
}

/* Ready for an operation that drives the select line itself. */
static SPL_Status SPIM_ReadyDeselected(void)
{
    SPL_Status st = SPIM_Ready();

    if ((st == SPL_OK) && ((SPIM->CTL1 & SPIM_CTL1_SS_Msk) == 0U))
    {
        st = SPL_ERR_STATE; /* a command is still open: the memory would take data for a command */
    }
    return st;
}

/* CTL0 for an operation: address size kept, cipher off, old IF cleared (write-1-to-clear). */
static void SPIM_WriteControl(uint32_t bits)
{
    uint32_t control = (SPIM->CTL0 & SPIM_CTL0_KEPT) | SPIM_CTL0_CIPHOFF_Msk;

    control |= SPIM_CTL0_IF_Msk | bits;
    SPIM->CTL0 = control;
}

/* DWIDTH and BURSTNUM for a byte count, 0 when the controller has no such frame. */
static uint32_t SPIM_FrameBits(uint32_t count)
{
    uint32_t bits = 0U;

    if ((count >= 1U) && (count <= 4U))
    {
        bits = ((count * 8U) - 1U) << SPIM_CTL0_DWIDTH_Pos;
    }
    else if ((count <= SPIM_FRAME_BYTES) && ((count % 4U) == 0U) && (count != 0U))
    {
        bits = (31U << SPIM_CTL0_DWIDTH_Pos) | (((count / 4U) - 1U) << SPIM_CTL0_BURSTNUM_Pos);
    }
    else
    {
        bits = 0U;
    }
    return bits;
}

/* BITMODE for 1, 2 or 4 lines, SPIM_CTL0_BITMODE_Msk for another number. */
static uint32_t SPIM_LineBits(uint32_t lines)
{
    uint32_t bits = SPIM_CTL0_BITMODE_Msk;

    if ((lines == 1U) || (lines == 2U))
    {
        bits = (lines - 1U) << SPIM_CTL0_BITMODE_Pos;
    }
    if (lines == 4U)
    {
        bits = 2U << SPIM_CTL0_BITMODE_Pos;
    }
    return bits;
}

static uint32_t SPIM_ReadCommandValid(uint32_t command)
{
    return ((command == SPIM_READ) || (command == SPIM_READ_FAST) ||
            (command == SPIM_READ_DUAL_OUT) || (command == SPIM_READ_DUAL_IO) ||
            (command == SPIM_READ_QUAD_IO) || (command == SPIM_READ_QUAD_WORD))
               ? 1U
               : 0U;
}

static uint32_t SPIM_WriteCommandValid(uint32_t command)
{
    return ((command == SPIM_WRITE) || (command == SPIM_WRITE_QUAD_DATA) ||
            (command == SPIM_WRITE_QUAD_IO) || (command == SPIM_WRITE_QUAD_ALL))
               ? 1U
               : 0U;
}

static uint32_t SPIM_BlockValid(uint32_t address, uint32_t sramAddress, uint32_t length)
{
    uint32_t range =
        ((SPIM->CTL0 & SPIM_CTL0_B4ADDREN_Msk) != 0U) ? SPIM_RANGE_4_BYTES : SPIM_RANGE_3_BYTES;

    return ((((address | sramAddress | length) & 3U) == 0U) && (length != 0U) &&
            (length <= SPIM_LENGTH_MAX) && (sramAddress >= SPIM_SRAM_FIRST) &&
            (sramAddress < SPIM_SRAM_END) && (length <= (SPIM_SRAM_END - sramAddress)) &&
            (address < range) && (length <= (range - address)))
               ? 1U
               : 0U;
}

static void SPIM_DmaStart(uint32_t bits, uint32_t address, uint32_t sramAddress, uint32_t length)
{
    SPIM_WriteControl(bits);
    SPIM->SRAMADDR = sramAddress;
    SPIM->DMACNT = length;
    SPIM->FADDR = address;
    __DMB(); /* the buffer is complete before the controller reads it */
    SPIM->CTL1 |= SPIM_CTL1_SPIMEN_Msk;
}

SPL_Status SPIM_StructInit(SPIM_InitTypeDef *cfg)
{
    SPL_REQUIRE(cfg != NULL, SPL_ERR_PARAM);
    cfg->divider = 8U;
    cfg->rxDelay = 0U;
    cfg->rxFalling = 0U;
    cfg->addressBytes = 3U;
    cfg->deselect = 18U;
    cfg->cache = 0U;
    return SPL_OK;
}

SPL_Status SPIM_Init(const SPIM_InitTypeDef *cfg)
{
    uint32_t control0;
    uint32_t control1;
    uint32_t delay;

    SPL_REQUIRE(cfg != NULL, SPL_ERR_PARAM);
    if ((cfg->divider == 0U) || (cfg->divider > SPIM_DIVIDER_MAX) || (cfg->rxDelay > 7U) ||
        (cfg->rxFalling > 1U) || (cfg->addressBytes < 3U) || (cfg->addressBytes > 4U) ||
        (cfg->deselect < SPIM_DESELECT_MIN) || (cfg->deselect > SPIM_DESELECT_MAX) ||
        (cfg->cache > 1U))
    {
        return SPL_ERR_PARAM; /* another field, or a bus as fast as HCLK */
    }
    if ((CLK->AHBCLK0 & CLK_AHBCLK0_SPIMCKEN_Msk) == 0U)
    {
        return SPL_ERR_STATE; /* the registers would not take anything */
    }
    if ((SPIM->CTL1 & SPIM_CTL1_SPIMEN_Msk) != 0U)
    {
        return SPL_BUSY; /* registers must not change (TRM CTL1.SPIMEN note) */
    }
    control0 = (SPIM->CTL0 & 2U) | SPIM_CTL0_CIPHOFF_Msk | SPIM_MODE_FRAME;
    if (cfg->addressBytes == 4U)
    {
        control0 |= SPIM_CTL0_B4ADDREN_Msk;
    }
    control1 = (cfg->divider << SPIM_CTL1_DIVIDER_Pos) | SPIM_CTL1_SS_Msk;
    if (cfg->cache == 0U)
    {
        control1 |= SPIM_CTL1_CACHEOFF_Msk;
    }
    /* DWDELSEL is the select high time of DMA writes: (DWDELSEL + 1) HCLK (TRM p. 1581) */
    delay = (SPIM->RXCLKDLY & ~(SPIM_RXCLKDLY_RDDLYSEL_Msk | SPIM_RXCLKDLY_RDEDGE_Msk |
                                SPIM_RXCLKDLY_DWDELSEL_Msk)) |
            (cfg->rxDelay << SPIM_RXCLKDLY_RDDLYSEL_Pos) |
            (cfg->rxFalling << SPIM_RXCLKDLY_RDEDGE_Pos) |
            (cfg->deselect << SPIM_RXCLKDLY_DWDELSEL_Pos);
    SPIM->CTL0 = control0 | SPIM_CTL0_IF_Msk; /* write-1-to-clear: old event */
    SPIM->CTL1 = control1;
    SPIM->RXCLKDLY = delay;
    SPIM->DMMCTL = cfg->deselect << SPIM_DMMCTL_DESELTIM_Pos;
    SPIM->CTL2 &= ~SPIM_CTL2_OWN; /* dummy clocks of the read commands set by the controller */
    /* CDINVAL of a window without the cache stays set until the cache is on (HW-061) */
    if ((SPIM->CTL0 != control0) || ((SPIM->CTL1 & ~SPIM_CTL1_CDINVAL_Msk) != control1) ||
        (SPIM->RXCLKDLY != delay) ||
        /* ACTSCLKT is set by the chip from the divider while UACTSCLK = 0 (TRM DMMCTL) */
        ((SPIM->DMMCTL & SPIM_DMMCTL_DESELTIM_Msk) !=
         (cfg->deselect << SPIM_DMMCTL_DESELTIM_Pos)) ||
        ((SPIM->CTL2 & SPIM_CTL2_OWN) != 0U))
    {
        if ((SPIM->CTL0 & SPIM_CTL0_OPMODE_Msk) == SPIM_MODE_MAP)
        {
            return SPL_ERR_HW; /* window still open: divider 0 would run the memory at HCLK */
        }
        SPIM->CTL1 = SPIM_CTL1_SS_Msk | SPIM_CTL1_CACHEOFF_Msk; /* divider 0: not configured */
        return SPL_ERR_HW;                                      /* configuration not taken */
    }
    return SPL_OK;
}

SPL_Status SPIM_Poll(void)
{
    SPL_REQUIRE((CLK->AHBCLK0 & CLK_AHBCLK0_SPIMCKEN_Msk) != 0U, SPL_ERR_STATE);
    return ((SPIM->CTL1 & SPIM_CTL1_SPIMEN_Msk) != 0U) ? SPL_BUSY : SPL_OK;
}

SPL_Status SPIM_Select(uint32_t active)
{
    SPL_Status st;

    if (active > 1U)
    {
        return SPL_ERR_PARAM; /* another field */
    }
    SPL_REQUIRE((CLK->AHBCLK0 & CLK_AHBCLK0_SPIMCKEN_Msk) != 0U, SPL_ERR_STATE);
    st = SPIM_Ready();
    if (st == SPL_OK)
    {
        if (active != 0U)
        {
            SPIM->CTL1 &= ~SPIM_CTL1_SS_Msk;
        }
        else
        {
            SPIM->CTL1 |= SPIM_CTL1_SS_Msk;
        }
    }
    return st;
}

SPL_Status SPIM_SendStart(const uint8_t *data, uint32_t count, uint32_t lines)
{
    uint32_t frame = SPIM_FrameBits(count);
    uint32_t mode = SPIM_LineBits(lines);
    uint32_t words = (count + 3U) / 4U;
    uint32_t word = 0U;
    uint32_t n;
    SPL_Status st;

    SPL_REQUIRE(data != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE((CLK->AHBCLK0 & CLK_AHBCLK0_SPIMCKEN_Msk) != 0U, SPL_ERR_STATE);
    if ((frame == 0U) || (mode == SPIM_CTL0_BITMODE_Msk))
    {
        return SPL_ERR_PARAM; /* no such frame: wrong number of clocks */
    }
    st = SPIM_Ready();
    if (st != SPL_OK)
    {
        return st;
    }
    SPIM_WriteControl(SPIM_MODE_FRAME | frame | mode | SPIM_CTL0_QDIODIR_Msk);
    for (n = 0U; n < count; n++)
    {
        word |= (uint32_t)data[n] << (8U * (n % 4U));
        if (((n % 4U) == 3U) || (n == (count - 1U)))
        {
            SPIM->TX[words - 1U - (n / 4U)] = word; /* the highest register goes out first */
            word = 0U;
        }
    }
    SPIM->CTL1 |= SPIM_CTL1_SPIMEN_Msk;
    return SPL_OK;
}

SPL_Status SPIM_ReceiveStart(uint32_t count, uint32_t lines)
{
    uint32_t frame = SPIM_FrameBits(count);
    uint32_t mode = SPIM_LineBits(lines);
    SPL_Status st;

    SPL_REQUIRE((CLK->AHBCLK0 & CLK_AHBCLK0_SPIMCKEN_Msk) != 0U, SPL_ERR_STATE);
    if ((frame == 0U) || (mode == SPIM_CTL0_BITMODE_Msk))
    {
        return SPL_ERR_PARAM; /* no such frame: wrong number of clocks */
    }
    st = SPIM_Ready();
    if (st != SPL_OK)
    {
        return st;
    }
    SPIM_WriteControl(SPIM_MODE_FRAME | frame | mode);
    SPIM->CTL1 |= SPIM_CTL1_SPIMEN_Msk;
    return SPL_OK;
}

SPL_Status SPIM_GetReceived(uint8_t *data, uint32_t count)
{
    uint32_t frame = SPIM_FrameBits(count);
    uint32_t words = (count + 3U) / 4U;
    uint32_t control;
    uint32_t n;
    SPL_Status st;

    SPL_REQUIRE(data != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE((CLK->AHBCLK0 & CLK_AHBCLK0_SPIMCKEN_Msk) != 0U, SPL_ERR_STATE);
    st = SPIM_Ready();
    if (st != SPL_OK)
    {
        return st;
    }
    control = SPIM->CTL0;
    if ((control & (SPIM_CTL0_OPMODE_Msk | SPIM_CTL0_QDIODIR_Msk)) != 0U)
    {
        return SPL_ERR_STATE; /* the last transfer did not receive a frame */
    }
    if ((frame == 0U) || ((control & SPIM_FRAME_FIELDS) != frame))
    {
        return SPL_ERR_PARAM; /* other length: the bytes would come from the wrong registers */
    }
    for (n = 0U; n < count; n++)
    {
        data[n] = (uint8_t)(SPIM->RX[words - 1U - (n / 4U)] >> (8U * (n % 4U)));
    }
    return SPL_OK;
}

SPL_Status SPIM_DmaReadStart(uint32_t command, uint32_t address, uint32_t sramAddress,
                             uint32_t length)
{
    SPL_Status st;

    SPL_REQUIRE((CLK->AHBCLK0 & CLK_AHBCLK0_SPIMCKEN_Msk) != 0U, SPL_ERR_STATE);
    if ((SPIM_ReadCommandValid(command) == 0U) ||
        (SPIM_BlockValid(address, sramAddress, length) == 0U))
    {
        return SPL_ERR_PARAM; /* would be rounded, or overwrite other memory */
    }
    st = SPIM_ReadyDeselected();
    if (st == SPL_OK)
    {
        SPIM_DmaStart(SPIM_MODE_READ | (command << SPIM_CTL0_CMDCODE_Pos), address, sramAddress,
                      length);
    }
    return st;
}

SPL_Status SPIM_DmaWriteStart(uint32_t command, uint32_t address, uint32_t sramAddress,
                              uint32_t length)
{
    SPL_Status st;

    SPL_REQUIRE((CLK->AHBCLK0 & CLK_AHBCLK0_SPIMCKEN_Msk) != 0U, SPL_ERR_STATE);
    if ((SPIM_WriteCommandValid(command) == 0U) ||
        (SPIM_BlockValid(address, sramAddress, length) == 0U) ||
        (length > (SPIM_PAGE_BYTES - (address % SPIM_PAGE_BYTES))))
    {
        return SPL_ERR_PARAM; /* a page wraps: the first bytes would be overwritten */
    }
    st = SPIM_ReadyDeselected();
    if (st == SPL_OK)
    {
        SPIM_DmaStart(SPIM_MODE_WRITE | (command << SPIM_CTL0_CMDCODE_Pos), address, sramAddress,
                      length);
    }
    return st;
}

SPL_Status SPIM_MapEnter(uint32_t command)
{
    SPL_Status st;

    SPL_REQUIRE((CLK->AHBCLK0 & CLK_AHBCLK0_SPIMCKEN_Msk) != 0U, SPL_ERR_STATE);
    if (SPIM_ReadCommandValid(command) == 0U)
    {
        return SPL_ERR_PARAM; /* the window would send an unknown command, perhaps a write */
    }
    st = SPIM_ReadyDeselected();
    if (st == SPL_OK)
    {
        SPIM->CTL1 |= SPIM_CTL1_CDINVAL_Msk; /* cleared by the chip; old lines may be outdated */
        SPIM_WriteControl(SPIM_MODE_MAP | (command << SPIM_CTL0_CMDCODE_Pos));
        (void)SPIM->CTL0; /* read-back: the mode is active before the first access */
    }
    return st;
}

SPL_Status SPIM_MapExit(void)
{
    SPL_REQUIRE((CLK->AHBCLK0 & CLK_AHBCLK0_SPIMCKEN_Msk) != 0U, SPL_ERR_STATE);
    if ((SPIM->CTL0 & SPIM_CTL0_OPMODE_Msk) != SPIM_MODE_MAP)
    {
        return SPL_ERR_STATE; /* window not open */
    }
    SPIM_WriteControl(SPIM_MODE_FRAME);
    if ((SPIM->CTL0 & SPIM_CTL0_OPMODE_Msk) == SPIM_MODE_MAP)
    {
        return SPL_ERR_HW; /* still open: it drives the select line */
    }
    return SPL_OK;
}
