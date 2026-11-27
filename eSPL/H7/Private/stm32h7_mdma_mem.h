#ifndef STM32H7_MDMA_MEM_H
#define STM32H7_MDMA_MEM_H
#include <stdint.h>
#include "stm32h7xx.h"
#include "stm32h7_rcc.h"
#include "stm32h7_dma_mem.h"

/* MDMA reach table (Docs/v0.4_MDMA_CONTRACT.md "Bellek ve cevre birimi erisimi"). Private header.
 * Reachability: RM0433 Rev 9 Table 3, MDMA - AXI and MDMA - AHBS columns (column assignment taken
 * from the pdftotext x positions): AXI reaches flash, AXI SRAM, QUADSPI, FMC, SRAM1..4, backup RAM,
 * AHB1 / APB1 / APB2 (D2), AHB3 / APB3 (D1), AHB4 / APB4 (D3) peripherals, NOT AHB2 peripherals;
 * AHBS reaches only ITCM and DTCM. Memory sizes come from stm32h7_dma_mem.h (DS12110 3.3.2).
 * Peripheral windows are the bus extents of RM0433 Table 8 (the last register block of each bus);
 * gaps inside a window are reserved addresses and end in TEIF, they are not rejected here.
 * External memory (QUADSPI / FMC windows) is not reachable through this table yet: PARAM. */

/* Region classes (Mdma_Class). */
#define MDMA_CLS_NONE 0U   /* not reachable, or crossing a region boundary */
#define MDMA_CLS_TCM 1U    /* ITCM / DTCM: AHBS port, SBUS / DBUS = 1, not cached */
#define MDMA_CLS_RAM 2U    /* cacheable RAM on the AXI port */
#define MDMA_CLS_FLASH 3U  /* flash window (source only; bank size checked with FLASH_GetSize) */
#define MDMA_CLS_PERIPH 4U /* D1 / D2 / D3 peripheral windows (Device memory) */

#define MDMA_TCM_REGION_COUNT 2U
static const DMA_MemRegion mdma_tcm_regions[MDMA_TCM_REGION_COUNT] = {
    {D1_ITCMRAM_BASE, DMA_ITCM_SIZE}, /* base 0: a valid address here (RM0433 2.3: ITCM-RAM at 0) */
    {D1_DTCMRAM_BASE, DMA_DTCM_SIZE},
};

#define MDMA_RAM_REGION_COUNT 4U
#define MDMA_RAM_REGION_D2 1U  /* SRAM1..3, one region */
#define MDMA_RAM_REGION_BKP 3U /* backup SRAM (needs RCC_AHB4ENR.BKPRAMEN) */
static const DMA_MemRegion mdma_ram_regions[MDMA_RAM_REGION_COUNT] = {
    {D1_AXISRAM_BASE, DMA_AXISRAM_SIZE},
    {D2_AHBSRAM_BASE, DMA_D2SRAM_SIZE},
    {D3_SRAM_BASE, DMA_SRAM4_SIZE}, /* SRAM4 (HW-001: CMSIS comment says backup SRAM) */
    {D3_BKPSRAM_BASE, DMA_BKPSRAM_SIZE},
};

/* Bus extents, RM0433 Table 8: APB1 ..0x4000D3FF (CAN message RAM), APB2 ..0x400177FF (HRTIM),
 * AHB1 ..0x400293FF (Ethernet MAC), APB3 ..0x50003FFF (WWDG1), AHB3 ..0x520093FF (RAMECC1), APB4
 * ..0x58006BFF, AHB4 ..0x580273FF. AHB2 (0x48020000..) is deliberately absent (Table 3). */
#define MDMA_PERIPH_WINDOW_COUNT 7U
static const DMA_MemRegion mdma_periph_windows[MDMA_PERIPH_WINDOW_COUNT] = {
    {D2_APB1PERIPH_BASE, 0xD400U}, {D2_APB2PERIPH_BASE, 0x7800U}, {D2_AHB1PERIPH_BASE, 0x9400U},
    {D1_APB1PERIPH_BASE, 0x4000U}, {D1_AHB1PERIPH_BASE, 0x9400U}, {D3_APB1PERIPH_BASE, 0x6C00U},
    {D3_AHB1PERIPH_BASE, 0x7400U},
};

/* The MDMA register block itself (0x52000000, 4 KB): not valid as a peripheral side or as the
 * acknowledge address (a channel writing its own configuration). */
#define MDMA_SELF_SIZE 0x1000U

#endif /* STM32H7_MDMA_MEM_H */
