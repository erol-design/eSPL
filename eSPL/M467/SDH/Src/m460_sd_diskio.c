/* FatFs 0.16-espl disk I/O layer for one SD card on the M460 (physical drive 0) over m460_sd.c.
 * The application sets the SDH instance and card detect source with m460_sd_diskio_config before f_mount; disk_initialize
 * opens the card. Errors are reported to FatFs as RES_ERROR / STA_NOINIT; the wrapper keeps the BSP code
 * (m460_sd_last_bsp_error). FF_MIN_SS = FF_MAX_SS = 512 is required. Not provided: get_fattime (application). */
#include "ff.h"
#include "diskio.h"
#include "m460_sd.h"

#if (FF_MIN_SS != 512) || (FF_MAX_SS != 512)
#error "m460_sd_diskio: FatFs sector size must be 512"
#endif

static SDH_T *s_cfg_sdh;
static uint32_t s_cfg_src;

void m460_sd_diskio_config(SDH_T *sdh, uint32_t card_detect_src)
{
    s_cfg_sdh = sdh;
    s_cfg_src = card_detect_src;
}

DSTATUS disk_status(BYTE pdrv)
{
    if (pdrv != 0U)
    {
        return STA_NOINIT;
    }
    return (m460_sd_ready() != 0U) ? 0U : STA_NOINIT;
}

DSTATUS disk_initialize(BYTE pdrv)
{
    if ((pdrv != 0U) || (s_cfg_sdh == NULL))
    {
        return STA_NOINIT;
    }
    if (m460_sd_ready() != 0U)
    {
        return 0U;
    }
    m460_sd_close();
    return (m460_sd_open(s_cfg_sdh, s_cfg_src) == SPL_OK) ? 0U : STA_NOINIT;
}

static DRESULT sd_res(SPL_Status st)
{
    if (st == SPL_OK)
    {
        return RES_OK;
    }
    if (st == SPL_ERR_PARAM)
    {
        return RES_PARERR;
    }
    if (st == SPL_ERR_STATE)
    {
        return RES_NOTRDY;
    }
    return RES_ERROR;
}

DRESULT disk_read(BYTE pdrv, BYTE *buff, LBA_t sector, UINT count)
{
    if (pdrv != 0U)
    {
        return RES_PARERR;
    }
    return sd_res(m460_sd_read(buff, (uint32_t)sector, (uint32_t)count));
}

#if FF_FS_READONLY == 0
DRESULT disk_write(BYTE pdrv, const BYTE *buff, LBA_t sector, UINT count)
{
    if (pdrv != 0U)
    {
        return RES_PARERR;
    }
    return sd_res(m460_sd_write(buff, (uint32_t)sector, (uint32_t)count));
}
#endif

DRESULT disk_ioctl(BYTE pdrv, BYTE cmd, void *buff)
{
    if (pdrv != 0U)
    {
        return RES_PARERR;
    }
    if (m460_sd_ready() == 0U)
    {
        return RES_NOTRDY;
    }
    switch (cmd)
    {
    case CTRL_SYNC:
        return RES_OK; /* every write is finished (and its card status checked) when m460_sd_write returns */
    case GET_SECTOR_COUNT:
        if (buff == NULL)
        {
            return RES_PARERR;
        }
        *(LBA_t *)buff = (LBA_t)m460_sd_sector_count();
        return RES_OK;
    case GET_SECTOR_SIZE:
        if (buff == NULL)
        {
            return RES_PARERR;
        }
        *(WORD *)buff = (WORD)M460_SD_SECTOR;
        return RES_OK;
    case GET_BLOCK_SIZE:
        if (buff == NULL)
        {
            return RES_PARERR;
        }
        *(DWORD *)buff = 1U; /* erase block unknown */
        return RES_OK;
    default:
        return RES_PARERR;
    }
}
