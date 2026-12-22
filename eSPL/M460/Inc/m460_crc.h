#ifndef M460_CRC_H
#define M460_CRC_H
#include <stddef.h>
#include <stdint.h>
#include "m460_device.h"
#include "m460_status.h"

/* CRC driver: 8, 16 and 32 bit checksums with a free polynomial (TRM M463/M467 Rev 1.03
 * section 6.39, Docs/v0.1_CRC_CONTRACT.md).
 *
 * Bring-up: CLK_PERIPH_CRC clock, CRC_Init, CRC_Update for each part of the data, CRC_GetValue.
 * CRC_Restart begins the next message with the same setting.
 *
 * The parameters have the meaning of the usual CRC catalogues (width, poly, init, refin, refout);
 * xorout is 0 or all ones. Catalogue check values of 11 algorithms are verified on the board.
 *
 * There is one CRC unit with one running value: a calculation belongs to one context from CRC_Init
 * or CRC_Restart to CRC_GetValue. An interrupt handler that needs a CRC in between uses software.
 * Not in v0.1: saving a calculation, complement of the input, other xorout values.
 *
 * No PDMA feed: the PDMA cannot keep the destination fixed in a memory to memory transfer (TRM
 * PDMA_DSCT_CTL.DAINC) and the CRC unit has no request of its own.
 *
 * Check level: NULL and module clock checks are FULL only. Values and the state of the unit are
 * checked at every level. */

typedef struct
{
    uint32_t width;      /* 8, 16 or 32 */
    uint32_t polynomial; /* normal form without the top bit: 0x04C11DB7, 0x8005, 0x07 */
    uint32_t seed;       /* init, not reflected */
    uint8_t reflectIn;   /* 1: each byte LSB first */
    uint8_t reflectOut;  /* 1: result reflected */
    uint8_t invertOut;   /* 1: result XOR all ones */
} CRC_InitTypeDef;

#ifdef __cplusplus
extern "C"
{
#endif

/* CRC-32 of Ethernet and ZIP: 32, 0x04C11DB7, 0xFFFFFFFF, all three options 1.
 * PARAM: config is NULL (FULL).
 * Caller: none */
/* Level: PARAM[F] */
SPL_Status CRC_StructInit(CRC_InitTypeDef *config);

/* Sets the algorithm and starts a message. A running calculation is lost.
 * PARAM: config is NULL (FULL); width is not 8, 16, 32; polynomial or seed is wider than width;
 * polynomial without x^0 (bit 0), as a reflected constant would be; an option is not 0 or 1.
 * STATE: the module clock is off (FULL).
 * HW: the setting does not read back.
 * State on failure: PARAM and STATE write nothing. HW: no algorithm is set.
 * Caller: no other context calculates. */
/* Level: PARAM[F,r] STATE[F] HW[r] */
SPL_Status CRC_Init(const CRC_InitTypeDef *config);

/* Starts the next message with the same setting.
 * STATE: the module clock is off (FULL); CRC_Init was not called.
 * Caller: no other context calculates. */
/* Level: STATE[F,r] */
SPL_Status CRC_Restart(void);

/* Adds length bytes. length 0 is SPL_OK and changes nothing.
 * PARAM: data is NULL with length above 0 (FULL).
 * STATE: the module clock is off (FULL); CRC_Init was not called.
 * Caller: data is readable for length bytes; duration about 10 core cycles per byte. */
/* Level: PARAM[F] STATE[F,r] */
SPL_Status CRC_Update(const void *data, uint32_t length);

/* Result of the bytes so far; the message may go on.
 * PARAM: value is NULL (FULL).
 * STATE: the module clock is off (FULL); CRC_Init was not called.
 * Caller: none */
/* Level: PARAM[F] STATE[F,r] */
SPL_Status CRC_GetValue(uint32_t *value);

#ifdef __cplusplus
}
#endif

#endif /* M460_CRC_H */
