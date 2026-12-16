/* Thin SD card wrapper over the patched M460 BSP SDH driver (KAPSAM_M46X.md row 20: "thin wrapper in the FatFs disk-I/O
 * layer"). It adds what the BSP contract lacks (ERR_CL_M46X_126, 127, 129):
 *   - one open instance at a time (SDH_Set_clock keeps one saved clock source for both hosts, 127);
 *   - sector range check against the card capacity, count 0 and NULL refused (126);
 *   - DMA buffer check: the SDH DMA reads / writes the caller buffer directly (DMASA); a buffer that is not 4-byte
 *     aligned or not in SRAM 0x2000_0000 .. 0x2007_FFFF goes sector by sector through an internal aligned buffer (126);
 *   - on every read / write error: CMD12 (stop) and CMD7 with RCA 0 (deselect), so the card leaves the data state (126);
 *   - after a write: CMD13 card status, error bits reported (126);
 *   - error flags cleared before each transfer (129).
 * The first error is returned and kept (m460_sd_last_bsp_error); there is no retry and no recovery.
 * The application calls m460_sd_irq(SDHx) from SDHx_IRQHandler: the BSP transfer waits for SDx.DataReadyFlag, which only
 * the interrupt sets (vendor sample SDH_FATFS). Contract: eSPL/M467/SDH/Docs/SD_CONTRACT_M460.md. */
#ifndef M460_SD_H
#define M460_SD_H

#include <stdint.h>
#include "NuMicro.h"
#include "spl_status.h"

#define M460_SD_SECTOR 512U

/* R1 card status error bits checked after a write: OUT_OF_RANGE 31, ADDRESS_ERROR 30, BLOCK_LEN_ERROR 29, ERASE_SEQ 28,
 * ERASE_PARAM 27, WP_VIOLATION 26, LOCK_UNLOCK_FAILED 24, COM_CRC_ERROR 23, ILLEGAL_COMMAND 22, CARD_ECC_FAILED 21,
 * CC_ERROR 20, ERROR 19, CSD_OVERWRITE 16, AKE_SEQ_ERROR 3 (SD Physical Layer 4.10.1). */
#define M460_SD_R1_ERRORS 0xFDF90008UL

/* Opens sdh (SDH0 or SDH1) with the BSP card detect source (CardDetect_From_GPIO / CardDetect_From_DAT3) and probes the
 * card. SPL_ERR_PARAM: other pointer or source. SPL_ERR_STATE: another instance is open. SPL_ERR_HW: no card, probe
 * failed or capacity 0 (BSP code in m460_sd_last_bsp_error). The SDH clock, pins and the IRQ are the caller's. */
SPL_Status m460_sd_open(SDH_T *sdh, uint32_t card_detect_src);

/* Closes the open instance (state only; the BSP has no close for one host). */
void m460_sd_close(void);

/* Card present and probed. */
uint32_t m460_sd_ready(void);

/* Total 512-byte sectors of the open card (0 when not open). */
uint32_t m460_sd_sector_count(void);

/* count sectors from sector into / from buf. SPL_ERR_PARAM: NULL, count 0, range beyond the card. SPL_ERR_STATE: not
 * open or card removed. SPL_ERR_HW: BSP transfer error or card status error (stop + deselect sent). */
SPL_Status m460_sd_read(uint8_t *buf, uint32_t sector, uint32_t count);
SPL_Status m460_sd_write(const uint8_t *buf, uint32_t sector, uint32_t count);

/* BSP return code of the last failed BSP call (0 = none); card status of the last write check. */
uint32_t m460_sd_last_bsp_error(void);
uint32_t m460_sd_last_card_status(void);

/* Interrupt part (vendor sample): block done sets DataReadyFlag; card removal clears the card state; CRC / time-out flags
 * cleared (the transfer itself reports them). */
void m460_sd_irq(SDH_T *sdh);

/* FatFs disk I/O (m460_sd_diskio.c, physical drive 0): instance and card detect source used by disk_initialize. */
void m460_sd_diskio_config(SDH_T *sdh, uint32_t card_detect_src);

#endif /* M460_SD_H */
