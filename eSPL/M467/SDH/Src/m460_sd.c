/* Thin SD card wrapper over the patched M460 BSP SDH driver. Description and rules: m460_sd.h,
 * eSPL/M467/SDH/Docs/SD_CONTRACT_M460.md. */
#include <string.h>
#include "m460_sd.h"

/* Exported by the BSP src/sdh.c but not declared in sdh.h. */
uint32_t SDH_SDCmdAndRsp(SDH_T *sdh, uint32_t ucCmd, uint32_t uArg, uint32_t ntickCount);
uint32_t SDH_SDCommand(SDH_T *sdh, uint32_t ucCmd, uint32_t uArg);

/* SRAM banks 0..2 (TRM 6.2.7): the SDH DMA addresses; the 0x1000_0000 alias, flash and SPIM are not accepted. */
#ifndef SD_SRAM_START /* host test sets its own range */
#define SD_SRAM_START 0x20000000UL
#define SD_SRAM_END 0x20080000UL
#endif

/* error flags cleared before a transfer (W1C): CRC, data-in time-out, response time-out (ERR_CL_M46X_129) */
#define SD_ERR_FLAGS (SDH_INTSTS_CRCIF_Msk | SDH_INTSTS_DITOIF_Msk | SDH_INTSTS_RTOIF_Msk)

static SDH_T *s_sdh;
static SDH_INFO_T *s_info;
static uint32_t s_sectors;
static uint32_t s_detect_src;
static uint32_t s_last_bsp;
static uint32_t s_last_status;
static uint8_t s_bounce[M460_SD_SECTOR] __attribute__((aligned(4)));

/* DMA aborts seen by m460_sd_irq (the transfer that hit it fails on its own). */
volatile uint32_t m460_sd_dma_aborts;

static uint32_t sd_dma_ok(const uint8_t *buf, uint32_t count)
{
    uintptr_t a = (uintptr_t)buf;
    uint32_t bytes;

    if ((count > ((SD_SRAM_END - SD_SRAM_START) / M460_SD_SECTOR)) || ((a & 3U) != 0U))
    {
        return 0U;
    }
    bytes = count * M460_SD_SECTOR;
    if ((a < SD_SRAM_START) || (a >= SD_SRAM_END) || (bytes > (SD_SRAM_END - a)))
    {
        return 0U;
    }
    return 1U;
}

/* CMD12 (stop transmission) and CMD7 with RCA 0 (deselect): the card leaves the data state after any error path of
 * SDH_Read / SDH_Write (ERR_CL_M46X_126). Their own results are not used: the first error is the one reported. */
static void sd_stop_deselect(void)
{
    (void)SDH_SDCmdAndRsp(s_sdh, 12U, 0U, 0U);
    (void)SDH_SDCommand(s_sdh, 7U, 0U);
}

static SPL_Status sd_check(uint32_t sector, uint32_t count, const void *buf)
{
    if ((buf == NULL) || (count == 0U))
    {
        return SPL_ERR_PARAM;
    }
    if ((s_sdh == NULL) || (s_info->IsCardInsert == 0U))
    {
        return SPL_ERR_STATE;
    }
    if ((sector >= s_sectors) || (count > (s_sectors - sector)))
    {
        return SPL_ERR_PARAM;
    }
    return SPL_OK;
}

SPL_Status m460_sd_open(SDH_T *sdh, uint32_t card_detect_src)
{
    uint32_t rc;

    if (((sdh != SDH0) && (sdh != SDH1)) ||
        ((card_detect_src != CardDetect_From_GPIO) && (card_detect_src != CardDetect_From_DAT3)))
    {
        return SPL_ERR_PARAM;
    }
    if ((s_sdh != NULL) && (s_sdh != sdh))
    {
        return SPL_ERR_STATE; /* ERR_CL_M46X_127: one saved clock source in SDH_Set_clock for both hosts */
    }
    s_sdh = NULL;
    s_info = (sdh == SDH0) ? &SD0 : &SD1;
    s_sectors = 0U;
    s_last_bsp = 0U;
    s_detect_src = card_detect_src;
    SDH_Open(sdh, card_detect_src);
    rc = SDH_Probe(sdh);
    if (rc != Successful)
    {
        s_last_bsp = rc;
        return SPL_ERR_HW;
    }
    if ((s_info->IsCardInsert == 0U) || (s_info->totalSectorN == 0U))
    {
        s_last_bsp = SDH_NO_SD_CARD;
        return SPL_ERR_HW;
    }
    s_sectors = s_info->totalSectorN;
    s_sdh = sdh;
    return SPL_OK;
}

void m460_sd_close(void)
{
    s_sdh = NULL;
    s_sectors = 0U;
}

uint32_t m460_sd_ready(void)
{
    return ((s_sdh != NULL) && (s_info->IsCardInsert != 0U)) ? 1U : 0U;
}

uint32_t m460_sd_sector_count(void)
{
    return (s_sdh != NULL) ? s_sectors : 0U;
}

uint32_t m460_sd_last_bsp_error(void)
{
    return s_last_bsp;
}

uint32_t m460_sd_last_card_status(void)
{
    return s_last_status;
}

static SPL_Status sd_xfer(uint8_t *buf, uint32_t sector, uint32_t count, uint32_t is_write)
{
    uint32_t rc;

    s_sdh->INTSTS = SD_ERR_FLAGS;
    rc = (is_write != 0U) ? SDH_Write(s_sdh, buf, sector, count) : SDH_Read(s_sdh, buf, sector, count);
    if (rc != Successful)
    {
        s_last_bsp = rc;
        sd_stop_deselect();
        return SPL_ERR_HW;
    }
    if (is_write != 0U)
    {
        /* CMD13 after the BSP deselect (stand-by state): R1 = response bits 39:8 = RESP0[23:0] : RESP1[7:0] */
        rc = SDH_SDCmdAndRsp(s_sdh, 13U, s_info->RCA, 0U);
        if (rc != Successful)
        {
            s_last_bsp = rc;
            return SPL_ERR_HW;
        }
        s_last_status = ((s_sdh->RESP0 & 0x00FFFFFFUL) << 8) | (s_sdh->RESP1 & 0xFFUL);
        if ((s_last_status & M460_SD_R1_ERRORS) != 0U)
        {
            return SPL_ERR_HW;
        }
    }
    return SPL_OK;
}

SPL_Status m460_sd_read(uint8_t *buf, uint32_t sector, uint32_t count)
{
    SPL_Status st = sd_check(sector, count, buf);
    uint32_t i;

    if (st != SPL_OK)
    {
        return st;
    }
    if (sd_dma_ok(buf, count) != 0U)
    {
        return sd_xfer(buf, sector, count, 0U);
    }
    for (i = 0U; i < count; i++)
    {
        st = sd_xfer(s_bounce, sector + i, 1U, 0U);
        if (st != SPL_OK)
        {
            return st;
        }
        (void)memcpy(buf + (i * M460_SD_SECTOR), s_bounce, M460_SD_SECTOR);
    }
    return SPL_OK;
}

SPL_Status m460_sd_write(const uint8_t *buf, uint32_t sector, uint32_t count)
{
    SPL_Status st = sd_check(sector, count, buf);
    uint32_t i;

    if (st != SPL_OK)
    {
        return st;
    }
    if (sd_dma_ok(buf, count) != 0U)
    {
        /* the BSP API takes a non-const pointer; the DMA only reads the buffer on a write */
        return sd_xfer((uint8_t *)(uintptr_t)buf, sector, count, 1U);
    }
    for (i = 0U; i < count; i++)
    {
        (void)memcpy(s_bounce, buf + (i * M460_SD_SECTOR), M460_SD_SECTOR);
        st = sd_xfer(s_bounce, sector + i, 1U, 1U);
        if (st != SPL_OK)
        {
            return st;
        }
    }
    return SPL_OK;
}

void m460_sd_irq(SDH_T *sdh)
{
    SDH_INFO_T *info = (sdh == SDH0) ? &SD0 : &SD1;
    uint32_t isr;

    if ((sdh->GINTSTS & SDH_GINTSTS_DTAIF_Msk) != 0U)
    {
        /* DMA target abort: the engine reset clears it (vendor sample); the transfer still fails and is reported */
        m460_sd_dma_aborts++;
        sdh->GCTL |= SDH_GCTL_GCTLRST_Msk;
    }
    isr = sdh->INTSTS;
    if ((isr & SDH_INTSTS_BLKDIF_Msk) != 0U)
    {
        info->DataReadyFlag = (uint8_t)TRUE;
        sdh->INTSTS = SDH_INTSTS_BLKDIF_Msk;
    }
    if (((sdh->INTEN & SDH_INTEN_CDIEN_Msk) != 0U) && ((isr & SDH_INTSTS_CDIF_Msk) != 0U))
    {
        /* CDSTS: DAT3 source 0 = removed, GPIO source 1 = removed (vendor sample). The card stays unusable until the next
         * m460_sd_open; the state is not cleared, so the removal stays visible. */
        uint32_t cd = isr & SDH_INTSTS_CDSTS_Msk;
        if (((s_detect_src == CardDetect_From_DAT3) && (cd == 0U)) || ((s_detect_src != CardDetect_From_DAT3) && (cd != 0U)))
        {
            info->IsCardInsert = 0U;
        }
        sdh->INTSTS = SDH_INTSTS_CDIF_Msk;
    }
    if ((isr & SD_ERR_FLAGS) != 0U)
    {
        sdh->INTSTS = isr & SD_ERR_FLAGS;
    }
    /* ERR_CL_M46X_156: the flag clears must reach the peripheral before the exception return, otherwise the
     * still-set request enters the handler once more (Cortex-M write buffer) */
    __DSB();
}
