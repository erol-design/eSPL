#ifndef SD_CARD_H
#define SD_CARD_H
/* SD memory card layer on the eSPL H7 SDMMC driver
 * (Docs/v0.10_SDMMC_CONTRACT.md U-3). Not part of the SPL: it may wait, bounded
 * by the caller time base (now_ms). One card per SDMMC instance, 1-bit
 * identification at <= 400 kHz, then 4-bit at the data clock. SDHC / SDXC
 * (block addressed) and SDSC (byte addressed, CMD16 = 512) cards, 512-byte
 * blocks. Out of scope: SPI mode, UHS (1.8 V), SDIO, MMC, write protection
 * switch, password lock.
 *
 * Caller duties before SD_Init: bus clock of the instance on and reset
 * released, kernel clock (RCC_SetSdmmcKernelSource), GPIO alternate functions
 * (CK, CMD, D0..D3 with pull-ups on CMD and D0..D3), card power. Buffers: word
 * aligned and reachable by the IDMA of the instance; with the D-cache on,
 * 32-byte aligned and a multiple of 32 bytes (the layer cleans before every
 * transfer and invalidates after a read). Errors are visible: no retry, no recovery
 * beyond the RM steps (CMD12 after a data error). */
#include "stm32h7_sdmmc.h"
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

typedef enum
{
    SD_OK = 0,
    SD_ERR_PARAM,       /* bad argument */
    SD_ERR_NO_CARD,     /* card_present() says no card, or CMD0 / CMD8 / ACMD41 got no
                           answer */
    SD_ERR_UNSUPPORTED, /* card answers but is not a usable SD memory card
                           (voltage, version, CSD structure) */
    SD_ERR_TIMEOUT,     /* a bounded wait of this layer ran out (ACMD41 ready, busy,
                           transfer state) */
    SD_ERR_CMD,         /* command error: response timeout or CRC, or an error bit in the
                           card status */
    SD_ERR_DATA,        /* data error: CRC, timeout, overrun / underrun, IDMA error */
    SD_ERR_DRIVER,      /* the SDMMC driver refused a call (SPL_ERR_PARAM /
                           SPL_ERR_STATE / SPL_BUSY): a layer or caller bug */
    SD_ERR_STATE        /* no usable card: SD_Init has not succeeded, or a transfer was
                           abandoned (SD_ERR_TIMEOUT with the data path still active):
                           reset the instance (RCC), then SD_Init again */
} SD_Result;

typedef struct
{
    SDMMC_TypeDef *instance;
    uint32_t ker_hz;                /* sdmmc_ker_ck (RCC_GetSdmmcKernelClock) */
    uint32_t data_hz;               /* data clock after identification, <= 25000000 (default
                                       speed) */
    uint32_t (*now_ms)(void);       /* free running millisecond counter, wraps */
    uint32_t (*card_present)(void); /* optional: 1 card in the slot, 0 empty; NULL: not checked */
    uint32_t cache;                 /* 1: clean / invalidate the D-cache around IDMA transfers */
    void *work;                     /* 64-byte status buffer for CMD6 (high speed): word aligned,
                                       IDMA-reachable, 32-byte aligned with the cache; needed only
                                       when data_hz > 25 MHz */
    uint32_t pre_erase;             /* 1: ACMD23 (SET_WR_BLK_ERASE_COUNT) before every multi-block
                                       write: the card may erase the blocks in advance */
} SD_Port;

typedef struct
{
    uint32_t rca;           /* relative card address (CMD3), already shifted to bits 31:16 */
    uint32_t ocr;           /* last ACMD41 response */
    uint32_t cid[4];        /* CMD2 response, RESP1..RESP4 */
    uint32_t csd[4];        /* CMD9 response, RESP1..RESP4 */
    uint32_t high_speed;    /* 1: switched to high speed (CMD6), bus up to 50 MHz */
    uint32_t high_capacity; /* 1: SDHC / SDXC (block address), 0: SDSC (byte
                               address) */
    uint32_t blocks;        /* capacity in 512-byte blocks */
    uint32_t bus_hz;        /* SDMMC_CK in use */
    uint32_t last_star;     /* STAR image of the last failed driver result (diagnosis) */
    uint32_t last_status;   /* last R1 card status */
} SD_Card;

/* Identification and setup: power on, CMD0, CMD8, ACMD41 (1 s), CMD2, CMD3,
 * CMD9, CMD7, ACMD6 (4 bit), CMD16 for SDSC, data clock. card is cleared first.
 */
SD_Result SD_Init(const SD_Port *port, SD_Card *card);
/* Reads count 512-byte blocks from block lba into buf (CMD17 / CMD18 + CMD12).
 */
SD_Result SD_ReadBlocks(const SD_Port *port, SD_Card *card, uint32_t lba, void *buf,
                        uint32_t count);
/* Writes count 512-byte blocks from buf to block lba (CMD24 / CMD25 + CMD12),
 * then waits until the card is back in the transfer state (CMD13, 1 s). */
SD_Result SD_WriteBlocks(const SD_Port *port, SD_Card *card, uint32_t lba, const void *buf,
                         uint32_t count);
/* CMD13: *status = R1 card status. */
SD_Result SD_GetCardStatus(const SD_Port *port, SD_Card *card, uint32_t *status);

/* Card self-description from the SD Status (ACMD13, 64 bytes) and the SCR (ACMD51, 8 bytes); SD
 * Physical Layer 4.10.2 and 5.6. Codes are kept as the card reports them. */
typedef struct
{
    uint32_t speed_class; /* SPEED_CLASS: 0 Class 0, 1 Class 2, 2 Class 4, 3 Class 6, 4 Class 10 */
    uint32_t uhs_grade;   /* UHS_SPEED_GRADE: 0 none, 1 U1 (10 MB/s), 3 U3 (30 MB/s) */
    uint32_t video_class; /* VIDEO_SPEED_CLASS: 0, 6, 10, 30, 60, 90 (V6..V90) */
    uint32_t au_size;     /* AU_SIZE code (1..15; 9 = 4 MB, 0xA = 8 MB, ...) */
    uint32_t bus_width;   /* DAT_BUS_WIDTH: 0 1 bit, 2 4 bit (current) */
    uint32_t sd_spec;     /* SCR SD_SPEC (0: 1.0, 1: 1.1, 2: 2.0 / 3.0 / 4 / 5+ with the next) */
    uint32_t sd_spec3;    /* SCR SD_SPEC3 */
    uint32_t sd_spec4;    /* SCR SD_SPEC4 */
    uint32_t sd_specx;    /* SCR SD_SPECX (5.xx and later) */
    uint32_t bus_widths;  /* SCR SD_BUS_WIDTHS: bit 0 1 bit, bit 2 4 bit */
} SD_Info;

/* ACMD13 + ACMD51 into port->work (needed: word aligned, IDMA reachable, >= 64 bytes). Card must be
 * initialized (SD_ERR_STATE otherwise). */
SD_Result SD_ReadInfo(const SD_Port *port, SD_Card *card, SD_Info *info);
/* Pure: capacity in 512-byte blocks from a CSD (RESP1..RESP4 order). 0: unknown
 * CSD structure. */
uint32_t SD_CsdBlocks(const uint32_t csd[4]);

#ifdef __cplusplus
}
#endif
#endif /* SD_CARD_H */
