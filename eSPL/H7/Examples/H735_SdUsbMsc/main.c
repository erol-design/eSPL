/* H735_SdUsbMsc: the microSD card of the STM32H735G-DK shown to a PC as a USB disk (mass storage,
 * bulk-only transport). NOT a product image: the STM32H735 is not a supported device of this
 * library (see Examples/H735_SdBench). SD path: eSPL SDMMC driver + SD card layer
 * (eSPL/SD/stm32h7), 4 bit, high speed 50 MHz. USB path: TinyUSB 0.21.0-espl dwc2 + MSC class on
 * the USB1 OTG_HS core with its internal full-speed PHY (UM2679 CN14, Micro-AB "USB OTG FS": PA11
 * DM, PA12 DP), 48 MHz from HSI48 trimmed by the CRS on the USB SOF. Supply and clocks are set here
 * with plain register writes for the H735 (RM0468).
 *
 * Use: power the board from the ST-LINK USB (CN15), then connect CN14 to the PC. The PC sees one
 * removable disk (the card's FAT32 volume). The firmware never mounts the file system itself: the
 * PC is the only user of the card while connected. State for the debugger: the structure `app`. */
#include <string.h>
#include "stm32h7xx.h"
#include "stm32h7_status.h"
#include "stm32h7_rcc.h"
#include "stm32h7_sdmmc.h"
#include "sd_card.h"
#include "tusb.h"

/* ---- H735 register values (RM0468 Rev 3) ---- */
#define H735_PWR_CR3 (*(volatile uint32_t *)0x5802480CUL)
#define H735_PWR_CSR1 (*(volatile uint32_t *)0x58024804UL)
#define H735_CR3_SUPPLY_MASK 0x3FUL /* SDLEVEL 5:4, SDEXTHP 3, SDEN 2, LDOEN 1, BYPASS 0 */
#define H735_CR3_DIRECT_SMPS 0x04UL /* Table 30 ID 2: Direct SMPS (UM2679 default) */
#define H735_CSR1_ACTVOSRDY (1UL << 13U)
#define H735_CR3_USB33DEN (1UL << 24U) /* VDD33USB level detector */
#define H735_CR3_USB33RDY (1UL << 26U)

#define POLLS 1000000U
#define USB_AF 10U
#define SD_AF 12U

/* MSC_DCACHE = 1: D-cache on (as in a product); the SD card layer cleans / invalidates the AXI
 * bounce buffer around every IDMA transfer (SD_Port.cache = 1, buffer 32-byte aligned, whole
 * lines). TinyUSB runs without DMA (FIFO mode) and its buffers are in DTCM: the cache does not
 * touch them. */
#ifndef MSC_DCACHE
#define MSC_DCACHE 1
#endif

typedef struct
{
    uint32_t stage;       /* last init stage reached; 0xD0E: running */
    uint32_t fail;        /* first failing stage, 0 none */
    uint32_t sd_result;   /* SD_Init result (SD_Result) */
    uint32_t blocks;      /* card capacity in 512-byte blocks */
    uint32_t bus_hz;      /* SDMMC_CK */
    uint32_t mounted;     /* 1: configured by the host */
    uint32_t rd_bytes;    /* bytes read by the host */
    uint32_t wr_bytes;    /* bytes written by the host */
    uint32_t io_errors;   /* failed SD transfers */
    uint32_t last_sd_err; /* last failing SD_Result */
    uint32_t range_err;   /* host request outside the card */
    uint32_t scsi_unsup;  /* unsupported SCSI commands */
    uint32_t
        fault_code; /* fault handler: 1 NMI, 2 HardFault, 3 MemManage, 4 BusFault, 5 UsageFault */
    uint32_t fault_cfsr;
    uint32_t late_writes; /* WRITE(10) pieces written to the card after the callback returned */
    uint32_t late_err;    /* such a late write failed: the card is reported faulty until reset */
} App;

volatile App app;

static volatile uint32_t ms_ticks;
static SD_Port port;
static SD_Card card;
static uint32_t card_ready;

/* IDMA-reachable bounce buffer (SDMMC1: first 128 KiB of AXI SRAM), 64 KiB room */
#define AXI_BOUNCE ((uint8_t *)0x24000000UL)
#define AXI_WORK ((void *)0x24010000UL) /* 64-byte CMD6 status block, after the bounce buffer */
_Static_assert(CFG_TUD_MSC_EP_BUFSIZE <= 0x10000, "the MSC piece must fit the bounce buffer");

void SysTick_Handler(void)
{
    ms_ticks++;
}

static uint32_t NowMs(void)
{
    return ms_ticks;
}

/* TinyUSB time base (OPT_OS_NONE) */
uint32_t tusb_time_millis_api(void)
{
    return ms_ticks;
}

static void Fault(uint32_t code)
{
    app.fault_code = code;
    app.fault_cfsr = SCB->CFSR;
    RCC->AHB3RSTR |= RCC_AHB3RSTR_SDMMC1RST; /* no IDMA transfer runs on after the fault */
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

/* USB1 OTG_HS interrupt = TinyUSB rhport 1 */
void OTG_HS_IRQHandler(void)
{
    tud_int_handler(BOARD_TUD_RHPORT);
    __DSB(); /* the flag writes complete before the return (no retrigger) */
}

static void Stop(uint32_t stage)
{
    if (app.fail == 0U)
    {
        app.fail = stage;
    }
    for (;;)
    {
    }
}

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

static uint32_t WaitBit(volatile uint32_t *reg, uint32_t bit)
{
    uint32_t n;

    for (n = 0U; n < POLLS; n++)
    {
        if ((*reg & bit) != 0U)
        {
            return 1U;
        }
    }
    return 0U;
}

/* Direct SMPS (written once after POR; the same value again is harmless), VOS1, PLL1 from HSI / 4 =
 * 16 MHz, VCO x 50 = 800 MHz (wide range 192..836 MHz): P / 2 = 400 MHz ck_sys (CPU), Q / 16 =
 * 50 MHz SDMMC kernel. AXI / AHB 200 MHz (HPRE / 2), APB1..4 100 MHz (/ 2). Flash: VOS1, AXI
 * 200 MHz -> 2 wait states, WRHIGHFREQ 2 (RM0468 Table 16). */
static void ClockInit(void)
{
    uint32_t cr3 = H735_PWR_CR3;
    uint32_t n;

    if ((cr3 & H735_CR3_SUPPLY_MASK) != H735_CR3_DIRECT_SMPS)
    {
        H735_PWR_CR3 = (cr3 & ~H735_CR3_SUPPLY_MASK) | H735_CR3_DIRECT_SMPS;
    }
    if (WaitBit(&H735_PWR_CSR1, H735_CSR1_ACTVOSRDY) == 0U)
    {
        Stop(1U);
    }
    /* VOS1 before the frequency goes up (RM0468 PWR_D3CR: 11 = scale 1) */
    PWR->D3CR = (PWR->D3CR & ~PWR_D3CR_VOS_Msk) | (3UL << PWR_D3CR_VOS_Pos);
    (void)PWR->D3CR; /* read back: VOSRDY is valid one APB cycle after the write */
    if (WaitBit(&PWR->D3CR, PWR_D3CR_VOSRDY) == 0U)
    {
        Stop(4U);
    }
    FLASH->ACR = (FLASH->ACR & ~(FLASH_ACR_LATENCY_Msk | FLASH_ACR_WRHIGHFREQ_Msk)) |
                 (2UL << FLASH_ACR_LATENCY_Pos) | (2UL << FLASH_ACR_WRHIGHFREQ_Pos);
    if ((FLASH->ACR & FLASH_ACR_LATENCY_Msk) != (2UL << FLASH_ACR_LATENCY_Pos))
    {
        Stop(5U); /* wait states not taken: do not raise the clock */
    }
    /* bus prescalers before the switch: AXI/AHB / 2, every APB / 2 */
    RCC->D1CFGR =
        (RCC->D1CFGR & ~(RCC_D1CFGR_D1CPRE_Msk | RCC_D1CFGR_HPRE_Msk | RCC_D1CFGR_D1PPRE_Msk)) |
        (8UL << RCC_D1CFGR_HPRE_Pos) | (4UL << RCC_D1CFGR_D1PPRE_Pos);
    RCC->D2CFGR = (RCC->D2CFGR & ~(RCC_D2CFGR_D2PPRE1_Msk | RCC_D2CFGR_D2PPRE2_Msk)) |
                  (4UL << RCC_D2CFGR_D2PPRE1_Pos) | (4UL << RCC_D2CFGR_D2PPRE2_Pos);
    RCC->D3CFGR = (RCC->D3CFGR & ~RCC_D3CFGR_D3PPRE_Msk) | (4UL << RCC_D3CFGR_D3PPRE_Pos);
    RCC->CR &= ~RCC_CR_PLL1ON;
    for (n = 0U; (n < POLLS) && ((RCC->CR & RCC_CR_PLL1RDY) != 0U); n++)
    {
    }
    if ((RCC->CR & RCC_CR_PLL1RDY) != 0U)
    {
        Stop(2U);
    }
    RCC->PLLCKSELR = (RCC->PLLCKSELR & ~(RCC_PLLCKSELR_PLLSRC_Msk | RCC_PLLCKSELR_DIVM1_Msk)) |
                     (4UL << RCC_PLLCKSELR_DIVM1_Pos);
    RCC->PLLCFGR = (RCC->PLLCFGR & ~(RCC_PLLCFGR_PLL1RGE_Msk | RCC_PLLCFGR_PLL1VCOSEL_Msk |
                                     RCC_PLLCFGR_PLL1FRACEN_Msk | RCC_PLLCFGR_DIVP1EN_Msk |
                                     RCC_PLLCFGR_DIVQ1EN_Msk | RCC_PLLCFGR_DIVR1EN_Msk)) |
                   (3UL << RCC_PLLCFGR_PLL1RGE_Pos) | RCC_PLLCFGR_DIVP1EN | RCC_PLLCFGR_DIVQ1EN;
    RCC->PLL1DIVR = ((50UL - 1UL) << RCC_PLL1DIVR_N1_Pos) | ((2UL - 1UL) << RCC_PLL1DIVR_P1_Pos) |
                    ((16UL - 1UL) << RCC_PLL1DIVR_Q1_Pos) | ((2UL - 1UL) << RCC_PLL1DIVR_R1_Pos);
    RCC->CR |= RCC_CR_PLL1ON;
    if (WaitBit(&RCC->CR, RCC_CR_PLL1RDY) == 0U)
    {
        Stop(3U);
    }
    RCC->D1CCIPR &= ~RCC_D1CCIPR_SDMMCSEL; /* pll1_q_ck */
    RCC->CFGR = (RCC->CFGR & ~RCC_CFGR_SW_Msk) | RCC_CFGR_SW_PLL1;
    for (n = 0U; (n < POLLS) && ((RCC->CFGR & RCC_CFGR_SWS_Msk) != RCC_CFGR_SWS_PLL1); n++)
    {
    }
    if ((RCC->CFGR & RCC_CFGR_SWS_Msk) != RCC_CFGR_SWS_PLL1)
    {
        Stop(6U);
    }
    SCB_EnableICache(); /* code runs from flash with 2 wait states */
#if MSC_DCACHE
    SCB_EnableDCache();
#endif
}

/* USB: VDD33USB detector, HSI48 -> USBSEL, CRS (SYNC = OTG HS SOF, RM0468 default), OTG_HS bus
 * clock, PA11 / PA12 AF10. */
static void UsbInit(void)
{
    H735_PWR_CR3 |= H735_CR3_USB33DEN;
    if (WaitBit(&H735_PWR_CR3, H735_CR3_USB33RDY) == 0U)
    {
        Stop(10U);
    }
    RCC->CR |= RCC_CR_HSI48ON;
    if (WaitBit(&RCC->CR, RCC_CR_HSI48RDY) == 0U)
    {
        Stop(11U);
    }
    RCC->D2CCIP2R = (RCC->D2CCIP2R & ~RCC_D2CCIP2R_USBSEL_Msk) | (3UL << RCC_D2CCIP2R_USBSEL_Pos);
    RCC->APB1HENR |= RCC_APB1HENR_CRSEN;
    (void)RCC->APB1HENR; /* read back: the CRS clock is on before its registers are written */
    CRS->CR |= CRS_CR_AUTOTRIMEN | CRS_CR_CEN;
    RCC->AHB4ENR |= RCC_AHB4ENR_GPIOAEN;
    (void)RCC->AHB4ENR; /* read back: the GPIOA clock is on before its registers are written */
    PinSet(GPIOA, 11U, 2U, 0U, USB_AF);
    PinSet(GPIOA, 12U, 2U, 0U, USB_AF);
    RCC->AHB1ENR = (RCC->AHB1ENR & ~RCC_AHB1ENR_USB1OTGHSULPIEN) | RCC_AHB1ENR_USB1OTGHSEN;
    (void)RCC->AHB1ENR; /* read back: the OTG clock is on before TinyUSB touches the core */
}

static void SdInit(void)
{
    uint32_t pin;

    RCC->AHB4ENR |= RCC_AHB4ENR_GPIOCEN | RCC_AHB4ENR_GPIODEN | RCC_AHB4ENR_GPIOFEN;
    (void)RCC->AHB4ENR; /* read back: the GPIO clocks are on before their registers are written */
    for (pin = 8U; pin <= 11U; pin++)
    {
        PinSet(GPIOC, pin, 2U, 1U, SD_AF); /* D0..D3, pull-up */
    }
    PinSet(GPIOC, 12U, 2U, 0U, SD_AF); /* CK */
    PinSet(GPIOD, 2U, 2U, 1U, SD_AF);  /* CMD, pull-up */
    PinSet(GPIOF, 5U, 0U, 1U, 0U);     /* card detect, low = card in */
    if ((RCC_EnablePeriphClock(RCC_PERIPH_SDMMC1) != SPL_OK) ||
        (RCC_AssertPeriphReset(RCC_PERIPH_SDMMC1) != SPL_OK) ||
        (RCC_ReleasePeriphReset(RCC_PERIPH_SDMMC1) != SPL_OK))
    {
        Stop(20U);
    }
    port.instance = SDMMC1;
    port.ker_hz = 50000000U;
    port.data_hz = 50000000U; /* high speed when the card supports it */
    port.now_ms = NowMs;
    port.card_present = NULL;
    port.cache = (MSC_DCACHE != 0) ? 1U : 0U;
    port.work = AXI_WORK;
    port.pre_erase = 0U;
    app.sd_result = (uint32_t)SD_Init(&port, &card);
    if (app.sd_result == (uint32_t)SD_OK)
    {
        card_ready = 1U;
        app.blocks = card.blocks;
        app.bus_hz = card.bus_hz;
    }
}

/* ---- TinyUSB MSC callbacks ---- */
void tud_mount_cb(void)
{
    app.mounted = 1U;
}

void tud_umount_cb(void)
{
    app.mounted = 0U;
}

void tud_msc_inquiry_cb(uint8_t lun, uint8_t vendor_id[8], uint8_t product_id[16],
                        uint8_t product_rev[4])
{
    (void)lun; /* one LUN */
    (void)memcpy(vendor_id, "eSPL    ", 8U);
    (void)memcpy(product_id, "H735 SD Card    ", 16U);
    (void)memcpy(product_rev, "1.0 ", 4U);
}

/* ---- Late (overlapped) write ----
 * The WRITE(10) callback only copies the USB piece to the bounce buffer and returns: TinyUSB then
 * receives the next piece into its own buffer (USB interrupt) while the main loop writes the bounce
 * buffer to the card. Two buffers, USB and SD work at the same time.
 * Cost: the status of the last piece of a command goes to the host before that piece is on the
 * card. A failed late write is therefore not hidden: late_fault stays set until reset and every
 * later command (TEST UNIT READY, READ, WRITE, SYNCHRONIZE CACHE) fails with MEDIUM ERROR / WRITE
 * ERROR, so the host sees the card as faulty instead of trusting data that is not there. */
static uint32_t late_pending;
static uint32_t late_lba;
static uint32_t late_count;
static uint32_t late_fault;

static void LateWrite(void)
{
    SD_Result r;

    if (late_pending == 0U)
    {
        return;
    }
    late_pending = 0U;
    r = SD_WriteBlocks(&port, &card, late_lba, AXI_BOUNCE, late_count);
    if (r != SD_OK)
    {
        app.io_errors++;
        app.late_err++;
        app.last_sd_err = (uint32_t)r;
        late_fault = 1U;
        return;
    }
    app.late_writes++;
    app.wr_bytes += late_count * 512U;
}

/* Every command first finishes the late write (keeps the order of card accesses) and fails while a
 * late write has failed. */
static bool LateOk(uint8_t lun)
{
    LateWrite();
    if (late_fault != 0U)
    {
        tud_msc_set_sense(lun, SCSI_SENSE_MEDIUM_ERROR, 0x0CU, 0x00U); /* WRITE ERROR */
        return false;
    }
    return true;
}

bool tud_msc_test_unit_ready_cb(uint8_t lun)
{
    if (card_ready == 0U)
    {
        tud_msc_set_sense(lun, SCSI_SENSE_NOT_READY, 0x3AU, 0x00U); /* MEDIUM NOT PRESENT */
        return false;
    }
    return LateOk(lun);
}

void tud_msc_capacity_cb(uint8_t lun, uint32_t *block_count, uint16_t *block_size)
{
    (void)lun;
    *block_count = (card_ready != 0U) ? card.blocks : 0U;
    *block_size = 512U;
}

bool tud_msc_start_stop_cb(uint8_t lun, uint8_t power_condition, bool start, bool load_eject)
{
    (void)power_condition;
    (void)start;
    (void)load_eject; /* "eject" from the PC: the late write reaches the card first */
    return LateOk(lun);
}

static bool RangeOk(uint8_t lun, uint32_t lba, uint32_t offset, uint32_t bufsize)
{
    uint32_t n = bufsize / 512U;

    if ((card_ready == 0U) || (offset != 0U) || ((bufsize % 512U) != 0U) || (n == 0U) ||
        (lba >= card.blocks) || (n > (card.blocks - lba)))
    {
        app.range_err++;
        tud_msc_set_sense(lun, SCSI_SENSE_ILLEGAL_REQUEST, 0x21U, 0x00U); /* LBA OUT OF RANGE */
        return false;
    }
    return true;
}

int32_t tud_msc_read10_cb(uint8_t lun, uint32_t lba, uint32_t offset, void *buffer,
                          uint32_t bufsize)
{
    SD_Result r;

    if (!LateOk(lun) || !RangeOk(lun, lba, offset, bufsize))
    {
        return -1;
    }
    r = SD_ReadBlocks(&port, &card, lba, AXI_BOUNCE, bufsize / 512U);
    if (r != SD_OK)
    {
        app.io_errors++;
        app.last_sd_err = (uint32_t)r;
        tud_msc_set_sense(lun, SCSI_SENSE_MEDIUM_ERROR, 0x11U, 0x00U); /* UNRECOVERED READ ERROR */
        return -1;
    }
    (void)memcpy(buffer, AXI_BOUNCE, bufsize);
    app.rd_bytes += bufsize;
    return (int32_t)bufsize;
}

int32_t tud_msc_write10_cb(uint8_t lun, uint32_t lba, uint32_t offset, uint8_t *buffer,
                           uint32_t bufsize)
{
    if (!LateOk(lun) || !RangeOk(lun, lba, offset, bufsize))
    {
        return -1;
    }
    (void)memcpy(AXI_BOUNCE, buffer, bufsize); /* TinyUSB may refill its buffer from now on */
    late_lba = lba;
    late_count = bufsize / 512U;
    late_pending = 1U; /* written by the main loop after tud_task (LateWrite) */
    return (int32_t)bufsize;
}

int32_t tud_msc_scsi_cb(uint8_t lun, uint8_t const scsi_cmd[16], void *buffer, uint16_t bufsize)
{
    (void)buffer;
    (void)bufsize;
    if (scsi_cmd[0] == 0x35U) /* SYNCHRONIZE CACHE (10): the late write reaches the card here */
    {
        return LateOk(lun) ? 0 : -1;
    }
    app.scsi_unsup++;
    tud_msc_set_sense(lun, SCSI_SENSE_ILLEGAL_REQUEST, 0x20U,
                      0x00U); /* INVALID COMMAND OPERATION CODE */
    return -1;
}

int main(void)
{
    tusb_rhport_init_t dev_init = {.role = TUSB_ROLE_DEVICE, .speed = TUSB_SPEED_FULL};

    app.stage = 1U;
    SCB->SHCSR |= SCB_SHCSR_USGFAULTENA_Msk | SCB_SHCSR_BUSFAULTENA_Msk | SCB_SHCSR_MEMFAULTENA_Msk;
    ClockInit();
    /* reload 400000 fits the 24-bit SysTick counter: SysTick_Config cannot fail here */
    (void)SysTick_Config(400000U); /* 1 ms at 400 MHz (SysTick on the CPU clock) */
    app.stage = 2U;
    SdInit();
    app.stage = 3U;
    UsbInit();
    app.stage = 4U;
    if (!tusb_init(BOARD_TUD_RHPORT, &dev_init))
    {
        Stop(30U);
    }
    app.stage = 0xD0EU;
    for (;;)
    {
        tud_task();
        LateWrite(); /* USB keeps receiving the next piece in its interrupt meanwhile */
    }
}
