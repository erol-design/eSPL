/* H735_SdBench: SDMMC v0.10 bench on the STM32H735G-DK (Docs/v0.10_SDMMC_CONTRACT.md, "H735G-DK
 * tezgahi"). NOT a product image: the STM32H735 (DEV_ID 0x483) is not a supported device of this
 * library. The bench runs the IP-identical SDMMC, GPIO and CACHE drivers and the SD card layer; the
 * supply and the clock tree are set here with plain register writes for the H735 (RM0468), because
 * the library PWR / RCC code is written for the H743 (PWR_CR3 bit 2 is SCUEN there, SDEN here).
 *
 * Board (UM2679 Rev 7): microSD CN2 on SDMMC1, PC8..PC11 = D0..D3, PC12 = CK, PD2 = CMD, AF12
 * (HW-1010: confirm with the data sheet); card detect PF5, low = card in; card supply fixed 3.3 V.
 * Supply: Direct SMPS (UM2679 6.4.4 default; the factory firmware wrote PWR_CR3 = 0x00010044). A
 * wrong supply value locks the board out of SWD (recovery: SW1 BOOT0 = 1, erase flash).
 *
 * Results: the structure `bench` (read with the debugger; address in the map file). Steps that
 * write to the card are compiled in only with BENCH_WRITE_TESTS = 1 (raw blocks near the end of
 * the card, FatFs file) and BENCH_MKFS = 1 (f_mkfs: new partition table and FAT, the whole card
 * content is lost; U-7, U-8: only with the user's approval). The committed project builds the
 * read-only image (both 0): flash it back after a write run, or every reset rewrites the card. */
#include "stm32h7xx.h"
#include "stm32h7_status.h"
#include "stm32h7_rcc.h"
#include "stm32h7_cache.h"
#include "stm32h7_sdmmc.h"
#include "sd_card.h"
#include "ff.h"

/* ---- H735 register values (RM0468 Rev 3) ---- */
#define H735_PWR_CR3 (*(volatile uint32_t *)0x5802480CUL)
#define H735_PWR_CSR1 (*(volatile uint32_t *)0x58024804UL)
#define H735_CR3_SUPPLY_MASK 0x3FUL /* SDLEVEL 5:4, SDEXTHP 3, SDEN 2, LDOEN 1, BYPASS 0 */
#define H735_CR3_DIRECT_SMPS                                                                       \
    0x04UL /* Table 30 ID 2: SDEN = 1, LDOEN = 0, BYPASS = 0, SDEXTHP = 0, SDLEVEL = 00 */
#define H735_CSR1_ACTVOSRDY (1UL << 13U)

#define BENCH_REV 20U /* bench image revision (bench.version low byte) */

#ifndef BENCH_WRITE_TESTS
#define BENCH_WRITE_TESTS 0
#endif
/* sdmmc_ker_ck: 50 (default: SDMMC_CK 50 MHz with CLKDIV = 0, no divider) or 100 (CLKDIV = 1,
 * 50 % duty cycle; 100 MHz is the VOS3 limit of the SDMMC kernel clock) */
#ifndef BENCH_SDMMC_KER_MHZ
#define BENCH_SDMMC_KER_MHZ 50U
#endif
#if (BENCH_SDMMC_KER_MHZ != 50U) && (BENCH_SDMMC_KER_MHZ != 100U)
#error "BENCH_SDMMC_KER_MHZ: 50 or 100"
#endif

/* BENCH_FAULT_TEST = 1: fault handler test image (CCL-2 WDG-05a / 05b / 12). After the card setup
 * it prepares an IDMA transfer and raises a fault of the type in RTC_BKP3R (1 BusFault: read of the
 * disabled FMC bank, 2 UsageFault: divide by zero, 3 UsageFault: undefined instruction; 0 = 1).
 * RTC backup registers (kept over a system reset): BKP0 state (0 arm, 0xFA17000t fault raised,
 * 0xD0E done), BKP1 fault code, BKP2 CFSR, written by the handler before its reset. */
#ifndef BENCH_FAULT_TEST
#define BENCH_FAULT_TEST 0
#endif
/* BENCH_IDMA_TEST = 1: deliberate IDMA transfer error (contract HW-1006). A single-block read is
 * prepared with a valid AXI SRAM buffer, then IDMABASE0R is overwritten with an address SDMMC1
 * cannot reach (k = 0: DTCM 0x20010000, k = 1: SRAM1 0x30000000; RM0468 2.1.6) - a test-only
 * write past the region check of SDMMC_PrepareData. Records what the driver reports, then whether
 * the card and the instance still work (CMD13, normal read). Reads only, writes nothing to the
 * card. */
#ifndef BENCH_IDMA_TEST
#define BENCH_IDMA_TEST 0
#endif
#define FT_BKP(n) (*(volatile uint32_t *)(0x58004050UL + (4UL * (n)))) /* RTC_BKPnR (RM0468) */
/* Every build: the fault handler leaves BKP1 code, BKP2 CFSR, BKP4 FLASH_SR, BKP5 FLASH_ECC_FAR;
 * the next boot copies them to bench.ft_prev_* and clears them (CCL-2 WDG-05b). */
#define H735_FLASH_SR (*(volatile uint32_t *)0x52002010UL)      /* RM0468: FLASH_SR */
#define H735_FLASH_ECC_FAR (*(volatile uint32_t *)0x52002060UL) /* FLASH_ECC_FAR */
#define H735_FLASH_SR_DBECCERR (1UL << 26U)
#define FT_ARMED 0xFA170000UL
#define FT_DONE 0x00000D0EUL

/* BENCH_CREATE_FILE = 1: writes the text file "hello.txt" to the root of the FAT32 volume
 * (lower-case name kept with the long file name support), reads it back and compares. Writes
 * nothing else. */
#ifndef BENCH_CREATE_FILE
#define BENCH_CREATE_FILE 0
#endif

#ifndef BENCH_MKFS
#define BENCH_MKFS 0
#endif
/* BENCH_MKFS_EXFAT = 1 (with BENCH_MKFS and FF_FS_EXFAT = 1): f_mkfs makes exFAT instead of FAT32 */
#ifndef BENCH_MKFS_EXFAT
#define BENCH_MKFS_EXFAT 0
#endif
#define BENCH_TEST_LBA_FROM_END                                                                    \
    64U /* raw test blocks near the end of the card, away from the FAT and the partition table */

typedef struct
{
    uint32_t step;           /* last step reached */
    uint32_t idcode;         /* DBGMCU_IDCODE */
    uint32_t pwr_cr3;        /* after the supply step */
    uint32_t supply_ok;      /* 1: ACTVOSRDY within the budget */
    uint32_t pll1_ok;        /* 1: PLL1 locked */
    uint32_t ker_hz;         /* sdmmc_ker_ck */
    uint32_t spl_fail;       /* first failing SPL call code (step number), 0 none */
    uint32_t spl_status;     /* its SPL_Status */
    uint32_t card_detect;    /* PF5 level: 0 card in */
    uint32_t init_result;    /* SD_Result of SD_Init */
    uint32_t init_star;      /* card.last_star after SD_Init */
    uint32_t no_detect_star; /* STAR of the CMD8 attempt without card detect (CK / CMD path check
                                without a card) */
    uint32_t blocks;         /* card capacity in blocks */
    uint32_t high_capacity;
    uint32_t bus_hz;
    uint32_t cid0;
    uint32_t read0_result; /* SD_ReadBlocks block 0 */
    uint32_t mbr_sig;      /* bytes 510..511 of block 0 */
    uint32_t raw_result;   /* write / read back / compare of the raw test blocks (only with
                              BENCH_WRITE_TESTS = 1) */
    uint32_t raw_errors;   /* mismatching bytes */
    uint32_t raw_ms;       /* time of the raw test */
    uint32_t fat_result;   /* FatFs: f_mount / f_open / f_write / f_read / compare, FRESULT of the
                              first failure, 0 OK */
    uint32_t fat_step;
    uint32_t done;     /* 0xD0E: finished */
    uint32_t nonzero0; /* non-zero bytes in block 0 */
    uint32_t
        read_part; /* SD_ReadBlocks of block 8192 (usual first partition of an SD formatted card) */
    uint32_t sig_part;     /* bytes 510..511 of block 8192 */
    uint32_t mount_result; /* FRESULT of a read-only f_mount (no write) */
    uint32_t multi_result; /* SD_ReadBlocks of 16 blocks from 0 (CMD18 + CMD12) */
    uint32_t multi_match;  /* 1: block 0 of the multi read equals the single read */
    uint32_t mkfs_result;  /* FRESULT of f_mkfs (BENCH_MKFS) */
    uint32_t mkfs_ms;      /* its duration */
    uint32_t version;      /* (SPL major << 24) | (minor << 16) | (patch << 8) | BENCH_REV */
    uint32_t fault_code;   /* 0 none; 1 NMI, 2 HardFault, 3 MemManage, 4 BusFault, 5 UsageFault */
    uint32_t fault_cfsr;   /* SCB->CFSR at the fault */
    uint32_t fault_hfsr;   /* SCB->HFSR */
    uint32_t fault_bfar;   /* SCB->BFAR (valid when CFSR.BFARVALID) */
    uint32_t spd_result;   /* first failing SD_Result of the speed test, 0 OK */
    uint32_t spd_rd64;     /* TIM2 ticks (64 MHz) to read 1 MiB in 64 KiB transfers */
    uint32_t spd_rd8;      /* ... in 8 KiB transfers */
    uint32_t spd_rd1;      /* ... 256 KiB in 512-byte single-block transfers */
    uint32_t spd_wr64;     /* write 1 MiB in 64 KiB transfers (BENCH_WRITE_TESTS) */
    uint32_t spd_wr8;      /* write 1 MiB in 8 KiB transfers (BENCH_WRITE_TESTS) */
    uint32_t spd_wr1;      /* write 256 KiB in 512-byte transfers (BENCH_WRITE_TESTS) */
    uint32_t spd_wr64_pre; /* as spd_wr64 with ACMD23 pre-erase */
    uint32_t spd_wr8_pre;  /* as spd_wr8 with ACMD23 pre-erase */
    uint32_t
        fat_spd_result; /* first failing FRESULT (or 0x100 + mismatch) of the FatFs speed test */
    uint32_t fat_wr0;   /* f_write 1 MiB (16 x 64 KiB) + f_close, disk I/O mode 0 (bounce 8 KiB) */
    uint32_t fat_rd0;   /* f_read 1 MiB, mode 0 (bounce 1 block) */
    uint32_t fat_wr1;   /* mode 1: zero copy for IDMA-reachable buffers, else 64 KiB bounce */
    uint32_t fat_rd1;   /* mode 1 */
    uint32_t fat_wr2;   /* mode 1 + ACMD23 pre-erase */
    uint32_t info_result;    /* SD_ReadInfo */
    uint32_t speed_class;    /* SD Status SPEED_CLASS code (4 = Class 10) */
    uint32_t uhs_grade;      /* 1 = U1, 3 = U3 */
    uint32_t video_class;    /* V class */
    uint32_t au_size;        /* AU_SIZE code */
    uint32_t scr_spec;       /* (sd_spec << 12) | (spec3 << 8) | (spec4 << 4) | specx */
    uint32_t bus_widths;     /* SCR SD_BUS_WIDTHS */
    uint32_t tran_speed;     /* CSD TRAN_SPEED byte as read before the CMD6 switch */
    uint32_t ft_type;        /* BENCH_FAULT_TEST: fault type raised this boot (0 none) */
    uint32_t ft_rsr;         /* RCC_RSR at boot (flags then cleared) */
    uint32_t ft_reboot;      /* 1: this boot follows a fault of this image (BKP0 was armed) */
    uint32_t ft_prev_code;   /* BKP1: fault code written by the handler before its reset */
    uint32_t ft_prev_cfsr;   /* BKP2: CFSR written by the handler */
    uint32_t ft_idma;        /* SDMMC1 IDMACTRLR just before the fault (1: transfer prepared) */
    uint32_t fault_flash_sr; /* FLASH_SR at the fault (DBECCERR bit 26: flash ECC double error) */
    uint32_t fault_ecc_far;  /* FLASH_ECC_FAR at the fault */
    uint32_t ft_prev_flash;  /* BKP4: FLASH_SR of the previous boot's fault */
    uint32_t
        file_result;    /* BENCH_CREATE_FILE: FRESULT of the first failure (0x100: compare), 0 OK */
    uint32_t file_size; /* f_size of hello.txt after the write */
    uint32_t ft_prev_far; /* BKP5: FLASH_ECC_FAR of the previous boot's fault */
    /* BENCH_IDMA_TEST, index k: 0 DTCM, 1 SRAM1 */
    uint32_t it_prep[2];    /* SDMMC_PrepareData result (valid buffer) */
    uint32_t it_cmd[2];     /* SDMMC_GetCommandResult of CMD17 */
    uint32_t it_data[2];    /* SDMMC_GetDataResult (expected SPL_ERR_HW) */
    uint32_t it_star[2];    /* its STAR image (expected IDMATE bit 27) */
    uint32_t it_sta_end[2]; /* STAR after the wait (DPSMACT bit 12: data path still active) */
    uint32_t it_cancel[2];  /* SDMMC_CancelData result */
    uint32_t it_cst[2];     /* SD_GetCardStatus result afterwards */
    uint32_t it_r1[2];      /* its R1 card status (state bits 12:9, 4 = tran) */
    uint32_t it_read[2];    /* SD_ReadBlocks right afterwards (instance not reset) */
    uint32_t it_reinit[2];  /* SD_Init after an RCC reset of SDMMC1 (only when the cancel failed) */
    uint32_t it_read2[2];   /* SD_ReadBlocks after that recovery (expected SD_OK) */
    /* rev 13 (CCL-2 FatFs review) */
    uint32_t au_blocks;       /* GET_BLOCK_SIZE answer: AU in 512-byte blocks (1: unknown) */
    uint32_t disk_reinit;     /* disk_initialize calls that ran SD_Init again */
    uint32_t disk_reinit_res; /* SD_Result of the last of them */
    uint32_t stack_used;      /* stack high water mark in bytes (painted stack, CCL-2 YAP-06) */
    uint32_t stack_guard_bad; /* 1: the lowest STACK_GUARD_BYTES of the stack were written */
    /* rev 14: BENCH_FS_TESTS (FatFs on the card: injected disk errors, endurance, timing) */
    uint32_t dcache;         /* 1: D-cache on and SD_Port.cache = 1 (BENCH_DCACHE) */
    uint32_t fs_step;        /* last FsTests step reached */
    uint32_t fs_free0;       /* free clusters before the tests (full FAT scan) */
    uint32_t fs_scan_ms;     /* full FAT scan (f_getfree without FSInfo) */
    uint32_t fs_mount_ms;    /* f_mount */
    uint32_t ft_wr_total;    /* disk_write calls of one fault scenario */
    uint32_t ft_wr_runs;     /* injected write errors */
    uint32_t ft_wr_silent;   /* ... the scenario saw no FatFs error (must be 0) */
    uint32_t ft_rd_total;    /* disk_read calls of one fault scenario */
    uint32_t ft_rd_runs;     /* injected read errors */
    uint32_t ft_rd_silent;   /* ... the scenario saw no FatFs error (must be 0) */
    uint32_t ft_remount_bad; /* remount after an injection failed */
    uint32_t ft_leak_runs;   /* injections after which free clusters were lost (counted) */
    uint32_t ft_leak_clst;   /* lost clusters in total */
    uint32_t ft_clean_bad;   /* clean scenario (no injection) reported an error or lost clusters */
    uint32_t en_iter;        /* endurance: files written and verified */
    uint32_t en_bytes_k;     /* ... KiB written */
    uint32_t en_errors;      /* ... FatFs errors */
    uint32_t en_mismatch;    /* ... bytes read back different */
    uint32_t en_leak;        /* ... free clusters lost after deleting everything */
    uint32_t en_ms;          /* ... duration */
    /* rev 15: BENCH_PULL_TEST (card pulled / power cut while writing, by hand) */
    uint32_t pl_state;      /* 1 boot check, 2 writing, 3 waiting for a card, 4 remounting */
    uint32_t pl_boot_files; /* files found at boot / after a remount with valid content */
    uint32_t pl_boot_empty; /* ... with size 0 (the file being written when power went) */
    uint32_t pl_boot_bad;   /* ... with a size but wrong content (must stay 0) */
    uint32_t pl_written;    /* files written and closed without error since boot */
    uint32_t pl_errors;     /* FatFs errors while writing (expected when the card is pulled) */
    uint32_t pl_last_err;   /* last of them */
    uint32_t pl_removed;    /* card removals seen on the detect pin */
    uint32_t pl_recovered;  /* successful remounts after a removal or an error */
    uint32_t pl_mount_fail; /* remount attempts that failed */
    uint32_t pl_verify_ok;  /* files checked after a remount: content valid */
    uint32_t pl_verify_bad; /* ... content wrong (must stay 0) */
    uint32_t pl_seq;        /* sequence number of the last file started */
    /* kept in RTC backup registers 6..10 over resets (counted since the first boot of this image) */
    uint32_t pl_bkp_boots;   /* boots of the pull test image */
    uint32_t pl_bkp_removed; /* removals seen, all boots */
    uint32_t pl_bkp_recov;   /* remounts, all boots */
    uint32_t pl_bkp_state;   /* pl_state when the previous boot ended (3 / 4: during card insertion) */
    uint32_t pl_bkp_ok;      /* files checked valid, all boots and remounts */
    uint32_t pl_bkp_empty;   /* ... size 0 */
    uint32_t pl_bkp_bad;     /* ... wrong content (must stay 0) */
    uint32_t pl_bkp_up_ms;   /* previous boot: ms since boot or the last remount when it went down */
    uint32_t pl_bkp_up_files; /* previous boot: files written in that time */
    uint32_t pl_log_boots;   /* PL/LOG.BIN on the card (survives a power cut): boots logged before this one */
    uint32_t pl_log_ok;      /* ... files valid at those boots */
    uint32_t pl_log_empty;   /* ... size 0 */
    uint32_t pl_log_bad;     /* ... wrong content (must stay 0) */
    uint32_t pl_log_res;     /* FRESULT of the log update */
    /* rev 19: volume made by f_mkfs (BENCH_MKFS), read back with f_mount */
    uint32_t mk_mount;   /* FRESULT of f_mount after f_mkfs */
    uint32_t mk_type;    /* FS_FAT12 1, FS_FAT16 2, FS_FAT32 3 */
    uint32_t mk_part;    /* partition start LBA (MBR entry 1) */
    uint32_t mk_volbase; /* volume start LBA */
    uint32_t mk_fatbase; /* FAT start LBA */
    uint32_t mk_fatsize; /* sectors per FAT */
    uint32_t mk_nfats;   /* number of FATs */
    uint32_t mk_data;    /* data area start LBA (cluster 2) */
    uint32_t mk_csize;   /* sectors per cluster */
    uint32_t mk_nclst;   /* clusters */
    uint32_t mk_free;    /* free clusters (f_getfree) */
    uint32_t mk_aligned; /* 1: data area start is a multiple of au_blocks */
} Bench;

volatile Bench bench;

static volatile uint32_t ms_ticks;

/* Fault handlers (CCL-2 WDG-05a / 05b / 12; a flash ECC double error arrives here as a bus fault,
 * FL-18a): leave a trace in `bench`, stop the SDMMC data path, then reset - except under a
 * debugger, where the core waits so that the trace can be read (the reset would clear .bss). */
static void Fault(uint32_t code)
{
    bench.fault_code = code;
    bench.fault_cfsr = SCB->CFSR;
    bench.fault_hfsr = SCB->HFSR;
    bench.fault_bfar = SCB->BFAR;
    /* a flash ECC double error reaches here as a bus fault: name it (CCL-2 FL-18a) */
    bench.fault_flash_sr = H735_FLASH_SR;
    bench.fault_ecc_far = H735_FLASH_ECC_FAR;
    if ((bench.fault_flash_sr & H735_FLASH_SR_DBECCERR) != 0U)
    {
        code |= 0x100U;
        bench.fault_code = code;
    }
    RCC->AHB3RSTR |= RCC_AHB3RSTR_SDMMC1RST; /* no IDMA transfer runs on after the fault */
    FT_BKP(1U) = code; /* kept over the reset (backup domain enabled at boot) */
    FT_BKP(2U) = bench.fault_cfsr;
    FT_BKP(4U) = bench.fault_flash_sr;
    FT_BKP(5U) = bench.fault_ecc_far;
    __DSB();
    if ((CoreDebug->DHCSR & CoreDebug_DHCSR_C_DEBUGEN_Msk) == 0U)
    {
        NVIC_SystemReset();
    }
    for (;;)
    {
    }
}

void NMI_Handler(void)
{
    Fault(1U);
}

void HardFault_Handler(void)
{
    Fault(2U);
}

void MemManage_Handler(void)
{
    Fault(3U);
}

void BusFault_Handler(void)
{
    Fault(4U);
}

void UsageFault_Handler(void)
{
    Fault(5U);
}

void SysTick_Handler(void)
{
    ms_ticks++;
}

static uint32_t NowMs(void)
{
    return ms_ticks;
}

static uint32_t CardPresent(void)
{
    return ((GPIOF->IDR & (1UL << 5U)) == 0U) ? 1U : 0U;
}

/* IDMA buffers in AXI SRAM (SDMMC1 reaches only the AXI matrix): the first 128 KB exist in every
 * TCM_AXI_SHARED setting. Linker: IRAM2 0x24000000 is not used by the project, so these raw
 * addresses do not collide with linker data. */
#define AXI_BUF0 ((uint8_t *)0x24000000UL)
#define AXI_BUF1 ((uint8_t *)0x24004000UL)
#define AXI_BUF2 ((uint8_t *)0x24008000UL)
#define SPD_BUF ((uint8_t *)0x24000000UL) /* 64 KiB, overlaps the buffers above (used alone) */
#define SPD_TOTAL_BLOCKS 2048U            /* 1 MiB */
#define SPD_SINGLE_BLOCKS 512U            /* 256 KiB */
#define SPD_FROM_END 8192U                /* test area: 4 MiB before the end of the card */
#define DISK_BOUNCE_ADDR 0x24010000UL     /* 64 KiB bounce buffer of the disk I/O */
#define DISK_BOUNCE ((uint8_t *)DISK_BOUNCE_ADDR)
#define DISK_BOUNCE_BLOCKS 128U
#define AXI_REACH_FIRST 0x24000000UL /* first 128 KiB of AXI SRAM: reachable by SDMMC1 */
#define AXI_REACH_END 0x24020000UL
_Static_assert((DISK_BOUNCE_ADDR >= AXI_REACH_FIRST) &&
                   ((DISK_BOUNCE_ADDR + (DISK_BOUNCE_BLOCKS * 512UL)) <= AXI_REACH_END),
               "the bounce buffer must lie in the IDMA-reachable AXI SRAM");
#define RAW_BLOCKS 16U

static void Fail(uint32_t code, SPL_Status st)
{
    if (bench.spl_fail == 0U)
    {
        bench.spl_fail = code;
        bench.spl_status = (uint32_t)st;
    }
}

/* Direct SMPS, once (PWR_CR3 lower byte is written once after POR; the same value again is
 * harmless). */
static void SupplyInit(void)
{
    uint32_t n;
    uint32_t cr3 = H735_PWR_CR3;

    if ((cr3 & H735_CR3_SUPPLY_MASK) != H735_CR3_DIRECT_SMPS)
    {
        H735_PWR_CR3 = (cr3 & ~H735_CR3_SUPPLY_MASK) | H735_CR3_DIRECT_SMPS;
    }
    for (n = 0U; n < 1000000U; n++)
    {
        if ((H735_PWR_CSR1 & H735_CSR1_ACTVOSRDY) != 0U)
        {
            bench.supply_ok = 1U;
            break;
        }
    }
    bench.pwr_cr3 = H735_PWR_CR3;
}

/* ck_sys stays on HSI 64 MHz (VOS3, no VOS change). PLL1 from HSI: M = 4 (16 MHz, PLL1RGE = 11),
 * wide VCO, N = 25 (VCO 400 MHz), Q = 8 / 4 -> pll1_q_ck 50 / 100 MHz (BENCH_SDMMC_KER_MHZ) (VOS3
 * SDMMC limit 100 MHz), P and R outputs off. SDMMCSEL = 0 (reset value: pll1_q_ck). */
static void ClockInit(void)
{
    uint32_t n;

    RCC->CR &= ~RCC_CR_PLL1ON;
    for (n = 0U; (n < 100000U) && ((RCC->CR & RCC_CR_PLL1RDY) != 0U); n++)
    {
    }
    if ((RCC->CR & RCC_CR_PLL1RDY) != 0U)
    {
        Fail(9U, SPL_ERR_TIMEOUT); /* PLL1 did not stop: its dividers must not be written (CCL-2
                                      KSM-32) */
        return;
    }
    RCC->PLLCKSELR = (RCC->PLLCKSELR & ~(RCC_PLLCKSELR_PLLSRC_Msk | RCC_PLLCKSELR_DIVM1_Msk)) |
                     (4UL << RCC_PLLCKSELR_DIVM1_Pos);
    RCC->PLLCFGR = (RCC->PLLCFGR & ~(RCC_PLLCFGR_PLL1RGE_Msk | RCC_PLLCFGR_PLL1VCOSEL_Msk |
                                     RCC_PLLCFGR_PLL1FRACEN_Msk | RCC_PLLCFGR_DIVP1EN_Msk |
                                     RCC_PLLCFGR_DIVQ1EN_Msk | RCC_PLLCFGR_DIVR1EN_Msk)) |
                   (3UL << RCC_PLLCFGR_PLL1RGE_Pos) | RCC_PLLCFGR_DIVQ1EN;
    RCC->PLL1DIVR = ((25UL - 1UL) << RCC_PLL1DIVR_N1_Pos) | ((2UL - 1UL) << RCC_PLL1DIVR_P1_Pos) |
                    (((400UL / BENCH_SDMMC_KER_MHZ) - 1UL) << RCC_PLL1DIVR_Q1_Pos) |
                    ((2UL - 1UL) << RCC_PLL1DIVR_R1_Pos);
    RCC->CR |= RCC_CR_PLL1ON;
    for (n = 0U; n < 1000000U; n++)
    {
        if ((RCC->CR & RCC_CR_PLL1RDY) != 0U)
        {
            bench.pll1_ok = 1U;
            break;
        }
    }
    RCC->D1CCIPR &= ~RCC_D1CCIPR_SDMMCSEL;
    bench.ker_hz = BENCH_SDMMC_KER_MHZ * 1000000U;
}

/* One pin, plain registers: the GPIO IP is the same as on the H743, but GPIO_Init checks the pin
 * against the H743 package tables (SYSCFG_PKGR) and refuses on the H735 (bench run 1:
 * SPL_ERR_STATE, SYSCFG clock off / package not tabled). mode: 0 input, 2 alternate function; pull:
 * 0 none, 1 up. */
static void PinSet(GPIO_TypeDef *gpio, uint32_t pin, uint32_t mode, uint32_t pull, uint32_t af)
{
    uint32_t sh2 = pin * 2U;
    uint32_t afr = pin >> 3U;
    uint32_t sh4 = (pin & 7U) * 4U;

    gpio->AFR[afr] = (gpio->AFR[afr] & ~(0xFUL << sh4)) | (af << sh4);
    gpio->OTYPER &= ~(1UL << pin);
    gpio->PUPDR = (gpio->PUPDR & ~(3UL << sh2)) | (pull << sh2);
    gpio->OSPEEDR = (gpio->OSPEEDR & ~(3UL << sh2)) | ((mode == 2U) ? (3UL << sh2) : 0U);
    gpio->MODER = (gpio->MODER & ~(3UL << sh2)) | (mode << sh2);
}

static void PinsInit(void)
{
    SPL_Status st;
    uint32_t pin;

    st = RCC_EnablePeriphClock(RCC_PERIPH_GPIOC);
    if (st == SPL_OK)
    {
        st = RCC_EnablePeriphClock(RCC_PERIPH_GPIOD);
    }
    if (st == SPL_OK)
    {
        st = RCC_EnablePeriphClock(RCC_PERIPH_GPIOF);
    }
    if (st != SPL_OK)
    {
        Fail(10U, st);
        return;
    }
    for (pin = 8U; pin <= 11U; pin++)
    {
        PinSet(GPIOC, pin, 2U, 1U, 12U); /* D0..D3, pull-up */
    }
    PinSet(GPIOC, 12U, 2U, 0U, 12U); /* CK */
    PinSet(GPIOD, 2U, 2U, 1U, 12U);  /* CMD, pull-up */
    PinSet(GPIOF, 5U, 0U, 1U, 0U);   /* card detect, input with pull-up */
}

static void SdmmcReset(void)
{
    SPL_Status st = RCC_EnablePeriphClock(RCC_PERIPH_SDMMC1);

    if (st == SPL_OK)
    {
        st = RCC_AssertPeriphReset(RCC_PERIPH_SDMMC1);
    }
    if (st == SPL_OK)
    {
        st = RCC_ReleasePeriphReset(RCC_PERIPH_SDMMC1);
    }
    if (st != SPL_OK)
    {
        Fail(20U, st);
    }
}

/* ---- FatFs disk I/O (diskio.h of FatFs 0.16), drive 0 = the SD card ---- */
static SD_Port port;
static SD_Card card;
static uint32_t card_ready;

static uint32_t disk_au_blocks = 1U; /* GET_BLOCK_SIZE, set from the SD Status AU_SIZE */

/* AU_SIZE code (SD Physical Layer 4.10.2, Table 4-47) -> AU in 512-byte blocks for FatFs
 * GET_BLOCK_SIZE (power of 2, 1..32768; 1 = unknown). Codes 1..10 are 16 KB << (code - 1), 0xC is
 * 16 MB; 0xB (12 MB) and 0xD (24 MB) are not powers of 2 and 0xE / 0xF (32 / 64 MB) exceed what
 * FatFs accepts: those answer 1 (no alignment) rather than a wrong boundary (CCL-2 FatFs review,
 * out-of-question observation 2). */
static uint32_t AuBlocks(uint32_t code)
{
    if ((code >= 1U) && (code <= 10U))
    {
        return 32UL << (code - 1U);
    }
    return (code == 0xCU) ? 32768U : 1U;
}

#include "diskio.h"

/* STA_NODISK: the detect pin says the slot is empty (the card may have been pulled). STA_NOINIT:
 * no card initialized, or the SD layer gave the card up (card.blocks = 0 after an abandoned
 * transfer, sd_card.c Sd_Abandon). FatFs calls disk_status on every API call; a NOINIT answer
 * makes the next mount call disk_initialize (CCL-2 FatFs review, out-of-question observation 1).
 * Limit: a card swapped between two calls with the slot never seen empty is not detected. */
DSTATUS disk_status(BYTE pdrv)
{
    if (pdrv != 0U)
    {
        return STA_NOINIT;
    }
    if (CardPresent() == 0U)
    {
        card_ready = 0U; /* the next disk_initialize starts the card from scratch */
        return STA_NOINIT | STA_NODISK;
    }
    if ((card_ready == 0U) || (card.blocks == 0U))
    {
        return STA_NOINIT;
    }
    return 0U;
}

/* Initializes the card again when it is not usable: RCC reset of SDMMC1 (needed after an
 * abandoned transfer, sd_card.h SD_ERR_STATE), then SD_Init with the detect pin. */
DSTATUS disk_initialize(BYTE pdrv)
{
    DSTATUS st = disk_status(pdrv);

    if ((st & (STA_NOINIT | STA_NODISK)) == STA_NOINIT)
    {
        SD_Result res;

        SdmmcReset();
        port.card_present = CardPresent;
        res = SD_Init(&port, &card);
        bench.disk_reinit++;
        bench.disk_reinit_res = (uint32_t)res;
        card_ready = (res == SD_OK) ? 1U : 0U;
        st = disk_status(pdrv);
    }
    return st;
}

/* FatFs buffers are not guaranteed to be IDMA-reachable or cache-line aligned: bounce through
 * AXI_BUF1, one block at a time. */
/* Disk I/O modes (speed comparison): 0 = first bench version (reads one block at a time, writes in
 * 8 KiB pieces, always through a bounce buffer, byte copy); 1 = a buffer the SDMMC1 IDMA can reach
 * (AXI SRAM, word aligned) goes to the card as it is, in one transfer; any other buffer (FatFs
 * window in DTCM) goes through the 64 KiB bounce buffer in 128-block pieces. */
static uint32_t disk_mode = 1U;

#ifndef BENCH_FS_TESTS
#define BENCH_FS_TESTS 0
#endif
#ifndef BENCH_DCACHE
#define BENCH_DCACHE 0
#endif
#if BENCH_FS_TESTS
/* Error injection for FsTests: the inj_at-th disk_write (kind 0) or disk_read (kind 1) after
 * InjectStart fails with RES_ERROR without touching the card. */
static uint32_t inj_on;
static uint32_t inj_kind;
static uint32_t inj_at;
static uint32_t inj_count[2];
static uint32_t inj_hit;

static uint32_t InjectFail(uint32_t kind)
{
    uint32_t n;

    if (inj_on == 0U)
    {
        return 0U;
    }
    n = inj_count[kind]++;
    if ((kind == inj_kind) && (n == inj_at))
    {
        inj_hit = 1U;
        return 1U;
    }
    return 0U;
}
#define INJECT(kind)                                                                               \
    do                                                                                             \
    {                                                                                              \
        if (InjectFail(kind) != 0U)                                                                \
        {                                                                                          \
            return RES_ERROR;                                                                      \
        }                                                                                          \
    } while (0)
#else
#define INJECT(kind)                                                                               \
    do                                                                                             \
    {                                                                                              \
    } while (0)
#endif

/* Alignment the SD layer needs (sd_card.h): word, or 32 bytes (one cache line) when it maintains
 * the D-cache. A buffer that misses it goes through the bounce buffer (32-byte aligned) instead of
 * failing with SD_ERR_PARAM (CCL-2 YAP-09). */
static uint32_t DiskDirect(const BYTE *buff, UINT count)
{
    uintptr_t a = (uintptr_t)buff;
    uintptr_t align_mask = (port.cache != 0U) ? 31U : 3U;

    return ((disk_mode != 0U) && ((a & align_mask) == 0U) && (a >= AXI_REACH_FIRST) &&
            ((a + ((uintptr_t)count * 512U)) <= AXI_REACH_END))
               ? 1U
               : 0U;
}

DRESULT disk_read(BYTE pdrv, BYTE *buff, LBA_t sector, UINT count)
{
    UINT i;
    UINT k;
    UINT piece = (disk_mode != 0U) ? DISK_BOUNCE_BLOCKS : 1U;

    if ((pdrv != 0U) || (card_ready == 0U))
    {
        return RES_NOTRDY;
    }
    INJECT(1U);
    if (DiskDirect(buff, count) != 0U)
    {
        return (SD_ReadBlocks(&port, &card, (uint32_t)sector, buff, count) == SD_OK) ? RES_OK
                                                                                     : RES_ERROR;
    }
    for (i = 0U; i < count; i += piece)
    {
        UINT n = ((count - i) < piece) ? (count - i) : piece;

        if (SD_ReadBlocks(&port, &card, (uint32_t)sector + i, DISK_BOUNCE, n) != SD_OK)
        {
            return RES_ERROR;
        }
        for (k = 0U; k < (n * 512U); k++)
        {
            buff[(i * 512U) + k] = DISK_BOUNCE[k];
        }
    }
    return RES_OK;
}

DRESULT disk_write(BYTE pdrv, const BYTE *buff, LBA_t sector, UINT count)
{
    UINT i;
    UINT k;
    UINT piece = (disk_mode != 0U) ? DISK_BOUNCE_BLOCKS : 16U;

    if ((pdrv != 0U) || (card_ready == 0U))
    {
        return RES_NOTRDY;
    }
    INJECT(0U);
    if (DiskDirect(buff, count) != 0U)
    {
        return (SD_WriteBlocks(&port, &card, (uint32_t)sector, buff, count) == SD_OK) ? RES_OK
                                                                                      : RES_ERROR;
    }
    for (i = 0U; i < count; i += piece)
    {
        UINT n = ((count - i) < piece) ? (count - i) : piece;

        for (k = 0U; k < (n * 512U); k++)
        {
            DISK_BOUNCE[k] = buff[(i * 512U) + k];
        }
        if (SD_WriteBlocks(&port, &card, (uint32_t)sector + i, DISK_BOUNCE, n) != SD_OK)
        {
            return RES_ERROR;
        }
    }
    return RES_OK;
}

DRESULT disk_ioctl(BYTE pdrv, BYTE cmd, void *buff)
{
    if ((pdrv != 0U) || (card_ready == 0U))
    {
        return RES_NOTRDY;
    }
    switch (cmd)
    {
    case CTRL_SYNC:
    {
        /* every SD_WriteBlocks already waited for the transfer state; CMD13 confirms the card is
         * still there and idle instead of answering OK unconditionally (CCL-2 KSM-32) */
        uint32_t s = 0U;

        if (SD_GetCardStatus(&port, &card, &s) != SD_OK)
        {
            return RES_ERROR;
        }
        return (((s >> 9U) & 0xFU) == 4U) ? RES_OK : RES_ERROR; /* CURRENT_STATE 4 = tran */
    }
    case GET_SECTOR_COUNT:
        *(LBA_t *)buff = card.blocks;
        return RES_OK;
    case GET_BLOCK_SIZE:
        *(DWORD *)buff = disk_au_blocks; /* f_mkfs aligns the partition and data area to it */
        return RES_OK;
    default:
        return RES_PARERR;
    }
}

/* Throughput (TIM2 ticks at 64 MHz): sequential transfers of `chunk` blocks over `total`
 * blocks starting at lba. Returns the SD_Result of the first failure (0 OK). */
static uint32_t SpeedRun(uint32_t lba, uint32_t total, uint32_t chunk, uint32_t write,
                         volatile uint32_t *cycles)
{
    uint32_t done;
    uint32_t c0;
    SD_Result r = SD_OK;

    c0 = TIM2->CNT;
    for (done = 0U; (done < total) && (r == SD_OK); done += chunk)
    {
        r = (write != 0U) ? SD_WriteBlocks(&port, &card, lba + done, SPD_BUF, chunk)
                          : SD_ReadBlocks(&port, &card, lba + done, SPD_BUF, chunk);
    }
    *cycles = TIM2->CNT - c0;
    return (uint32_t)r;
}

static void SpeedTest(void)
{
    uint32_t lba;
    uint32_t r;

    if (card.blocks <= SPD_FROM_END)
    {
        bench.spd_result =
            (uint32_t)SD_ERR_PARAM; /* card smaller than the test area (CCL-2 CC-06) */
        return;
    }
    lba = card.blocks - SPD_FROM_END;

    /* TIM2 free running at 64 MHz, 32 bit (APB1 timer clock = HSI 64 MHz after reset). Not the DWT
     * cycle counter: the debugger clears TRCENA when it detaches and the counter stops (run 1). */
    RCC->APB1LENR |= RCC_APB1LENR_TIM2EN;
    (void)RCC->APB1LENR;
    TIM2->PSC = 0U;
    TIM2->ARR = 0xFFFFFFFFUL;
    TIM2->EGR = TIM_EGR_UG;
    TIM2->CR1 = TIM_CR1_CEN;
    r = SpeedRun(lba, SPD_TOTAL_BLOCKS, 128U, 0U, &bench.spd_rd64);
    if (r == 0U)
    {
        r = SpeedRun(lba, SPD_TOTAL_BLOCKS, 16U, 0U, &bench.spd_rd8);
    }
    if (r == 0U)
    {
        r = SpeedRun(lba, SPD_SINGLE_BLOCKS, 1U, 0U, &bench.spd_rd1);
    }
#if BENCH_WRITE_TESTS
    for (uint32_t i = 0U; i < (128U * 512U); i++)
    {
        SPD_BUF[i] = (uint8_t)(i * 7U);
    }
    if (r == 0U)
    {
        r = SpeedRun(lba, SPD_TOTAL_BLOCKS, 128U, 1U, &bench.spd_wr64);
    }
    if (r == 0U)
    {
        r = SpeedRun(lba, SPD_TOTAL_BLOCKS, 16U, 1U, &bench.spd_wr8);
    }
    if (r == 0U)
    {
        r = SpeedRun(lba, SPD_SINGLE_BLOCKS, 1U, 1U, &bench.spd_wr1);
    }
    port.pre_erase = 1U;
    if (r == 0U)
    {
        r = SpeedRun(lba, SPD_TOTAL_BLOCKS, 128U, 1U, &bench.spd_wr64_pre);
    }
    if (r == 0U)
    {
        r = SpeedRun(lba, SPD_TOTAL_BLOCKS, 16U, 1U, &bench.spd_wr8_pre);
    }
    port.pre_erase = 0U;
#endif
    bench.spd_result = r;
}

#if BENCH_WRITE_TESTS
static void RawTest(void)
{
    uint32_t lba =
        (card.blocks > BENCH_TEST_LBA_FROM_END) ? (card.blocks - BENCH_TEST_LBA_FROM_END) : 0U;
    uint32_t i;
    uint32_t t0 = NowMs();
    SD_Result r;

    for (i = 0U; i < (RAW_BLOCKS * 512U); i++)
    {
        AXI_BUF0[i] = (uint8_t)((i * 31U) ^ (i >> 9U) ^ 0x5AU);
    }
    r = SD_WriteBlocks(&port, &card, lba, AXI_BUF0, RAW_BLOCKS);
    if (r == SD_OK)
    {
        for (i = 0U; i < (RAW_BLOCKS * 512U); i++)
        {
            AXI_BUF0[i] = 0U;
        }
        r = SD_ReadBlocks(&port, &card, lba, AXI_BUF0, RAW_BLOCKS);
    }
    if (r == SD_OK)
    {
        for (i = 0U; i < (RAW_BLOCKS * 512U); i++)
        {
            if (AXI_BUF0[i] != (uint8_t)((i * 31U) ^ (i >> 9U) ^ 0x5AU))
            {
                bench.raw_errors++;
            }
        }
    }
    bench.raw_result = (uint32_t)r;
    bench.raw_ms = NowMs() - t0;
}

/* FatFs throughput: 1 MiB file written with 16 f_write calls of 64 KiB from an AXI buffer, then
 * read back and compared. mode: disk I/O mode; pre: ACMD23 for multi-block writes. */
static uint32_t FatSpeed(uint32_t mode, uint32_t pre, volatile uint32_t *wr, volatile uint32_t *rd)
{
    static FATFS fs2;
    static FIL f2;
    FRESULT fr;
    UINT n = 0U;
    uint32_t i;
    uint32_t k;
    uint32_t t0;
    uint32_t bad = 0U;

    disk_mode = mode;
    port.pre_erase = pre;
    fr = f_mount(&fs2, "", 1U);
    for (i = 0U; i < (64U * 1024U); i++)
    {
        SPD_BUF[i] = (uint8_t)((i * 13U) ^ (i >> 8U));
    }
    t0 = TIM2->CNT;
    if (fr == FR_OK)
    {
        fr = f_open(&f2, "SPEED.BIN", FA_CREATE_ALWAYS | FA_WRITE);
    }
    for (k = 0U; (k < 16U) && (fr == FR_OK); k++)
    {
        fr = f_write(&f2, SPD_BUF, 64U * 1024U, &n);
        if ((fr == FR_OK) && (n != (64U * 1024U)))
        {
            fr = FR_DENIED;
        }
    }
    if (fr == FR_OK)
    {
        fr = f_close(&f2);
    }
    *wr = TIM2->CNT - t0;
    if (fr == FR_OK)
    {
        uint32_t acc = 0U;

        fr = f_open(&f2, "SPEED.BIN", FA_READ);
        for (k = 0U; (k < 16U) && (fr == FR_OK); k++)
        {
            t0 = TIM2->CNT;
            fr = f_read(&f2, SPD_BUF, 64U * 1024U, &n);
            acc += TIM2->CNT - t0; /* f_read only: the compare below is not timed */
            for (i = 0U; (fr == FR_OK) && (i < (64U * 1024U)); i++)
            {
                bad += (SPD_BUF[i] != (uint8_t)((i * 13U) ^ (i >> 8U))) ? 1U : 0U;
            }
        }
        (void)f_close(&f2); /* read handle: close writes nothing */
        *rd = acc;
    }
    (void)f_mount(NULL, "", 0U); /* unregister the volume: no disk access, cannot fail */
    disk_mode = 1U;
    port.pre_erase = 0U;
    return (fr != FR_OK) ? (uint32_t)fr : ((bad != 0U) ? (0x100U + bad) : 0U);
}

static void FatTest(void)
{
    static FATFS fs;
    static FIL f;
    static const char text[] = "eSPL H7 v0.10 SDMMC bench\r\n";
    char back[sizeof(text)];
    UINT n = 0U;
    FRESULT fr;
    uint32_t i;

    bench.fat_step = 1U;
    fr = f_mount(&fs, "", 1U);
    if (fr == FR_OK)
    {
        bench.fat_step = 2U;
        fr = f_open(&f, "ESPLSD.TXT", FA_CREATE_ALWAYS | FA_WRITE);
    }
    if (fr == FR_OK)
    {
        bench.fat_step = 3U;
        fr = f_write(&f, text, sizeof(text) - 1U, &n);
        (void)f_close(&f);
    }
    if (fr == FR_OK)
    {
        bench.fat_step = 4U;
        fr = f_open(&f, "ESPLSD.TXT", FA_READ);
    }
    if (fr == FR_OK)
    {
        bench.fat_step = 5U;
        fr = f_read(&f, back, sizeof(text) - 1U, &n);
        (void)f_close(&f);
    }
    if (fr == FR_OK)
    {
        bench.fat_step = 6U;
        for (i = 0U; i < (sizeof(text) - 1U); i++)
        {
            if (back[i] != text[i])
            {
                fr = FR_INT_ERR;
            }
        }
    }
    bench.fat_result = (uint32_t)fr;
}

#endif /* BENCH_WRITE_TESTS */

#if BENCH_FS_TESTS
/* FatFs tests on the card (writes only below /FT and /EN, both removed afterwards):
 * 1. fault scenario: every disk_write, then every disk_read of a fixed scenario (create, append,
 *    sync, mkdir, rename, truncate, unlink) fails once in turn; FatFs must report an error to the
 *    scenario (bench.ft_*_silent stays 0), the volume must mount again, and after the cleanup the
 *    free cluster count (full FAT scan) must be unchanged (losses are counted, not hidden);
 * 2. endurance: files of pseudo-random size and content written in random pieces, read back and
 *    compared, deleted in random order; the free count must return to its start value;
 * 3. timing: f_mount and a full FAT scan (the longest read-only path, PATCHES.md "Blocking time"). */
#define FS_WBUF ((uint8_t *)0x24000000UL) /* 32 KiB write buffer (AXI, IDMA reachable) */
#define FS_RBUF ((uint8_t *)0x24008000UL) /* 32 KiB read buffer */
#define FS_MAX_RUNS 200U
static FATFS fs_t;
static FIL fil_t;

static uint32_t FsFree(void)
{
    FATFS *pfs;
    DWORD fre = 0U;

    if (f_mount(&fs_t, "", 1U) != FR_OK)
    {
        return 0xFFFFFFFFUL;
    }
    fs_t.free_clst = 0xFFFFFFFFUL; /* ignore FSInfo: count the free clusters in the FAT */
    if (f_getfree("", &fre, &pfs) != FR_OK)
    {
        fre = 0xFFFFFFFFUL;
    }
    (void)f_mount(NULL, "", 0U);
    return (uint32_t)fre;
}

static void FsCleanup(void)
{
    if (f_mount(&fs_t, "", 1U) == FR_OK)
    {
        (void)f_unlink("FT/D/B.BIN");
        (void)f_unlink("FT/A.BIN");
        (void)f_unlink("FT/C long name.dat");
        (void)f_unlink("FT/D");
        (void)f_unlink("FT");
    }
    (void)f_mount(NULL, "", 0U);
}

/* f_sync / f_close are retried once by an application that sees an error */
#define FS_T(call)                                                                                 \
    do                                                                                             \
    {                                                                                              \
        if ((call) != FR_OK)                                                                       \
        {                                                                                          \
            e++;                                                                                   \
        }                                                                                          \
    } while (0)
#define FS_TR(call)                                                                                \
    do                                                                                             \
    {                                                                                              \
        if ((call) != FR_OK)                                                                       \
        {                                                                                          \
            e++;                                                                                   \
            (void)(call);                                                                          \
        }                                                                                          \
    } while (0)

static uint32_t FsScenario(void)
{
    uint32_t e = 0U;
    UINT n;

    FS_T(f_mount(&fs_t, "", 1U));
    FS_T(f_mkdir("FT"));
    FS_T(f_open(&fil_t, "FT/A.BIN", FA_CREATE_ALWAYS | FA_WRITE));
    FS_T(f_write(&fil_t, FS_WBUF, 20000U, &n));
    FS_TR(f_close(&fil_t));
    FS_T(f_open(&fil_t, "FT/A.BIN", FA_OPEN_APPEND | FA_WRITE));
    FS_T(f_write(&fil_t, FS_WBUF, 30000U, &n));
    FS_TR(f_sync(&fil_t));
    FS_T(f_write(&fil_t, FS_WBUF + 1, 9000U, &n)); /* unaligned source: bounce path */
    FS_TR(f_close(&fil_t));
    FS_T(f_mkdir("FT/D"));
    FS_T(f_rename("FT/A.BIN", "FT/D/B.BIN"));
    FS_T(f_open(&fil_t, "FT/C long name.dat", FA_CREATE_ALWAYS | FA_WRITE));
    FS_T(f_write(&fil_t, FS_WBUF, 3000U, &n));
    FS_T(f_lseek(&fil_t, 1000U));
    FS_T(f_truncate(&fil_t));
    FS_TR(f_close(&fil_t));
    FS_T(f_open(&fil_t, "FT/D/B.BIN", FA_READ));
    FS_T(f_read(&fil_t, FS_RBUF, 32768U, &n));
    FS_TR(f_close(&fil_t));
    FS_T(f_unlink("FT/C long name.dat"));
    (void)f_mount(NULL, "", 0U);
    return e;
}

/* one kind of injection over the whole scenario; returns the number of injected runs */
static uint32_t FsFaultSweep(uint32_t kind, uint32_t total, volatile uint32_t *silent,
                             uint32_t *free_ref)
{
    uint32_t step = (total + FS_MAX_RUNS - 1U) / FS_MAX_RUNS;
    uint32_t runs = 0U;
    uint32_t i;

    for (i = 0U; i < total; i += step)
    {
        uint32_t e;
        uint32_t fre;

        inj_kind = kind;
        inj_at = i;
        inj_count[0] = 0U;
        inj_count[1] = 0U;
        inj_hit = 0U;
        inj_on = 1U;
        e = FsScenario();
        inj_on = 0U;
        runs++;
        if ((inj_hit != 0U) && (e == 0U))
        {
            (*silent)++;
        }
        FsCleanup();
        fre = FsFree();
        if (fre == 0xFFFFFFFFUL)
        {
            bench.ft_remount_bad++;
        }
        else if (fre != *free_ref)
        {
            bench.ft_leak_runs++;
            bench.ft_leak_clst += *free_ref - fre;
            *free_ref = fre; /* new reference: later runs are judged on their own */
        }
    }
    return runs;
}

static uint8_t EnByte(uint32_t seed, uint32_t ofs)
{
    return (uint8_t)(((ofs * 2654435761UL) + (seed * 40503UL)) >> 13U);
}

static uint32_t en_rng = 12345U;
static uint32_t EnRand(void)
{
    en_rng = (en_rng * 1103515245UL) + 12345UL;
    return en_rng >> 8U;
}

static void FsEndurance(uint32_t files)
{
    static const char *const names[8] = {"EN/F0.BIN", "EN/F1.BIN", "EN/F2 long.bin", "EN/F3.BIN",
                                         "EN/F4.BIN", "EN/F5 long.bin", "EN/F6.BIN", "EN/F7.BIN"};
    uint32_t seed[8] = {0U};
    uint32_t size[8] = {0U};
    uint32_t t0 = NowMs();
    uint32_t it;
    uint32_t fre;

    if (f_mount(&fs_t, "", 1U) != FR_OK)
    {
        bench.en_errors++;
        return;
    }
    if (f_mkdir("EN") != FR_OK)
    {
        bench.en_errors++;
    }
    for (it = 0U; it < files; it++)
    {
        uint32_t k = EnRand() % 8U;
        uint32_t len = 1U + (EnRand() % (200U * 1024U));
        uint32_t ofs = 0U;
        UINT n;

        seed[k] = EnRand();
        size[k] = len;
        if (f_open(&fil_t, names[k], FA_CREATE_ALWAYS | FA_WRITE) != FR_OK)
        {
            bench.en_errors++;
            continue;
        }
        while (ofs < len)
        {
            uint32_t chunk = 1U + (EnRand() % 32768U);
            uint32_t j;

            chunk = ((len - ofs) < chunk) ? (len - ofs) : chunk;
            for (j = 0U; j < chunk; j++)
            {
                FS_WBUF[j] = EnByte(seed[k], ofs + j);
            }
            if ((f_write(&fil_t, FS_WBUF, chunk, &n) != FR_OK) || (n != chunk))
            {
                bench.en_errors++;
                break;
            }
            ofs += chunk;
        }
        if (f_close(&fil_t) != FR_OK)
        {
            bench.en_errors++;
        }
        bench.en_bytes_k += len / 1024U;
        if (f_open(&fil_t, names[k], FA_READ) != FR_OK)
        {
            bench.en_errors++;
            continue;
        }
        for (ofs = 0U; ofs < len;)
        {
            uint32_t chunk = ((len - ofs) < 32768U) ? (len - ofs) : 32768U;
            uint32_t j;

            if ((f_read(&fil_t, FS_RBUF, chunk, &n) != FR_OK) || (n != chunk))
            {
                bench.en_errors++;
                break;
            }
            for (j = 0U; j < chunk; j++)
            {
                bench.en_mismatch += (FS_RBUF[j] != EnByte(seed[k], ofs + j)) ? 1U : 0U;
            }
            ofs += chunk;
        }
        (void)f_close(&fil_t); /* read handle */
        if ((EnRand() % 4U) == 0U)
        {
            uint32_t d = EnRand() % 8U;

            if ((size[d] != 0U) && (f_unlink(names[d]) != FR_OK))
            {
                bench.en_errors++;
            }
            size[d] = 0U;
        }
        bench.en_iter++;
    }
    for (it = 0U; it < 8U; it++)
    {
        if ((size[it] != 0U) && (f_unlink(names[it]) != FR_OK))
        {
            bench.en_errors++;
        }
    }
    if (f_unlink("EN") != FR_OK)
    {
        bench.en_errors++;
    }
    (void)f_mount(NULL, "", 0U);
    bench.en_ms = NowMs() - t0;
    fre = FsFree();
    bench.en_leak = (fre <= bench.fs_free0) ? (bench.fs_free0 - fre) : 0xFFFFFFFFUL;
}

static void FsTests(void)
{
    uint32_t free_ref;
    uint32_t t0;
    uint32_t i;

    for (i = 0U; i < 32768U; i++)
    {
        FS_WBUF[i] = (uint8_t)((i * 31U) ^ (i >> 7U));
    }
    bench.fs_step = 1U;
    FsCleanup(); /* leftovers of an interrupted earlier run */
    t0 = NowMs();
    (void)f_mount(&fs_t, "", 1U);
    bench.fs_mount_ms = NowMs() - t0;
    (void)f_mount(NULL, "", 0U);
    t0 = NowMs();
    bench.fs_free0 = FsFree();
    bench.fs_scan_ms = NowMs() - t0;
    free_ref = bench.fs_free0;

    /* clean run: counts the disk calls, must report nothing and lose nothing */
    bench.fs_step = 2U;
    inj_kind = 2U; /* no kind matches: count only */
    inj_count[0] = 0U;
    inj_count[1] = 0U;
    inj_on = 1U;
    bench.ft_clean_bad = FsScenario();
    inj_on = 0U;
    bench.ft_wr_total = inj_count[0];
    bench.ft_rd_total = inj_count[1];
    FsCleanup();
    if (FsFree() != free_ref)
    {
        bench.ft_clean_bad += 0x100U;
    }

    bench.fs_step = 3U;
    bench.ft_wr_runs = FsFaultSweep(0U, bench.ft_wr_total, &bench.ft_wr_silent, &free_ref);
    bench.fs_step = 4U;
    bench.ft_rd_runs = FsFaultSweep(1U, bench.ft_rd_total, &bench.ft_rd_silent, &free_ref);

    bench.fs_step = 5U;
    bench.fs_free0 = FsFree(); /* endurance is judged against the count after the sweeps */
    FsEndurance(300U);
    bench.fs_step = 6U;
}
#endif /* BENCH_FS_TESTS */

#ifndef BENCH_PULL_TEST
#define BENCH_PULL_TEST 0
#endif
#if BENCH_PULL_TEST
static void StackCheck(void);
/* Card pull / power cut test (done by hand while it runs). The image writes the files PL/F0..F3.BIN
 * (96 KiB each, in 32 KiB pieces, no sync before f_close) round robin, for ever. Every file starts
 * with a header (magic, sequence number, length, inverted sequence number) and the rest is a
 * pattern of the sequence number, so its content can be checked without any other record. At boot
 * and after every remount all four files are checked: size 0 (the file that was being written when
 * the card or the power went) is allowed, a file with a size must be valid (bench.pl_boot_bad /
 * pl_verify_bad must stay 0). When the card is pulled the writes fail, the image waits until the
 * detect pin reports a card again, remounts (disk_initialize runs SD_Init again) and goes on. */
#define PL_WBUF ((uint8_t *)0x24000000UL)
#define PL_RBUF ((uint8_t *)0x24008000UL)
#define PL_LEN (96U * 1024U)
#define PL_MAGIC 0x4C505345UL /* "ESPL" */
static FATFS fs_p;
static FIL fil_p;
static const char *const pl_names[4] = {"PL/F0.BIN", "PL/F1.BIN", "PL/F2.BIN", "PL/F3.BIN"};

static uint8_t PlByte(uint32_t seq, uint32_t ofs)
{
    return (uint8_t)(((ofs * 2654435761UL) + (seq * 40503UL)) >> 13U);
}

static void PlFill(uint32_t seq, uint32_t ofs, uint32_t n)
{
    uint32_t j;

    for (j = 0U; j < n; j++)
    {
        PL_WBUF[j] = PlByte(seq, ofs + j);
    }
    if (ofs == 0U)
    {
        ((uint32_t *)PL_WBUF)[0] = PL_MAGIC;
        ((uint32_t *)PL_WBUF)[1] = seq;
        ((uint32_t *)PL_WBUF)[2] = PL_LEN;
        ((uint32_t *)PL_WBUF)[3] = ~seq;
    }
}

/* checks the four files; returns the highest valid sequence number (0 none) */
static uint32_t PlCheck(volatile uint32_t *ok, volatile uint32_t *empty, volatile uint32_t *bad)
{
    uint32_t k;
    uint32_t top = 0U;

    for (k = 0U; k < 4U; k++)
    {
        UINT n;
        uint32_t seq;
        uint32_t ofs;
        uint32_t good = 1U;

        if (f_open(&fil_p, pl_names[k], FA_READ) != FR_OK)
        {
            continue; /* not created yet */
        }
        if (f_size(&fil_p) == 0U)
        {
            (*empty)++;
            (void)f_close(&fil_p);
            continue;
        }
        if ((f_size(&fil_p) != PL_LEN) || (f_read(&fil_p, PL_RBUF, 16U, &n) != FR_OK) || (n != 16U) ||
            (((uint32_t *)PL_RBUF)[0] != PL_MAGIC) || (((uint32_t *)PL_RBUF)[2] != PL_LEN) ||
            (((uint32_t *)PL_RBUF)[3] != ~((uint32_t *)PL_RBUF)[1]))
        {
            good = 0U;
        }
        seq = ((uint32_t *)PL_RBUF)[1];
        for (ofs = 16U; (good != 0U) && (ofs < PL_LEN);)
        {
            uint32_t chunk = ((PL_LEN - ofs) < 32768U) ? (PL_LEN - ofs) : 32768U;
            uint32_t j;

            if ((f_read(&fil_p, PL_RBUF, chunk, &n) != FR_OK) || (n != chunk))
            {
                good = 0U;
                break;
            }
            for (j = 0U; j < chunk; j++)
            {
                if (PL_RBUF[j] != PlByte(seq, ofs + j))
                {
                    good = 0U;
                    break;
                }
            }
            ofs += chunk;
        }
        (void)f_close(&fil_p); /* read handle */
        if (good != 0U)
        {
            (*ok)++;
            top = (seq > top) ? seq : top;
        }
        else
        {
            (*bad)++;
        }
    }
    return top;
}

static FRESULT PlWriteOne(uint32_t seq)
{
    FRESULT fr;
    uint32_t ofs;
    UINT n;

    fr = f_open(&fil_p, pl_names[seq % 4U], FA_CREATE_ALWAYS | FA_WRITE);
    for (ofs = 0U; (fr == FR_OK) && (ofs < PL_LEN); ofs += 32768U)
    {
        PlFill(seq, ofs, 32768U);
        fr = f_write(&fil_p, PL_WBUF, 32768U, &n);
        if ((fr == FR_OK) && (n != 32768U))
        {
            fr = FR_DENIED;
        }
    }
    if (fr == FR_OK)
    {
        fr = f_close(&fil_p);
    }
    else
    {
        (void)f_close(&fil_p); /* the write error is the result */
    }
    return fr;
}

#define PL_BKP_MAGIC 0x504C0002UL
static void PlState(uint32_t s)
{
    bench.pl_state = s;
    FT_BKP(9U) = s; /* survives a reset: the state the board was in when it went down */
}

static void PlAccount(uint32_t ok, uint32_t empty, uint32_t bad)
{
    FT_BKP(11U) = FT_BKP(11U) + ok;
    FT_BKP(12U) = FT_BKP(12U) + empty;
    FT_BKP(13U) = FT_BKP(13U) + bad;
    bench.pl_bkp_ok = FT_BKP(11U);
    bench.pl_bkp_empty = FT_BKP(12U);
    bench.pl_bkp_bad = FT_BKP(13U);
}

/* One 16-byte record per boot in PL/LOG.BIN: magic, files valid, size 0, wrong. The earlier records
 * are summed into bench.pl_log_*, then this boot's record is appended and the file closed. A power
 * cut during the append leaves the old size: the record is lost, nothing else. */
static void PlLog(void)
{
    uint32_t rec[4];
    UINT n;
    FRESULT fr = f_open(&fil_p, "PL/LOG.BIN", FA_OPEN_ALWAYS | FA_READ | FA_WRITE);

    while ((fr == FR_OK) && (f_read(&fil_p, rec, 16U, &n) == FR_OK) && (n == 16U))
    {
        if (rec[0] == PL_MAGIC)
        {
            bench.pl_log_boots++;
            bench.pl_log_ok += rec[1];
            bench.pl_log_empty += rec[2];
            bench.pl_log_bad += rec[3];
        }
    }
    if (fr == FR_OK)
    {
        rec[0] = PL_MAGIC;
        rec[1] = bench.pl_boot_files;
        rec[2] = bench.pl_boot_empty;
        rec[3] = bench.pl_boot_bad;
        fr = f_write(&fil_p, rec, 16U, &n);
        if ((fr == FR_OK) && (n != 16U))
        {
            fr = FR_DENIED;
        }
        if (fr == FR_OK)
        {
            fr = f_close(&fil_p);
        }
        else
        {
            (void)f_close(&fil_p);
        }
    }
    bench.pl_log_res = (uint32_t)fr;
}

static void PullTest(void)
{
    uint32_t seq;
    uint32_t up0;
    uint32_t upf;

    if (FT_BKP(10U) != PL_BKP_MAGIC) /* first boot of this image: clear the counters */
    {
        FT_BKP(6U) = 0U;
        FT_BKP(7U) = 0U;
        FT_BKP(8U) = 0U;
        FT_BKP(9U) = 0U;
        FT_BKP(11U) = 0U;
        FT_BKP(12U) = 0U;
        FT_BKP(13U) = 0U;
        FT_BKP(14U) = 0U;
        FT_BKP(15U) = 0U;
        FT_BKP(10U) = PL_BKP_MAGIC;
    }
    FT_BKP(6U) = FT_BKP(6U) + 1U;
    bench.pl_bkp_boots = FT_BKP(6U);
    bench.pl_bkp_removed = FT_BKP(7U);
    bench.pl_bkp_recov = FT_BKP(8U);
    bench.pl_bkp_state = FT_BKP(9U);
    bench.pl_bkp_up_ms = FT_BKP(14U);
    bench.pl_bkp_up_files = FT_BKP(15U);
    FT_BKP(14U) = 0U;
    FT_BKP(15U) = 0U;
    PlState(1U);
    if (f_mount(&fs_p, "", 1U) != FR_OK)
    {
        bench.pl_mount_fail++;
    }
    (void)f_mkdir("PL");
    seq = PlCheck(&bench.pl_boot_files, &bench.pl_boot_empty, &bench.pl_boot_bad);
    PlAccount(bench.pl_boot_files, bench.pl_boot_empty, bench.pl_boot_bad);
    PlLog();
    up0 = NowMs();
    upf = 0U;
    StackCheck();
    bench.done = 0xD0EU; /* boot check finished: the debugger may read it */
    for (;;)
    {
        FRESULT fr;

        PlState(2U);
        seq++;
        bench.pl_seq = seq;
        fr = PlWriteOne(seq);
        if (fr == FR_OK)
        {
            bench.pl_written++;
            upf++;
            FT_BKP(14U) = NowMs() - up0;
            FT_BKP(15U) = upf;
            continue;
        }
        bench.pl_errors++;
        bench.pl_last_err = (uint32_t)fr;
        (void)f_mount(NULL, "", 0U);
        if (CardPresent() == 0U)
        {
            uint32_t t0;

            bench.pl_removed++;
            FT_BKP(7U) = FT_BKP(7U) + 1U;
            bench.pl_bkp_removed = FT_BKP(7U);
            PlState(3U);
            while (CardPresent() == 0U)
            {
            }
            t0 = NowMs();
            while ((NowMs() - t0) < 500U) /* contacts settle */
            {
            }
        }
        PlState(4U);
        if (f_mount(&fs_p, "", 1U) != FR_OK) /* disk_initialize: SDMMC1 reset + SD_Init */
        {
            bench.pl_mount_fail++;
            continue;
        }
        bench.pl_recovered++;
        FT_BKP(8U) = FT_BKP(8U) + 1U;
        bench.pl_bkp_recov = FT_BKP(8U);
        {
            uint32_t ok = 0U;
            uint32_t em = 0U;
            uint32_t bd = 0U;

            (void)PlCheck(&ok, &em, &bd);
            bench.pl_verify_ok += ok;
            bench.pl_verify_bad += bd;
            PlAccount(ok, em, bd);
        }
        up0 = NowMs();
        upf = 0U;
        StackCheck();
    }
}
#endif /* BENCH_PULL_TEST */

/* Every boot: backup domain access, reset cause, the trace a fault handler left before its reset.
 */
static void BootTrace(void)
{
    RCC->APB4ENR |= RCC_APB4ENR_RTCAPBEN;
    (void)RCC->APB4ENR; /* read back: the clock is on before the RTC registers are touched */
    PWR->CR1 |= PWR_CR1_DBP;
    __DSB();
    bench.ft_rsr = RCC->RSR;
    RCC->RSR |= RCC_RSR_RMVF;
    bench.ft_prev_code = FT_BKP(1U);
    bench.ft_prev_cfsr = FT_BKP(2U);
    bench.ft_prev_flash = FT_BKP(4U);
    bench.ft_prev_far = FT_BKP(5U);
    FT_BKP(1U) = 0U;
    FT_BKP(2U) = 0U;
    FT_BKP(4U) = 0U;
    FT_BKP(5U) = 0U;
}

#if BENCH_FAULT_TEST
/* Boot part of the fault test: do not fault again after the handler's reset. */
static void FaultTestBoot(void)
{
    if ((FT_BKP(0U) & 0xFFFF0000UL) == FT_ARMED)
    {
        bench.ft_reboot = 1U; /* the handler reset the device: do not fault again */
        FT_BKP(0U) = FT_DONE;
    }
}

/* Raises the fault (only when BKP0 is not done). An IDMA transfer is prepared first, so that the
 * handler's SDMMC1 reset can be seen. */
static void FaultTest(void)
{
    SDMMC_DataTypeDef x;
    uint32_t t = FT_BKP(3U);

    if (FT_BKP(0U) == FT_DONE)
    {
        return;
    }
    t = ((t >= 1U) && (t <= 3U)) ? t : 1U;
    x.buf = AXI_BUF2;
    x.length = 512U;
    x.block_log2 = 9U;
    x.dir = 1U;
    x.multi = 0U;
    x.timeout = 1000U;
    (void)SDMMC_PrepareData(SDMMC1, &x);
    bench.ft_idma = SDMMC1->IDMACTRL;
    bench.ft_type = t;
    FT_BKP(0U) = FT_ARMED | t;
    FT_BKP(1U) = 0U;
    FT_BKP(2U) = 0U;
    __DSB();
    if (t == 1U)
    {
        (void)*(volatile uint32_t *)0x60000000UL; /* FMC bank 1, FMC disabled: bus error */
    }
    else if (t == 2U)
    {
        volatile uint32_t a = 1U;
        volatile uint32_t b = 0U;

        SCB->CCR |= SCB_CCR_DIV_0_TRP_Msk;
        __DSB();
        a = a / b;
    }
    else
    {
        __asm volatile("udf #0");
    }
    bench.ft_type = 0xBADU; /* not reached when the fault was raised */
}
#endif

#if BENCH_CREATE_FILE
static void CreateFile(void)
{
    static FATFS fs3;
    static FIL f3;
    static const char text[] = "hello.txt\r\n"
                               "Bu dosya eSPL H7 SDMMC tezgahi tarafindan yazildi:\r\n"
                               "STM32H735G-DK, SDMMC1 4 bit 50 MHz, FatFs 0.16, FAT32.\r\n";
    char back[sizeof(text)];
    UINT n = 0U;
    FRESULT fr;
    uint32_t i;

    fr = f_mount(&fs3, "", 1U);
    if (fr == FR_OK)
    {
        fr = f_open(&f3, "hello.txt", FA_CREATE_ALWAYS | FA_WRITE);
    }
    if (fr == FR_OK)
    {
        fr = f_write(&f3, text, sizeof(text) - 1U, &n);
        if ((fr == FR_OK) && (n != (sizeof(text) - 1U)))
        {
            fr = FR_DENIED;
        }
        if (fr == FR_OK)
        {
            fr = f_close(&f3);
        }
        else
        {
            (void)f_close(&f3); /* the write error is the reported result */
        }
    }
    if (fr == FR_OK)
    {
        fr = f_open(&f3, "hello.txt", FA_READ);
    }
    if (fr == FR_OK)
    {
        bench.file_size = (uint32_t)f_size(&f3);
        fr = f_read(&f3, back, sizeof(text) - 1U, &n);
        (void)f_close(&f3); /* read handle: close writes nothing */
    }
    if (fr == FR_OK)
    {
        for (i = 0U; i < (sizeof(text) - 1U); i++)
        {
            if (back[i] != text[i])
            {
                fr = FR_INT_ERR;
            }
        }
    }
    (void)f_mount(NULL, "", 0U); /* unregister the volume: no disk access, cannot fail */
    bench.file_result = (uint32_t)fr;
}
#endif

#if BENCH_IDMA_TEST
static void IdmaTest(void)
{
    static const uint32_t bad[2] = {0x20010000UL, 0x30000000UL};
    uint32_t lba = card.blocks - 4096U; /* read only, far from the file system area */
    uint32_t k;

    for (k = 0U; k < 2U; k++)
    {
        SDMMC_DataTypeDef x = {DISK_BOUNCE, 512U, 9U, 1U, 0U, (card.bus_hz / 1000U) * 250U};
        SDMMC_CommandTypeDef c = {17U, 0U, (uint32_t)SDMMC_RESP_SHORT, 1U, 0U};
        SDMMC_CommandResultTypeDef r = {0U, 0U, {0U, 0U, 0U, 0U}};
        SDMMC_DataResultTypeDef d = {0U, 0U};
        SPL_Status s;
        uint32_t t0;
        uint32_t st = 0U;

        c.arg = (card.high_capacity != 0U) ? lba : (lba * 512U);
        s = SDMMC_PrepareData(SDMMC1, &x);
        bench.it_prep[k] = (uint32_t)s;
        if (s != SPL_OK)
        {
            continue;
        }
        SDMMC1->IDMABASE0 = bad[k]; /* test only: an address the IDMA of SDMMC1 cannot reach */
        __DSB();
        if (SDMMC_SendCommand(SDMMC1, &c) != SPL_OK)
        {
            bench.it_cmd[k] = 0xEEU;
            (void)SDMMC_CancelData(SDMMC1);
            continue;
        }
        t0 = NowMs();
        do
        {
            s = SDMMC_GetCommandResult(SDMMC1, SDMMC_RESP_SHORT, 0U, &r);
        } while ((s == SPL_WOULD_BLOCK) && ((NowMs() - t0) < 100U));
        bench.it_cmd[k] = (uint32_t)s;
        t0 = NowMs();
        do
        {
            s = SDMMC_GetDataResult(SDMMC1, &d);
        } while ((s == SPL_WOULD_BLOCK) && ((NowMs() - t0) < 500U));
        bench.it_data[k] = (uint32_t)s;
        bench.it_star[k] = d.star;
        bench.it_sta_end[k] = SDMMC1->STA;
        bench.it_cancel[k] = (uint32_t)SDMMC_CancelData(SDMMC1);
        bench.it_cst[k] = (uint32_t)SD_GetCardStatus(&port, &card, &st);
        bench.it_r1[k] = st;
        bench.it_read[k] = (uint32_t)SD_ReadBlocks(&port, &card, lba, DISK_BOUNCE, 1U);
        if (bench.it_cancel[k] != (uint32_t)SPL_OK)
        {
            /* the documented way out (contract S07 / ES0392 2.8.3): reset the instance, then the
             * card is identified again (it may still wait in its data state) */
            if ((RCC_AssertPeriphReset(RCC_PERIPH_SDMMC1) != SPL_OK) ||
                (RCC_ReleasePeriphReset(RCC_PERIPH_SDMMC1) != SPL_OK))
            {
                bench.it_reinit[k] = 0xEEU;
                continue;
            }
            bench.it_reinit[k] = (uint32_t)SD_Init(&port, &card);
        }
        bench.it_read2[k] = (uint32_t)SD_ReadBlocks(&port, &card, lba, DISK_BOUNCE, 1U);
    }
}
#endif

/* FatFs time stamp (FF_FS_NORTC = 0). The bench has no RTC set: build date and time of this image
 * (__DATE__ "Mmm dd yyyy", __TIME__ "hh:mm:ss") plus the time since reset, so files of one run
 * get increasing stamps near the real time. The uptime is not carried past the build day (a run
 * longer than the rest of that day keeps 23:59:58). */
static uint32_t BuildMonth(const char *d)
{
    static const char names[] = "JanFebMarAprMayJunJulAugSepOctNovDec";
    uint32_t m;

    for (m = 0U; m < 12U; m++)
    {
        if ((d[0] == names[m * 3U]) && (d[1] == names[(m * 3U) + 1U]) &&
            (d[2] == names[(m * 3U) + 2U]))
        {
            return m + 1U;
        }
    }
    return 1U;
}

static uint32_t Digits2(const char *p)
{
    uint32_t hi = (p[0] == ' ') ? 0U : (uint32_t)(p[0] - '0');

    return (hi * 10U) + (uint32_t)(p[1] - '0');
}

DWORD get_fattime(void)
{
    static const char date[] = __DATE__;
    static const char time[] = __TIME__;
    uint32_t year = (Digits2(&date[7]) * 100U) + Digits2(&date[9]);
    uint32_t sec = (Digits2(&time[0]) * 3600U) + (Digits2(&time[3]) * 60U) + Digits2(&time[6]) +
                   (NowMs() / 1000U);

    if (sec > 86398U)
    {
        sec = 86398U;
    }
    if (year < 1980U)
    {
        year = 1980U;
    }
    return ((DWORD)(year - 1980U) << 25U) | ((DWORD)BuildMonth(date) << 21U) |
           ((DWORD)Digits2(&date[4]) << 16U) | ((DWORD)(sec / 3600U) << 11U) |
           ((DWORD)((sec / 60U) % 60U) << 5U) | ((DWORD)((sec % 60U) / 2U));
}

/* Stack watch (CCL-2 YAP-06): the stack (Stack_Size 0x800 in this folder's copy of
 * startup_stm32h743xx.s, keep BENCH_STACK_BYTES equal; the write image peaked at 832 B with 0x400)
 * lies right above the unused heap and the .bss of this image (map file), with no MPU guard: an
 * overflow would silently overwrite data. The unused part is painted at boot; StackCheck records
 * the high water mark and flags a written guard band (lowest 32 bytes) in `bench`. Measured, not
 * prevented: the result stays visible. */
#define BENCH_STACK_BYTES 0x800U
#define STACK_PAINT 0x5AC3A55CUL
#define STACK_GUARD_BYTES 32U
static uint32_t *stack_low;

static void StackPaint(void)
{
    uint32_t top = *(const volatile uint32_t *)SCB->VTOR; /* initial SP from the vector table */
    uint32_t limit = __get_MSP() - 64U;                    /* stay clear of this frame */
    uint32_t *p = (uint32_t *)(uintptr_t)(top - BENCH_STACK_BYTES);

    stack_low = p;
    while ((uint32_t)(uintptr_t)p < limit)
    {
        *p = STACK_PAINT;
        p++;
    }
}

static void StackCheck(void)
{
    uint32_t n = 0U;

    while ((n < (BENCH_STACK_BYTES / 4U)) && (stack_low[n] == STACK_PAINT))
    {
        n++;
    }
    bench.stack_used = BENCH_STACK_BYTES - (n * 4U);
    if (n < (STACK_GUARD_BYTES / 4U))
    {
        bench.stack_guard_bad = 1U;
    }
}

int main(void)
{
    SD_Result res;
    uint32_t t0;

    StackPaint();
    bench.step = 1U;
    BootTrace();
#if BENCH_FAULT_TEST
    FaultTestBoot();
#endif
    bench.version = (SPL_VERSION_MAJOR << 24U) | (SPL_VERSION_MINOR << 16U) |
                    (SPL_VERSION_PATCH << 8U) | BENCH_REV;
    SCB->SHCSR |= SCB_SHCSR_USGFAULTENA_Msk | SCB_SHCSR_BUSFAULTENA_Msk | SCB_SHCSR_MEMFAULTENA_Msk;
    bench.idcode = DBGMCU->IDCODE;
    SupplyInit();
    if (bench.supply_ok == 0U)
    {
        Fail(7U, SPL_ERR_TIMEOUT); /* ACTVOSRDY not set: nothing else is started (CCL-2 KSM-32) */
        bench.done = 0xBADU;
        for (;;)
        {
        }
    }
    bench.step = 2U;
    ClockInit();
    if (bench.pll1_ok == 0U)
    {
        Fail(8U, SPL_ERR_TIMEOUT); /* PLL1 not locked: no SDMMC kernel clock (CCL-2 KSM-32) */
        bench.done = 0xBADU;
        for (;;)
        {
        }
    }
    /* reload 64000 fits the 24-bit SysTick counter: SysTick_Config cannot fail here */
    (void)SysTick_Config(64000U); /* 1 ms at HSI 64 MHz */
    bench.step = 3U;
    PinsInit();
    SdmmcReset();
    bench.card_detect = CardPresent() ? 0U : 1U;
    port.instance = SDMMC1;
    port.ker_hz = bench.ker_hz;
    port.data_hz = 50000000U; /* high speed (CMD6) when the card supports it, else 25 MHz */
    port.work = AXI_BUF2;     /* CMD6 status block (64 bytes, AXI SRAM) */
    port.now_ms = NowMs;
    port.card_present =
        NULL;        /* first run without detect: CK / CMD path check even with an empty slot */
#if BENCH_DCACHE
    /* D-cache on (AXI SRAM buffers cacheable, DTCM is not): the SD layer cleans / invalidates
     * around every IDMA transfer, DiskDirect then needs 32-byte aligned buffers (CCL-2 YAP-09) */
    if (CACHE_EnableDCache() == SPL_OK)
    {
        bench.dcache = 1U;
    }
    port.cache = bench.dcache;
#else
    port.cache = 0U; /* the bench leaves the D-cache off */
#endif
    port.pre_erase = 0U;
    bench.step = 4U;
    res = SD_Init(&port, &card);
    bench.no_detect_star = card.last_star;
    if (res != SD_OK)
    {
        /* back to a clean instance before the run with the detect pin */
        SdmmcReset();
        port.card_present = CardPresent;
        res = SD_Init(&port, &card);
    }
    bench.init_result = (uint32_t)res;
    bench.init_star = card.last_star;
    bench.step = 5U;
    if (res == SD_OK)
    {
        card_ready = 1U;
        bench.blocks = card.blocks;
        bench.high_capacity = card.high_capacity;
        bench.bus_hz = card.bus_hz;
        bench.cid0 = card.cid[0];
        bench.read0_result = (uint32_t)SD_ReadBlocks(&port, &card, 0U, AXI_BUF0, 1U);
        bench.mbr_sig = ((uint32_t)AXI_BUF0[510] << 8U) | AXI_BUF0[511];
        for (uint32_t k = 0U; k < 512U; k++)
        {
            bench.nonzero0 += (AXI_BUF0[k] != 0U) ? 1U : 0U;
        }
        bench.multi_result = (uint32_t)SD_ReadBlocks(&port, &card, 0U, AXI_BUF1, 16U);
        bench.multi_match = 1U;
        for (uint32_t k = 0U; k < 512U; k++)
        {
            if (AXI_BUF1[k] != AXI_BUF0[k])
            {
                bench.multi_match = 0U;
            }
        }
        if (card.blocks > 8193U)
        {
            bench.read_part = (uint32_t)SD_ReadBlocks(&port, &card, 8192U, AXI_BUF2, 1U);
            bench.sig_part = ((uint32_t)AXI_BUF2[510] << 8U) | AXI_BUF2[511];
        }
        {
            static FATFS fs_ro;

            bench.mount_result =
                (uint32_t)f_mount(&fs_ro, "", 1U); /* reads only: FatFs writes nothing on mount */
            (void)f_mount(NULL, "", 0U); /* unregister the volume: no disk access, cannot fail */
        }
        {
            SD_Info info = {0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U}; /* defined even on error */

            bench.info_result = (uint32_t)SD_ReadInfo(&port, &card, &info);
            bench.speed_class = info.speed_class;
            bench.uhs_grade = info.uhs_grade;
            bench.video_class = info.video_class;
            bench.au_size = info.au_size;
            if (bench.info_result == (uint32_t)SD_OK)
            {
                disk_au_blocks = AuBlocks(info.au_size);
            }
            bench.au_blocks = disk_au_blocks;
            bench.scr_spec = (info.sd_spec << 12U) | (info.sd_spec3 << 8U) | (info.sd_spec4 << 4U) |
                             info.sd_specx;
            bench.bus_widths = info.bus_widths;
            bench.tran_speed = card.csd[0] & 0xFFU;
        }
        bench.step = 6U;
#if BENCH_FAULT_TEST
        FaultTest();
#endif
#if BENCH_IDMA_TEST
        IdmaTest();
#endif
#if BENCH_CREATE_FILE
        CreateFile();
#endif
        SpeedTest();
#if BENCH_FS_TESTS
        FsTests();
#endif
#if BENCH_PULL_TEST
        PullTest(); /* does not return */
#endif
#if BENCH_WRITE_TESTS
        RawTest();
        bench.step = 7U;
#if BENCH_MKFS
        {
            static BYTE work[4096];
            MKFS_PARM opt = {(BENCH_MKFS_EXFAT != 0) ? FM_EXFAT : FM_FAT32, 0U, 0U, 0U, 0U};
            uint32_t m0 = NowMs();

            bench.mkfs_result = (uint32_t)f_mkfs("", &opt, work, sizeof(work));
            bench.mkfs_ms = NowMs() - m0;
            {
                static FATFS fs_m;
                FATFS *pfs;
                DWORD fre = 0U;

                bench.mk_mount = (uint32_t)f_mount(&fs_m, "", 1U);
                if (bench.mk_mount == (uint32_t)FR_OK)
                {
                    bench.mk_type = fs_m.fs_type;
                    bench.mk_volbase = (uint32_t)fs_m.volbase;
                    bench.mk_fatbase = (uint32_t)fs_m.fatbase;
                    bench.mk_fatsize = (uint32_t)fs_m.fsize;
                    bench.mk_nfats = fs_m.n_fats;
                    bench.mk_data = (uint32_t)fs_m.database;
                    bench.mk_csize = fs_m.csize;
                    bench.mk_nclst = (uint32_t)fs_m.n_fatent - 2U;
                    bench.mk_aligned = ((bench.mk_data % disk_au_blocks) == 0U) ? 1U : 0U;
                    if (f_getfree("", &fre, &pfs) == FR_OK)
                    {
                        bench.mk_free = (uint32_t)fre;
                    }
                }
                (void)f_mount(NULL, "", 0U);
                if (SD_ReadBlocks(&port, &card, 0U, AXI_BUF0, 1U) == SD_OK)
                {
                    bench.mk_part = (uint32_t)AXI_BUF0[454] | ((uint32_t)AXI_BUF0[455] << 8U) |
                                    ((uint32_t)AXI_BUF0[456] << 16U) | ((uint32_t)AXI_BUF0[457] << 24U);
                }
            }
        }
#endif
        FatTest();
        bench.fat_spd_result = FatSpeed(0U, 0U, &bench.fat_wr0, &bench.fat_rd0);
        if (bench.fat_spd_result == 0U)
        {
            bench.fat_spd_result = FatSpeed(1U, 0U, &bench.fat_wr1, &bench.fat_rd1);
        }
        if (bench.fat_spd_result == 0U)
        {
            uint32_t rd2 = 0U;

            bench.fat_spd_result = FatSpeed(1U, 1U, &bench.fat_wr2, &rd2);
        }
        bench.step = 8U;
#endif
    }
    /* keep one command path observable: CMD13 every second while a card is selected */
    StackCheck();
    bench.done = 0xD0EU;
    t0 = NowMs();
    for (;;)
    {
        if ((card_ready != 0U) && ((NowMs() - t0) >= 1000U))
        {
            uint32_t s;

            t0 = NowMs();
            (void)SD_GetCardStatus(&port, &card, &s);
            StackCheck();
        }
    }
}
