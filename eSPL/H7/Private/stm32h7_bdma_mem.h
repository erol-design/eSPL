#ifndef STM32H7_BDMA_MEM_H
#define STM32H7_BDMA_MEM_H
#include <stdint.h>
#include "stm32h7xx.h"
#include "stm32h7_rcc.h"
#include "stm32h7_dma_mem.h"

/* BDMA (D3 domain) reach table (Docs/v0.4_BDMA_CONTRACT.md "Bellek ve cevre birimi erisimi").
 * Private header. Reachability: RM0433 Rev 9 section 2.1 text "BDMA transfers are limited to the D3
 * domain resources. It can access the internal SRAM4, backup RAM, and AHB4 and APB4 peripherals"
 * and Table 3 (BDMA row: SRAM4, backup RAM, AHB4, APB4; no AXI SRAM, no SRAM1..3, no flash, no
 * TCM). Memory regions and sizes come from stm32h7_dma_mem.h (CMSIS bases, DS12110 3.3.2).
 * Peripheral windows: RM0433 Table 8 (APB4 0x58000000-0x58006BFF, AHB4 0x58020000-0x580273FF). Gaps
 * inside a window are reserved addresses: a BDMA access there ends in TEIF (RM0433 16.4.7), it is
 * not rejected here (the window is the bus, not the register list). Any other address is
 * SPL_ERR_PARAM. */

/* RAM regions reachable by BDMA: cacheable in the default map (RM0433 Table 7), the 32-byte rule of
 * v0.3 applies unchanged. */
#define BDMA_RAM_REGION_COUNT 2U
#define BDMA_RAM_REGION_BKP 1U /* index of the backup SRAM entry (needs RCC_AHB4ENR.BKPRAMEN) */
static const DMA_MemRegion bdma_ram_regions[BDMA_RAM_REGION_COUNT] = {
    {D3_SRAM_BASE, DMA_SRAM4_SIZE}, /* SRAM4 (HW-001: CMSIS comment says backup SRAM) */
    {D3_BKPSRAM_BASE, DMA_BKPSRAM_SIZE},
};

/* D3 peripheral windows. */
#define BDMA_APB4_SIZE 0x6C00U /* 0x58000000-0x58006BFF */
#define BDMA_AHB4_SIZE 0x7400U /* 0x58020000-0x580273FF */
#define BDMA_PERIPH_WINDOW_COUNT 2U
static const DMA_MemRegion bdma_periph_windows[BDMA_PERIPH_WINDOW_COUNT] = {
    {D3_APB1PERIPH_BASE, BDMA_APB4_SIZE},
    {D3_AHB1PERIPH_BASE, BDMA_AHB4_SIZE},
};

/* BDMA and DMAMUX2 register blocks (0x58025400-0x58025BFF): not valid as a peripheral side
 * (a channel writing its own configuration). */
#define BDMA_SELF_SIZE 0x800U

#endif /* STM32H7_BDMA_MEM_H */
