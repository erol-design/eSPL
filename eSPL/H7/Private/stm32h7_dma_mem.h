#ifndef STM32H7_DMA_MEM_H
#define STM32H7_DMA_MEM_H
#include <stdint.h>
#include "stm32h7xx.h"
#include "stm32h7_rcc.h"

/* DMA1/DMA2 memory region table (Docs/v0.3_DMA_CONTRACT.md "Bellek bolgeleri"). Private header.
 * Bases: CMSIS stm32h743xx.h v1.10.7. Sizes: DS12110 Rev 11 section 3.3.2 (STM32H743xI/G).
 * Reachability: RM0433 Rev 9 Table 3 (DMA1/DMA2 MEM and PERIPH ports reach AXI SRAM, SRAM1..3,
 * SRAM4, backup RAM, flash and every peripheral bus, not ITCM/DTCM). Attributes and boundaries:
 * RM0433 Table 7 (RAM area Normal write-back write-allocate, Code area write-through, peripherals
 * 0x40000000-0x5FFFFFFF Device). Flash bank size comes from FLASH_GetSize at run time (HW-006).
 * Any address outside these regions (ITCM, DTCM, system memory, FMC, QUADSPI, reserved, the CMSIS
 * D2_AXISRAM_BASE 0x10000000 that RM0433 Table 7 does not show) is SPL_ERR_PARAM. */

#define DMA_KB(x) ((uint32_t)(x) * 1024U)
#define DMA_MB(x) (DMA_KB(x) * 1024U)

/* DS12110 3.3.2 */
#define DMA_AXISRAM_SIZE DMA_KB(512U)
#define DMA_SRAM1_SIZE DMA_KB(128U)
#define DMA_SRAM2_SIZE DMA_KB(128U)
#define DMA_SRAM3_SIZE DMA_KB(32U)
#define DMA_D2SRAM_SIZE (DMA_SRAM1_SIZE + DMA_SRAM2_SIZE + DMA_SRAM3_SIZE)
#define DMA_SRAM4_SIZE DMA_KB(64U)
#define DMA_BKPSRAM_SIZE DMA_KB(4U)
#define DMA_ITCM_SIZE DMA_KB(64U)
#define DMA_DTCM_SIZE DMA_KB(128U)
/* RM0433 Table 7: peripherals 0x40000000-0x5FFFFFFF */
#define DMA_PERIPH_WINDOW_SIZE DMA_MB(512U)

typedef struct
{
    uint32_t base;
    uint32_t size;
} DMA_MemRegion;

/* RAM regions reachable by DMA1/2: cacheable in the default map, 32-byte rule always applies. */
#define DMA_RAM_REGION_COUNT 4U
#define DMA_RAM_REGION_D2 1U /* index of SRAM1..3 (one region, contiguous in Table 7) */
static const DMA_MemRegion dma_ram_regions[DMA_RAM_REGION_COUNT] = {
    {D1_AXISRAM_BASE, DMA_AXISRAM_SIZE},
    {D2_AHBSRAM_BASE, DMA_D2SRAM_SIZE},
    {D3_SRAM_BASE, DMA_SRAM4_SIZE}, /* SRAM4 (HW-001: CMSIS comment says backup SRAM) */
    {D3_BKPSRAM_BASE, DMA_BKPSRAM_SIZE},
};

/* D2 SRAM banks: RM0433 8.5.9 "If the CPU wants to use memories located into D2 domain (SRAM1,
 * SRAM2 and SRAM3), it has to enable them" (RCC_AHB2ENR SRAMxEN, 8.7.42). */
typedef struct
{
    uint32_t base;
    uint32_t size;
    RCC_PeriphId clock;
} DMA_D2Bank;

#define DMA_D2_BANK_COUNT 3U
static const DMA_D2Bank dma_d2_banks[DMA_D2_BANK_COUNT] = {
    {D2_AHBSRAM_BASE, DMA_SRAM1_SIZE, RCC_PERIPH_SRAM1},
    {D2_AHBSRAM_BASE + DMA_SRAM1_SIZE, DMA_SRAM2_SIZE, RCC_PERIPH_SRAM2},
    {D2_AHBSRAM_BASE + DMA_SRAM1_SIZE + DMA_SRAM2_SIZE, DMA_SRAM3_SIZE, RCC_PERIPH_SRAM3},
};

/* Flash: separate regions per bank (separate AXI slaves in Table 3; not contiguous on xG). The
 * window below decides whether FLASH_GetSize is needed at all. */
#define DMA_FLASH_WINDOW_BASE FLASH_BANK1_BASE
#define DMA_FLASH_WINDOW_LAST FLASH_END

#endif /* STM32H7_DMA_MEM_H */
