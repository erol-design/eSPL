/* H753_TinyUsbComposite - STM32H7 SPL + TinyUSB 0.21.0 (dwc2) composite example (NUCLEO-H753ZI, USB OTG FS connector CN13).
 *
 * Purpose: a device Windows uses without any driver installation or PC tool: three functions on one USB connection
 *   CDC ACM   virtual COM port (usbser.sys): line echo and a small command shell ('help')
 *   MSC       64 KB RAM disk, FAT12 (USBSTOR): README.TXT and a live STATUS.TXT; files written are lost at power-off
 *   HID       boot keyboard (kbdhid.sys): the USER button B1 (PC13) types "eSPL H753 TinyUSB" + Enter; 'keys <text>' types text
 *
 * Layers:
 *   board (this file)     clock, LED, button, main loop, CDC shell, keyboard typing
 *   msc_disk.c            RAM disk and the tud_msc_* callbacks
 *   usb_descriptors.c     IAD composite descriptors (usb_app_config.h: VID / PID / endpoints)
 *   USB/port/stm32h7      USB supply, HSI48 + USBSEL + CRS, pins, OTG clock, interrupt, UID
 *   ThirdParty/tinyusb    USB stack (0.21.0-espl fork, portable/synopsys/dwc2)
 *
 * The board part (supply, clock, VCP log, fault policy, exception record, stack guard, IWDG) is the one of H753_TinyUsbVendor,
 * which documents it in detail; this example drops the vendor-only parts (WinUSB, test requests, loopback deadline).
 * Clock: PLL1 400 MHz from HSI (EXAMPLE_FAST_CLOCK). USB 48 MHz = HSI48 + CRS (USB2 SOF).
 * Pins: PA11 DM, PA12 DP (AF10), PA9 VBUS (analog); CN13 USB OTG FS. PC13 USER button (board pull-down, pressed = high).
 * BOARD WARNING (UM2407 7.6.6): CN13 CANNOT power the board; power the board from ST-LINK CN1 first, then plug in the CN13 cable.
 * LED LD1 (PB0): not connected 4 Hz, enumerated 1 Hz, suspend off, init failure = steady on; 'led on|off|auto' overrides it.
 * Error policy: fault stages 1..9 board and clock, 20..22 LED / button, 30..40 USB port (usb_port.h), 50 tusb_init, 51 IWDG. */
#include <stdint.h>
#include <string.h>
#include "stm32h7xx.h"
#include "stm32h7_status.h"
#include "stm32h7_rcc.h"
#include "stm32h7_gpio.h"
#include "stm32h7_pwr.h"
#include "stm32h7_crs.h"
#include "stm32h7_iwdg.h"
#include "stm32h7_dbgmcu.h"
#include "stm32h7_flash.h"
#include "tusb.h"
#include "usb_port.h"
#include "msc_disk.h"
#define SYSCLK_HZ 64000000UL /* HSI 64 MHz, HSIDIV /1 (reset): clock until board_init */

/* CPU clock: 1 = PLL1 from HSI (64 / 4 x 50 = 800 MHz VCO, P / 2 = 400 MHz SYSCLK, AHB 200 MHz, APB 100 MHz, VOS1). The USB kernel
 * clock stays HSI48 + CRS (PLL1 Q is not enabled). A faster CPU shortens the per-packet work of the TinyUSB slave-mode FIFO path
 * (bulk throughput). 0 = HSI 64 MHz. */
#define EXAMPLE_FAST_CLOCK 1
#define FAST_SYSCLK_HZ 400000000UL
#define FAST_AHB_HZ    200000000UL
#define FAST_APB1_HZ   100000000UL
/* bounded readiness polls (VOS, PLL, SYSCLK switch; CCL-2 WDG-11). Measured per turn (DWT, 2026-11-25): VOS 116 clocks, PLL1
 * ready 55 clocks at 64 MHz: upper bounds 3.6 s / 1.7 s (SYSCLK readback at 400 MHz about 0.4 s). They run in clock_up(), before
 * the IWDG starts, so a hang here is a stop with fault stage 5 / 7 / 9 after the bound, not a watchdog reset. */
#define CLOCK_POLLS    2000000U

#define LED_PORT GPIOB
#define LED_PIN  0U /* LD1 green */

/* Status output to the ST-LINK virtual COM port (USART3 PD8, 115200 8N1): init steps and USB / CRS status once per second.
 * Diagnostics only; set to 0 and it is not compiled (less code and RAM). */
#define EXAMPLE_VCP_LOG 1

#define BTN_PORT GPIOC
#define BTN_PIN  13U /* B1 USER, pressed = high */
#define BTN_DEBOUNCE_MS 20U

/* Independent watchdog (IWDG, test plan F4): 1 = the main loop refreshes it every round; if the loop hangs, IWDG resets after
 * about 2 s (RCC flag IWDG1RSTF at startup, field 'iwdg'). Once started, IWDG cannot be stopped (until reset); it is frozen in
 * DBGMCU so that it does not count while the debugger halts during development. LSI 29.4..33.6 kHz, prescaler /16, reload 4095:
 * shortest time 4095 * 16 / 33600 = 1.95 s. 0 = no watchdog (old behavior). */
#define EXAMPLE_IWDG 1
#define IWDG_PRESCALER_CODE 2U /* /16 */
#define IWDG_RELOAD_COUNT   0xFFFU

/* ---- Visible state (watched with the debugger) ---- */
typedef struct
{
    uint32_t mount_count;
    uint32_t umount_count;
    uint32_t suspend_count;
    uint32_t cdc_rx_bytes;    /* read from the CDC OUT endpoint */
    uint32_t cdc_tx_dropped;  /* shell output bytes that did not fit into the CDC TX FIFO (host not reading) */
    uint32_t cdc_lines;       /* shell command lines processed */
    uint32_t hid_reports;     /* keyboard reports queued */
    uint32_t button_presses;  /* debounced B1 presses */
    uint32_t kbd_timeouts;    /* text dropped: the keyboard IN endpoint did not complete within IN_DEADLINE_MS */
    uint32_t cdc_tx_timeouts; /* CDC TX FIFO cleared: no IN progress within IN_DEADLINE_MS */
    uint32_t in_recover;      /* IN deadline expired after a lost event: software reconnect started */
    uint32_t reconnect_count; /* software reconnects completed */
} usb_stats_t;

volatile usb_stats_t g_usb_stats;
volatile uint32_t fault_stage; /* 0 = no error */

static volatile uint32_t s_ms;
static uint32_t s_blink_ms = 125U;
static uint8_t s_led_mode; /* 0 auto (USB state), 1 on, 2 off ('led' command) */
static uint8_t s_kbd_leds; /* host keyboard LED state from SET_REPORT (tud_task context only) */

/* RTC backup registers (RTC->BKPxR): not affected by a system reset, so the fault record and the init retry counter can be read after
 * the reset. (.bss.noinit was tried: the Keil linker places it in the zero-initialized ZI region and the record was lost.) Validity
 * by a magic number. For register access the backup domain access (PWR DBP) and the RTC APB clock are enabled; if that fails,
 * no record and no retry. */
#define FAULT_MAGIC       0x46414C54UL /* "FALT" */
#define RETRY_MAGIC       0x52545259UL /* "RTRY" */
#define FAULT_MAX_RETRIES 3U
#define BKP_FMAGIC        (RTC->BKP0R)
#define BKP_KIND          (RTC->BKP1R) /* 1 NMI, 2 HardFault, 3 stack guard */
#define BKP_PC            (RTC->BKP2R)
#define BKP_LR            (RTC->BKP3R)
#define BKP_CFSR          (RTC->BKP4R)
#define BKP_HFSR          (RTC->BKP5R)
#define BKP_BFAR          (RTC->BKP6R)
#define BKP_MMFAR         (RTC->BKP7R)
#define BKP_RMAGIC        (RTC->BKP8R)
#define BKP_RCOUNT        (RTC->BKP9R)
#define IWDG_MAGIC        0x49574447UL /* "IWDG" */
#define BKP_WCOUNT        (RTC->BKP10R) /* IWDG reset counter (CCL-2 WDG-06); the backup domain is cleared on POR */
#define BKP_WMAGIC        (RTC->BKP11R) /* IWDG_MAGIC while BKP_WCOUNT is valid (CCL-2 RST-03) */
#define STAGE_MAGIC       0x53544745UL /* "STGE" */
#define BKP_FSTAGE        (RTC->BKP12R) /* fault() stage of the previous run (CCL-2 WDG-05b) */
#define BKP_SMAGIC        (RTC->BKP13R) /* STAGE_MAGIC while BKP_FSTAGE is valid */
/* Read by both the exception handler and the main loop (CCL-2 KSM-22): volatile. */
static volatile uint8_t s_bkp_ready;

static void bkp_init(void)
{
    if ((PWR_SetBackupAccess(1U) == SPL_OK) && (RCC_EnablePeriphClock(RCC_PERIPH_RTCAPB) == SPL_OK))
    {
        s_bkp_ready = 1U;
    }
}

void SysTick_Handler(void)
{
    s_ms++;
}

/* TinyUSB time source with OPT_OS_NONE (osal_none.h). */
uint32_t tusb_time_millis_api(void)
{
    return s_ms;
}

#if EXAMPLE_VCP_LOG
static void vcp_init(void)
{
    /* Raw register access (no SPL call): works even before board_init, to isolate the point of a hang. PD8 = USART3_TX AF7. */
    RCC->AHB4ENR |= RCC_AHB4ENR_GPIODEN;
    RCC->APB1LENR |= RCC_APB1LENR_USART3EN;
    (void)RCC->APB1LENR;
    GPIOD->OSPEEDR = (GPIOD->OSPEEDR & ~(3UL << 16U)) | (3UL << 16U);
    GPIOD->AFR[1] = (GPIOD->AFR[1] & ~(0xFUL << 0U)) | (7UL << 0U);
    GPIOD->MODER = (GPIOD->MODER & ~(3UL << 16U)) | (2UL << 16U);
    USART3->BRR = SYSCLK_HZ / 115200UL;
    USART3->CR1 = USART_CR1_UE | USART_CR1_TE;
}

/* VCP poll limit (CCL-2 WDG-11): one character at 115200 bit/s takes 87 us. A loop round measured 11 core clocks at 64 MHz and
 * 20 at 400 MHz (DWT, 2026-11-25): 5000 rounds = 0.86 ms / 0.25 ms, 3 to 10 times the character time. After one timeout the
 * output is marked stalled and later characters are dropped at once until TXE is seen again (CCL-2 PRT-11): a stuck USART costs
 * one timeout per vcp_status line (0.25 ms at 400 MHz) instead of 380 (95 ms), so tud_task keeps its turn within the USB 50 ms
 * request limit. */
#define VCP_POLL_MAX 5000U

static volatile uint32_t s_vcp_lost; /* chars dropped on timeout, undrained outputs (CCL-2 KSM-32); exception handler writes too (KSM-22) */
static uint8_t s_vcp_stalled;        /* 1 after a TXE timeout, until TXE is seen again (main loop only) */

static void vcp_putc(char c)
{
    uint32_t t = (s_vcp_stalled != 0U) ? 1U : VCP_POLL_MAX;

    while (((USART3->ISR & USART_ISR_TXE_TXFNF) == 0U) && (t != 0U))
    {
        t--;
    }
    if (t == 0U)
    {
        s_vcp_stalled = 1U;
        s_vcp_lost++; /* TXE did not come: no write (data is not overwritten), the character is dropped */
        return;
    }
    s_vcp_stalled = 0U;
    USART3->TDR = (uint32_t)(uint8_t)c;
}

static void vcp_str(const char *p)
{
    while (*p != 0)
    {
        vcp_putc(*p);
        p++;
    }
}

static void vcp_kv(const char *k, uint32_t v)
{
    uint32_t i;

    vcp_putc(' ');
    vcp_str(k);
    vcp_str("=0x");
    for (i = 0U; i < 8U; i++)
    {
        uint32_t d = (v >> (28U - (4U * i))) & 0xFU;

        vcp_putc((char)((d < 10U) ? ('0' + d) : ('A' + d - 10U)));
    }
}

static void vcp_drain(void); /* defined below: bounded wait for the last byte to leave the line (TC) */


/* Once per second: OTG GINTSTS / DSTS, counters. */
static uint32_t stack_used_bytes(void);

static void vcp_status(void)
{
    static uint32_t last;
    const msc_disk_stats_t *ms = msc_disk_stats();

    if ((s_ms - last) < 1000U)
    {
        return;
    }
    last = s_ms;
    vcp_str("[usb]");
    vcp_kv("GINTSTS", USB2_OTG_FS->GINTSTS);
    vcp_kv("DSTS", *(volatile uint32_t *)(USB2_OTG_FS_PERIPH_BASE + 0x808UL));
    vcp_kv("mount", g_usb_stats.mount_count);
    vcp_kv("susp", g_usb_stats.suspend_count);
    vcp_kv("crs_err", usb_port_crs_error_count());
    vcp_kv("v33_lost", usb_port_supply_fault_count());
    vcp_kv("vcp_lost", s_vcp_lost);
    vcp_kv("stk", stack_used_bytes());
    vcp_kv("dwc2_to", usb_port_dwc2_timeout_count());
    vcp_kv("evdrop", usb_port_event_drop_count());
    vcp_kv("rxdrop", usb_port_rx_drop_bytes());
    vcp_kv("intoc", usb_port_in_timeout_count());
    vcp_kv("evskip", tud_event_skip_count());
    vcp_kv("cdc_rx", g_usb_stats.cdc_rx_bytes);
    vcp_kv("cdc_drop", g_usb_stats.cdc_tx_dropped);
    vcp_kv("msc_rd", ms->read_bytes);
    vcp_kv("msc_wr", ms->write_bytes);
    vcp_kv("msc_err", ms->range_errors);
    vcp_kv("scsi_no", ms->scsi_refused);
    vcp_kv("keys", g_usb_stats.hid_reports);
    vcp_kv("btn", g_usb_stats.button_presses);
    vcp_kv("kbd_to", g_usb_stats.kbd_timeouts);
    vcp_kv("cdc_to", g_usb_stats.cdc_tx_timeouts);
    vcp_kv("irec", g_usb_stats.in_recover);
    vcp_kv("clserr", tud_class_error_count());
    vcp_str("\r\n");
}
#define VCP_STAGE(msg) do { vcp_str(msg "\r\n"); vcp_drain(); } while (0)
#else
#define VCP_STAGE(msg) ((void)0)
#endif

#if EXAMPLE_VCP_LOG
/* Bounded wait for the last byte to leave the line (before reset: so the text is not cut). Raw register, no SPL call. */
static void vcp_drain(void)
{
    uint32_t t = VCP_POLL_MAX;

    while (((USART3->ISR & USART_ISR_TC) == 0U) && (t != 0U))
    {
        t--;
    }
    if (t == 0U)
    {
        s_vcp_lost++; /* TC did not come: the output may be cut short; the counter shows in field 'vcp_lost' */
    }
}
#endif

#if EXAMPLE_VCP_LOG
/* On timeout exc_putc / exc_drain return silently (CCL-2 KSM-32, deliberate deviation, kept after the G6 run): there is no channel
 * to report on (the VCP is the report itself), the exception record was written to the backup registers before this and an
 * unconditional reset follows right after; the loss is only diagnostic text.
 * Separate, stateless VCP output for the exception path (CCL-2 KSM-21): does not call the main loop vcp_* functions (s_vcp_lost state),
 * only local variables and USART3 registers; each byte waits a bounded time, on timeout the byte is dropped. Since the handler resets
 * afterwards, corrupting the interrupted main loop output does not matter. */
static void exc_putc(char c)
{
    uint32_t t = VCP_POLL_MAX;

    while (((USART3->ISR & USART_ISR_TXE_TXFNF) == 0U) && (t != 0U))
    {
        t--;
    }
    if (t != 0U)
    {
        USART3->TDR = (uint32_t)(uint8_t)c;
    }
}

static void exc_str(const char *p)
{
    while (*p != 0)
    {
        exc_putc(*p);
        p++;
    }
}

static void exc_kv(const char *k, uint32_t v)
{
    uint32_t i;

    exc_putc(' ');
    exc_str(k);
    exc_str("=0x");
    for (i = 0U; i < 8U; i++)
    {
        uint32_t d = (v >> (28U - (4U * i))) & 0xFU;

        exc_putc((char)((d < 10U) ? ('0' + d) : ('A' + d - 10U)));
    }
}

static void exc_drain(void)
{
    uint32_t t = VCP_POLL_MAX;

    while (((USART3->ISR & USART_ISR_TC) == 0U) && (t != 0U))
    {
        t--;
    }
}
#endif

/* Common body of the fault handlers: write the record, print on the VCP, reset. frame NULL: no stacked frame (stack guard, kind 3). */
static void fault_record_and_reset(uint32_t kind, const uint32_t *frame)
{
    const uint32_t pc = (frame != 0) ? frame[6] : 0U; /* stacked frame: r0 r1 r2 r3 r12 lr pc xpsr */
    const uint32_t lr = (frame != 0) ? frame[5] : 0U;

    if (s_bkp_ready != 0U)
    {
        BKP_KIND = kind;
        BKP_PC = pc;
        BKP_LR = lr;
        BKP_CFSR = SCB->CFSR;
        BKP_HFSR = SCB->HFSR;
        BKP_BFAR = SCB->BFAR;
        BKP_MMFAR = SCB->MMFAR;
        BKP_FMAGIC = FAULT_MAGIC;
    }
#if EXAMPLE_VCP_LOG
    exc_str("\r\nEXCEPTION");
    exc_kv("kind", kind);
    exc_kv("pc", pc);
    exc_kv("lr", lr);
    exc_kv("cfsr", SCB->CFSR);
    exc_kv("hfsr", SCB->HFSR);
    exc_str("\r\n");
    exc_drain();
#endif
    NVIC_SystemReset();
}

void nmi_c(const uint32_t *sp);
void nmi_c(const uint32_t *sp)
{
    fault_record_and_reset(1U, sp);
}

/* Passes the stacked frame (MSP / PSP, EXC_RETURN bit 2) to nmi_c so the NMI record holds PC and LR as well (CCL-2 WDG-05b). */
__attribute__((naked)) void NMI_Handler(void)
{
    __asm volatile("tst lr, #4\n\t"
                   "ite eq\n\t"
                   "mrseq r0, msp\n\t"
                   "mrsne r0, psp\n\t"
                   "b nmi_c\n\t");
}

void hardfault_c(const uint32_t *sp);
void hardfault_c(const uint32_t *sp)
{
    fault_record_and_reset(2U, sp);
}

/* Passes the stack pointer (MSP / PSP) to hardfault_c (EXC_RETURN bit 2). */
__attribute__((naked)) void HardFault_Handler(void)
{
    __asm volatile("tst lr, #4\n\t"
                   "ite eq\n\t"
                   "mrseq r0, msp\n\t"
                   "mrsne r0, psp\n\t"
                   "b hardfault_c\n\t");
}

/* Stack overflow guard (CCL-2 YAP-06): the stack grows down from its top (first vector table entry, __initial_sp) to its base,
 * the armlink input section symbol STACK$$Base of the startup STACK area (CCL-2 YAP-03: it follows Stack_Size of
 * startup_stm32h743xx.s, no second copy of the size). The guard is the lowest 8 words of the stack region itself (CCL-2 YAP-03,
 * G7): it relies on no neighbouring region (the unused HEAP below was used before, and its size was not checked at build time);
 * the usable stack is 32 B smaller (peak use 552 of 1024 B). The words are filled with a pattern at startup and checked by the
 * main loop: if corrupted, the stack has reached its base; record (kind 3) + reset. No MPU protection (the SPL MPU module is
 * not used in this example). */
extern uint32_t stack_section_base __asm("STACK$$Base");
#define STACK_GUARD_PATTERN 0xA5C3A5C3UL
#define STACK_GUARD_WORDS   8U

static volatile uint32_t *stack_guard_base(void)
{
    return (volatile uint32_t *)&stack_section_base;
}

static void stack_guard_init(void)
{
    volatile uint32_t *g = stack_guard_base();
    uint32_t i;

    for (i = 0U; i < STACK_GUARD_WORDS; i++)
    {
        g[i] = STACK_GUARD_PATTERN;
    }
#if EXAMPLE_VCP_LOG
    /* For the peak stack usage the rest of the stack region is also filled with the pattern (up to 64 B below the current MSP). */
    {
        const uint32_t sp_now = __get_MSP();
        volatile uint32_t *w = g + STACK_GUARD_WORDS;

        while (((uint32_t)w + 64UL) < sp_now)
        {
            *w = STACK_GUARD_PATTERN;
            w++;
        }
    }
#endif
}

#if EXAMPLE_VCP_LOG
/* Peak stack used (bytes): from the top toward the base until the first corrupted pattern. */
static uint32_t stack_used_bytes(void)
{
    const uint32_t top = *(const volatile uint32_t *)SCB->VTOR;
    volatile uint32_t *w = stack_guard_base() + STACK_GUARD_WORDS;
    const volatile uint32_t *end = (const volatile uint32_t *)top;

    while ((w < end) && (*w == STACK_GUARD_PATTERN))
    {
        w++;
    }
    return top - (uint32_t)w;
}
#endif

static void stack_guard_check(void)
{
    volatile uint32_t *g = stack_guard_base();
    uint32_t i;

    for (i = 0U; i < STACK_GUARD_WORDS; i++)
    {
        if (g[i] != STACK_GUARD_PATTERN)
        {
            fault_record_and_reset(3U, 0);
        }
    }
}

static uint8_t s_led_ready; /* led_init completed */

/* LED on the error path (CCL-2 CLK-07): for a failure before led_init (stage 1, 2, 20, 21) the GPIOB clock and pin mode are set
 * here. check() is not used (the error path must not call itself); results are deliberately discarded: even if the LED stays off,
 * the VCP record and the reset go on. */
static void fault_led_on(void)
{
    GPIO_InitTypeDef g;

    if (s_led_ready == 0U)
    {
        (void)RCC_EnablePeriphClock(RCC_PERIPH_SYSCFG);
        (void)RCC_EnablePeriphClock(RCC_PERIPH_GPIOB);
        if (GPIO_StructInit(&g) == SPL_OK)
        {
            g.pins = 1U << LED_PIN;
            g.mode = GPIO_MODE_OUTPUT;
            g.otype = GPIO_OTYPE_PP;
            g.speed = GPIO_SPEED_LOW;
            g.pull = GPIO_PULL_NONE;
            g.initial_level = 1U;
            (void)GPIO_Init(LED_PORT, &g);
        }
    }
    (void)GPIO_Write(LED_PORT, (uint32_t)(1U << LED_PIN), 1U);
}

static void fault(uint32_t stage)
{
    uint32_t i;

    fault_stage = stage;
    if (s_bkp_ready != 0U)
    {
        BKP_FSTAGE = stage; /* survives the reset: readable even when the VCP below is stopped (clock switch, stages 8 / 9) */
        BKP_SMAGIC = STAGE_MAGIC;
    }
    fault_led_on();
#if EXAMPLE_VCP_LOG
    vcp_str("FAULT stage");
    vcp_kv("stage", stage);
    vcp_str("\r\n");
    vcp_drain();
#endif
    if (s_bkp_ready != 0U)
    {
        if (BKP_RMAGIC != RETRY_MAGIC)
        {
            BKP_RCOUNT = 0U; /* counter first, magic last: a reset in between leaves the pair invalid, not stale (CCL-2 RST-03) */
            BKP_RMAGIC = RETRY_MAGIC;
        }
        if (BKP_RCOUNT < 0xFFFFFFFFU) /* saturating (CCL-2 CC-07) */
        {
            BKP_RCOUNT = BKP_RCOUNT + 1U;
        }
    }
    if ((s_bkp_ready != 0U) && (BKP_RCOUNT <= FAULT_MAX_RETRIES))
    {
        /* about 1 s, counted in core clocks (DWT cycle counter): a counted NOP loop changed its clocks per turn with the clock
         * and the flash / cache state (3.2 at 64 MHz, 1.5 at 400 MHz). SystemCoreClock is set after clock_up(): a fault inside
         * clock_up() after the switch waits about 1 / 6 s (only the retry pace changes). The turn bound ends the wait even if
         * the cycle counter does not run (each turn takes at least one clock). */
        uint32_t t0;

        CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
        DWT->LAR = 0xC5ACCE55UL; /* Cortex-M7 DWT software lock */
        DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;
        t0 = DWT->CYCCNT;
        for (i = 0U; (i < SystemCoreClock) && ((DWT->CYCCNT - t0) < SystemCoreClock); i++)
        {
            __NOP();
        }
        NVIC_SystemReset();
    }
    for (;;) /* retries exhausted: LED on, stop */
    {
        __NOP();
    }
}

static void check(SPL_Status st, uint32_t stage)
{
    if (st != SPL_OK)
    {
        fault(stage);
    }
}

/* The supply configuration (LDO) is written once: the USB supply API requires SCUEN = 0 (PWR_SetUsbSupply). */
#if EXAMPLE_FAST_CLOCK
/* HSI 64 MHz -> PLL1P 400 MHz (fault stages 3..9). Order: flash latency for the new AXI clock and VOS1 first, then the PLL, the
 * dividers (AHB / APB at most 200 / 100 MHz) and the SYSCLK switch; every readiness wait is bounded. */
static void clock_up(void)
{
    RCC_Pll1Config pll;
    PWR_VosStatus vs;
    uint32_t lat = 0U;
    uint32_t wr = 0U;
    uint32_t rdy = 0U;
    RCC_SysclkSrc src = RCC_SYSCLK_HSI;
    uint32_t i;
    SPL_Status st;

    check(FLASH_CalcLatency(FAST_AHB_HZ, PWR_VOS1, &lat, &wr), 3U);
    check(FLASH_SetLatency(lat, wr, 0U), 3U);
    check(PWR_StartVoltageScaling(PWR_VOS1, 0U), 4U);
    for (i = 0U; i < CLOCK_POLLS; i++)
    {
        if ((PWR_GetVoltageScaling(&vs) == SPL_OK) && (vs.vos_ready != 0U) && (vs.act_vos == PWR_VOS1))
        {
            break;
        }
    }
    if (i == CLOCK_POLLS)
    {
        fault(5U);
    }
    pll.src = RCC_PLLSRC_HSI;
    pll.m = 4U;
    pll.n = 50U;
    pll.p = 2U;
    check(RCC_ConfigPll1(&pll, 0U), 6U);
    check(RCC_EnablePll1(0U), 6U);
    for (i = 0U; (i < CLOCK_POLLS) && (rdy == 0U); i++)
    {
        (void)RCC_GetPll1Ready(&rdy); /* PARAM only (pointer is valid): result not needed */
    }
    if (rdy == 0U)
    {
        fault(7U);
    }
#if EXAMPLE_VCP_LOG
    /* SPL RCCK-5: the divider / SYSCLK writes are refused (STATE) while a USART whose kernel clock they change runs: the VCP
     * USART3 is stopped for the switch and restarted with the new BRR below. */
    vcp_drain();
    USART3->CR1 &= ~USART_CR1_UE;
#endif
    /* the divider and SYSCLK writes answer SPL_BUSY while a previous clock change settles: bounded retry */
    st = SPL_BUSY;
    for (i = 0U; (i < CLOCK_POLLS) && (st == SPL_BUSY); i++)
    {
        st = RCC_SetD1Prescalers(1U, 2U, 2U, 0U);
    }
    check(st, 8U);
    st = SPL_BUSY;
    for (i = 0U; (i < CLOCK_POLLS) && (st == SPL_BUSY); i++)
    {
        st = RCC_SetD2Prescalers(2U, 2U, 0U);
    }
    check(st, 8U);
    st = SPL_BUSY;
    for (i = 0U; (i < CLOCK_POLLS) && (st == SPL_BUSY); i++)
    {
        st = RCC_SetD3Prescaler(2U, 0U);
    }
    check(st, 8U);
    st = SPL_BUSY;
    for (i = 0U; (i < CLOCK_POLLS) && (st == SPL_BUSY); i++)
    {
        st = RCC_SetSysclkSource(RCC_SYSCLK_PLL1P, 0U);
    }
    check(st, 9U);
    for (i = 0U; i < CLOCK_POLLS; i++)
    {
        if ((RCC_GetSysclkSource(&src) == SPL_OK) && (src == RCC_SYSCLK_PLL1P))
        {
            break;
        }
    }
    if (i == CLOCK_POLLS)
    {
        fault(9U);
    }
#if EXAMPLE_VCP_LOG
    USART3->BRR = FAST_APB1_HZ / 115200UL; /* USART3 kernel clock = PCLK1 (reset selection) */
    USART3->CR1 |= USART_CR1_UE;
#endif
}
#endif

/* PWR_ConfigSupply readiness poll (ACTVOSRDY, CCL-2 WDG-11): one PWR_CSR1 read per turn, measured 11 clocks per turn at the
 * 64 MHz reset clock (DWT, 2026-11-26; 16 at 400 MHz): 200000 turns are about 34 ms. It runs before the IWDG starts. */
#define SUPPLY_POLLS 200000U

static void board_init(void)
{
    check(PWR_ConfigSupply(PWR_SUPPLY_LDO, SUPPLY_POLLS), 1U);
#if EXAMPLE_FAST_CLOCK
    clock_up();
    SystemCoreClock = FAST_SYSCLK_HZ;
#else
    SystemCoreClock = SYSCLK_HZ;
#endif
    if (SysTick_Config(SystemCoreClock / 1000U) != 0U)
    {
        fault(2U);
    }
}

static void led_init(void)
{
    GPIO_InitTypeDef g;

    check(RCC_EnablePeriphClock(RCC_PERIPH_SYSCFG), 20U); /* the GPIO_Init pin check requires the SYSCFG clock */
    check(RCC_EnablePeriphClock(RCC_PERIPH_GPIOB), 20U);
    check(GPIO_StructInit(&g), 21U);
    g.pins = 1U << LED_PIN;
    g.mode = GPIO_MODE_OUTPUT;
    g.otype = GPIO_OTYPE_PP;
    g.speed = GPIO_SPEED_LOW;
    g.pull = GPIO_PULL_NONE;
    g.initial_level = 0U;
    check(GPIO_Init(LED_PORT, &g), 21U);
    s_led_ready = 1U;
}

/* USER button B1 (PC13): input; the board has an external pull-down, so no internal pull. */
static void button_init(void)
{
    GPIO_InitTypeDef g;

    check(RCC_EnablePeriphClock(RCC_PERIPH_GPIOC), 22U);
    check(GPIO_StructInit(&g), 22U);
    g.pins = 1U << BTN_PIN;
    g.mode = GPIO_MODE_INPUT;
    g.pull = GPIO_PULL_NONE;
    check(GPIO_Init(BTN_PORT, &g), 22U);
}

/* ---- TinyUSB device callbacks ---- */
void tud_mount_cb(void)
{
    g_usb_stats.mount_count++;
    s_blink_ms = 500U;
    msc_disk_reload(); /* a new enumeration loads an ejected medium again */
}

static void cdc_shell_reset(void); /* CDC shell section below */

void tud_umount_cb(void)
{
    g_usb_stats.umount_count++;
    s_blink_ms = 125U;
    cdc_shell_reset(); /* a new enumeration starts a new terminal session (banner, empty line) */
}

void tud_suspend_cb(bool remote_wakeup_en)
{
    (void)remote_wakeup_en; /* remote wakeup is not offered (configuration descriptor) */
    g_usb_stats.suspend_count++;
    s_blink_ms = 0U;
}

void tud_resume_cb(void)
{
    s_blink_ms = tud_mounted() ? 500U : 125U;
}

/* ---- Status text (CDC 'stat' and MSC STATUS.TXT) ---- */
static uint32_t put_str(char *out, uint32_t pos, uint32_t size, const char *s)
{
    while ((*s != '\0') && ((pos + 1U) < size))
    {
        out[pos] = *s;
        pos++;
        s++;
    }
    out[pos] = '\0';
    return pos;
}

static uint32_t put_dec(char *out, uint32_t pos, uint32_t size, uint32_t v)
{
    char d[11];
    uint32_t n = 0U;

    do
    {
        d[n] = (char)('0' + (v % 10U));
        n++;
        v /= 10U;
    } while (v != 0U);
    while ((n != 0U) && ((pos + 1U) < size))
    {
        n--;
        out[pos] = d[n];
        pos++;
    }
    out[pos] = '\0';
    return pos;
}

static uint32_t put_kv(char *out, uint32_t pos, uint32_t size, const char *k, uint32_t v)
{
    pos = put_str(out, pos, size, k);
    pos = put_str(out, pos, size, " = ");
    pos = put_dec(out, pos, size, v);
    return put_str(out, pos, size, "\r\n");
}

uint32_t app_status_text(char *out, uint32_t size)
{
    const msc_disk_stats_t *ms = msc_disk_stats();
    uint32_t p = 0U;

    if (size == 0U)
    {
        return 0U;
    }
    out[0] = '\0';
    p = put_str(out, p, size, "eSPL H753 TinyUSB composite\r\n");
    p = put_kv(out, p, size, "uptime_s", s_ms / 1000U);
    p = put_kv(out, p, size, "mount", g_usb_stats.mount_count);
    p = put_kv(out, p, size, "suspend", g_usb_stats.suspend_count);
    p = put_kv(out, p, size, "cdc_rx_bytes", g_usb_stats.cdc_rx_bytes);
    p = put_kv(out, p, size, "cdc_lines", g_usb_stats.cdc_lines);
    p = put_kv(out, p, size, "msc_read_bytes", ms->read_bytes);
    p = put_kv(out, p, size, "msc_write_bytes", ms->write_bytes);
    p = put_kv(out, p, size, "hid_reports", g_usb_stats.hid_reports);
    p = put_kv(out, p, size, "button", g_usb_stats.button_presses);
    p = put_kv(out, p, size, "kbd_leds", s_kbd_leds);
    p = put_kv(out, p, size, "crs_trim", (CRS->CR & CRS_CR_TRIM) >> CRS_CR_TRIM_Pos);
    p = put_kv(out, p, size, "dwc2_timeouts", usb_port_dwc2_timeout_count());
    p = put_kv(out, p, size, "events_dropped", usb_port_event_drop_count());
    return p;
}

/* ---- IN completion deadline (CCL-2 KSM-31 / UYG-01, G17) ----
 * The keyboard and the CDC shell wait for an IN transfer to complete (HID endpoint busy, CDC TX FIFO full). The host normally
 * polls the HID endpoint every 10 ms and reads the CDC data within milliseconds; if nothing moves for IN_DEADLINE_MS the wait
 * ends: the keyboard drops the rest of its text, the shell clears its pending output (counted), so neither waits without bound.
 * If a lost-event counter moved meanwhile (event queue overflow, expired dwc2 wait, skipped event: the completion itself may be
 * lost) a software reconnect (tud_disconnect, 300 ms, tud_connect) restarts the device state, as in H753_TinyUsbVendor. */
#define IN_DEADLINE_MS   1000U
#define RECONNECT_OFF_MS 300U

typedef struct
{
    uint32_t ok_t;     /* last time the watched IN side was idle or made progress */
    uint32_t loss_ref; /* lost-event counters at ok_t */
} in_watch_t;

static uint32_t s_rc_state; /* 0 idle, 1 disconnected, waits to reconnect */
static uint32_t s_rc_t;

static uint32_t usb_loss_count(void)
{
    /* tud_class_error_count (TinyUSB 0020) is not a lost event: a class step refused by the host's own error (e.g. an invalid
     * CBW) would trigger a needless reconnect (CCL-2 G19 side note); it is shown on the VCP ('clserr') only */
    return usb_port_event_drop_count() + usb_port_dwc2_timeout_count() + tud_event_skip_count();
}

/* progress: the IN side is idle or moved this round. Returns true once when IN_DEADLINE_MS passed without progress; starts the
 * software reconnect if a lost-event counter moved in that time. */
static bool in_watch_expired(in_watch_t *w, bool progress)
{
    if (progress)
    {
        w->ok_t = s_ms;
        w->loss_ref = usb_loss_count();
        return false;
    }
    if ((s_ms - w->ok_t) < IN_DEADLINE_MS)
    {
        return false;
    }
    if ((usb_loss_count() != w->loss_ref) && (s_rc_state == 0U))
    {
        g_usb_stats.in_recover++;
        (void)tud_disconnect(); /* CC-03: dwc2 has D+ control */
        s_rc_t = s_ms;
        s_rc_state = 1U;
    }
    w->ok_t = s_ms; /* one expiry per deadline */
    w->loss_ref = usb_loss_count();
    return true;
}

static void reconnect_task(void)
{
    if ((s_rc_state == 1U) && ((s_ms - s_rc_t) >= RECONNECT_OFF_MS))
    {
        (void)tud_connect(); /* CC-03: dwc2 has D+ control */
        g_usb_stats.reconnect_count++;
        s_rc_state = 0U;
    }
}

/* ---- HID keyboard: types a text, one key press + release report per character ---- */
#define KBD_TEXT_MAX 64U
static char s_kbd_text[KBD_TEXT_MAX];
static uint32_t s_kbd_len;
static uint32_t s_kbd_pos;
static uint8_t s_kbd_release; /* 1: the release report of the last key is still to be sent */

/* ASCII -> HID usage (US layout; on another Windows layout the host maps the same keys to its own characters). Returns 0 for a
 * character without a key here (skipped). */
static uint8_t kbd_usage(char c, uint8_t *mod)
{
    *mod = 0U;
    if ((c >= 'a') && (c <= 'z'))
    {
        return (uint8_t)(HID_KEY_A + (uint8_t)(c - 'a'));
    }
    if ((c >= 'A') && (c <= 'Z'))
    {
        *mod = KEYBOARD_MODIFIER_LEFTSHIFT;
        return (uint8_t)(HID_KEY_A + (uint8_t)(c - 'A'));
    }
    if ((c >= '1') && (c <= '9'))
    {
        return (uint8_t)(HID_KEY_1 + (uint8_t)(c - '1'));
    }
    switch (c)
    {
    case '0':
        return HID_KEY_0;
    case ' ':
        return HID_KEY_SPACE;
    case '\n':
        return HID_KEY_ENTER;
    case '-':
        return HID_KEY_MINUS;
    case '.':
        return HID_KEY_PERIOD;
    case ',':
        return HID_KEY_COMMA;
    default:
        return 0U;
    }
}

/* Starts typing; refused (false) while a previous text is still being typed. */
static bool kbd_start(const char *text, uint32_t len)
{
    if (s_kbd_pos < s_kbd_len)
    {
        return false;
    }
    if (len > KBD_TEXT_MAX)
    {
        len = KBD_TEXT_MAX;
    }
    (void)memcpy(s_kbd_text, text, len);
    s_kbd_len = len;
    s_kbd_pos = 0U;
    return true;
}

static void kbd_task(void)
{
    uint8_t keys[6] = {0U, 0U, 0U, 0U, 0U, 0U};
    uint8_t mod = 0U;

    static in_watch_t w;

    if (!tud_mounted() || tud_suspended())
    {
        s_kbd_pos = s_kbd_len; /* no host: the rest of the text is dropped (no remote wakeup) */
        if (!tud_mounted())
        {
            s_kbd_release = 0U; /* a new enumeration starts with all keys up on the host side */
        }
        /* suspended: a pending release stays pending, it goes out after the resume (the press may already be on the host) */
        (void)in_watch_expired(&w, true); /* no deadline runs while there is no host (CCL-2 CC-15b, G18) */
        return;
    }
    {
        const bool pending = (s_kbd_release != 0U) || (s_kbd_pos < s_kbd_len);
        const bool ready = tud_hid_ready();

        if (in_watch_expired(&w, ready || !pending))
        {
            /* the host stopped taking reports: the rest of the text is dropped. A queued press keeps its release pending so it
             * is sent once the endpoint frees; otherwise the host would see the key held down and repeat it (CCL review) */
            s_kbd_pos = s_kbd_len;
            g_usb_stats.kbd_timeouts++;
            return;
        }
        if (!ready)
        {
            return; /* previous report still in the endpoint */
        }
    }
    if (s_kbd_release != 0U)
    {
        if (tud_hid_keyboard_report(0U, 0U, NULL)) /* all keys up: the next press of the same key is seen as a new press */
        {
            s_kbd_release = 0U;
            g_usb_stats.hid_reports++;
        }
        return;
    }
    while (s_kbd_pos < s_kbd_len)
    {
        keys[0] = kbd_usage(s_kbd_text[s_kbd_pos], &mod);
        if (keys[0] == 0U)
        {
            s_kbd_pos++; /* no key for this character: skipped */
            continue;
        }
        /* the character is consumed only once its report is queued; a refused report is retried next round (and ends with
         * the IN deadline if the endpoint never frees) */
        if (tud_hid_keyboard_report(0U, mod, keys))
        {
            s_kbd_pos++;
            s_kbd_release = 1U;
            g_usb_stats.hid_reports++;
        }
        return;
    }
}

/* GET_REPORT over EP0: not used by Windows for a boot keyboard; answered with zero length (STALL). */
uint16_t tud_hid_get_report_cb(uint8_t instance, uint8_t report_id, hid_report_type_t report_type, uint8_t *buffer, uint16_t reqlen)
{
    (void)instance;
    (void)report_id;
    (void)report_type;
    (void)buffer;
    (void)reqlen;
    return 0U;
}

/* SET_REPORT: the host's keyboard LED state (bit 0 Num Lock, 1 Caps Lock, 2 Scroll Lock); kept for 'stat' only. */
void tud_hid_set_report_cb(uint8_t instance, uint8_t report_id, hid_report_type_t report_type, uint8_t const *buffer, uint16_t bufsize)
{
    (void)instance;
    /* the descriptor has no report IDs: an output report with an ID is not this keyboard's (CCL-2 PRT-17, G18) */
    if ((report_id == 0U) && (report_type == HID_REPORT_TYPE_OUTPUT) && (buffer != NULL) && (bufsize >= 1U))
    {
        s_kbd_leds = buffer[0];
    }
}

/* B1 debounce: the level must stay the same for BTN_DEBOUNCE_MS (sampled once per millisecond); a press (low -> high) types
 * the demo line. */
static void button_task(void)
{
    static uint32_t last_ms;
    static uint32_t stable_ms;
    static uint8_t raw;
    static uint8_t level;
    uint16_t v = 0U;

    if (s_ms == last_ms)
    {
        return;
    }
    last_ms = s_ms;
    (void)GPIO_Read(BTN_PORT, 1U << BTN_PIN, &v); /* PARAM only (pointer and pin are valid): result not needed */
    if (((v != 0U) ? 1U : 0U) != raw)
    {
        raw = (v != 0U) ? 1U : 0U;
        stable_ms = 0U;
        return;
    }
    if (stable_ms < BTN_DEBOUNCE_MS)
    {
        stable_ms++;
        if ((stable_ms == BTN_DEBOUNCE_MS) && (raw != level))
        {
            level = raw;
            if (level != 0U)
            {
                static const char demo[] = "eSPL H753 TinyUSB\n";

                g_usb_stats.button_presses++;
                (void)kbd_start(demo, (uint32_t)sizeof(demo) - 1U); /* ignored while a text is being typed */
            }
        }
    }
}

/* ---- CDC shell ---- */
#define CDC_LINE_MAX 64U
static char s_line[CDC_LINE_MAX];
static uint32_t s_line_len;
static uint8_t s_cdc_dtr; /* terminal open (DTR): banner sent once per opening */

/* Non-blocking output: what does not fit into the TX FIFO is dropped and counted (a host that does not read must not stop the
 * main loop). */
static void cdc_puts(const char *s)
{
    const uint32_t n = (uint32_t)strlen(s);
    const uint32_t w = tud_cdc_write(s, n);

    if (w != n)
    {
        g_usb_stats.cdc_tx_dropped += n - w;
    }
}

static void cdc_shell_reset(void)
{
    s_cdc_dtr = 0U;
    s_line_len = 0U;
}

void tud_cdc_line_state_cb(uint8_t itf, bool dtr, bool rts)
{
    (void)itf;
    (void)rts;
    if (!dtr)
    {
        s_line_len = 0U; /* terminal closed: a half-typed line does not leak into the next session */
    }
    if (dtr && (s_cdc_dtr == 0U))
    {
        cdc_puts("\r\neSPL H753 TinyUSB composite - type 'help'\r\n> ");
        (void)tud_cdc_write_flush(); /* not flushed now: sent with the next main loop round (CC-03) */
    }
    s_cdc_dtr = dtr ? 1U : 0U;
}

/* Longest answers: 'stat' (STAT_TEXT_MAX - 1 characters) and 'help', each followed by "> " (cdc_task); checked against the room
 * cdc_task requires before it reads input (CCL-2 YAP-03). */
#define STAT_TEXT_MAX 384U
#define CDC_REPLY_MAX 448U
static const char help_text[] = "help            this list\r\n"
                                "stat            uptime and USB counters\r\n"
                                "led on|off|auto LD1 override\r\n"
                                "keys <text>     type <text> on the USB keyboard (US layout)\r\n";
TU_VERIFY_STATIC(CDC_REPLY_MAX <= CFG_TUD_CDC_TX_BUFSIZE, "CDC TX FIFO smaller than the longest answer");
/* answer = "\r\n" before the command + text + "> " after it (CCL-2 YAP-03, G18: the leading CR LF was not counted) */
TU_VERIFY_STATIC(2U + (STAT_TEXT_MAX - 1U) + 2U <= CDC_REPLY_MAX, "'stat' answer longer than CDC_REPLY_MAX");
TU_VERIFY_STATIC(2U + (sizeof(help_text) - 1U) + 2U <= CDC_REPLY_MAX, "'help' answer longer than CDC_REPLY_MAX");

static void cdc_command(char *line)
{
    static char text[STAT_TEXT_MAX];

    if (strcmp(line, "help") == 0)
    {
        cdc_puts(help_text);
    }
    else if (strcmp(line, "stat") == 0)
    {
        (void)app_status_text(text, (uint32_t)sizeof(text));
        cdc_puts(text);
    }
    else if (strcmp(line, "led on") == 0)
    {
        s_led_mode = 1U;
    }
    else if (strcmp(line, "led off") == 0)
    {
        s_led_mode = 2U;
    }
    else if (strcmp(line, "led auto") == 0)
    {
        s_led_mode = 0U;
    }
    else if (strncmp(line, "keys ", 5U) == 0)
    {
        if (!kbd_start(&line[5], (uint32_t)strlen(&line[5])))
        {
            cdc_puts("busy\r\n");
        }
    }
    else if (line[0] != '\0')
    {
        cdc_puts("unknown command, type 'help'\r\n");
    }
    else
    {
        /* empty line: prompt only */
    }
}

/* Echo and line editing: printable characters are echoed and collected, Backspace / DEL erases, CR or LF ends the line.
 * Characters past CDC_LINE_MAX - 1 are dropped (the line is still processed). Flow control: a character is read only while
 * the TX FIFO has room for the longest answer ('stat' + prompt, CDC_REPLY_MAX); otherwise the input waits in the RX FIFO and,
 * once that is full, the OUT endpoint NAKs the host. A host that sends commands faster than it reads the answers is slowed
 * down instead of losing answers. */
static void cdc_task(void)
{
    static in_watch_t w;
    static uint32_t room_last;
    const uint32_t room = tud_cdc_write_available();
    uint8_t ch;

    /* IN deadline: the TX FIFO is waiting (not empty) and did not drain since the previous round. On expiry the pending
     * answers are cleared and the shell runs without flow control ('stuck': input is read at once, answers that do not fit are
     * dropped and counted) until the host takes data again; so a host that only writes is served at its own pace instead of
     * one command per deadline. */
    static uint8_t s_stuck;

    if (room > room_last)
    {
        s_stuck = 0U; /* the host read: flow control again */
    }
    /* The TX FIFO is NOT cleared on expiry (CCL-2 KSM-05 / KSM-29, G18): with the dwc2 slave driver the OTG interrupt feeds the
     * armed IN transfer straight from this FIFO (DEDICATED_HWFIFO), and tu_fifo_clear from the main loop raced with it (no
     * FIFO lock in OS_NONE). Pending answers stay; while 'stuck', new answers that do not fit are dropped by cdc_puts. */
    if (in_watch_expired(&w, (room > room_last) || (room >= (uint32_t)CFG_TUD_CDC_TX_BUFSIZE) || !tud_cdc_connected()))
    {
        g_usb_stats.cdc_tx_timeouts++;
        s_stuck = 1U;
    }

    /* no terminal (DTR 0): nobody reads the answers, so flow control would only stop the input; answers that do not fit are
     * dropped and counted by cdc_puts (the FIFO is not overwritable, tusb_config.h, CCL-2 KSM-29) */
    while (((s_stuck != 0U) || !tud_cdc_connected() || (tud_cdc_write_available() >= CDC_REPLY_MAX)) &&
           (tud_cdc_read(&ch, 1U) == 1U))
    {
        const char c = (char)ch;

        g_usb_stats.cdc_rx_bytes++;

        if ((c == '\r') || (c == '\n'))
        {
            if ((c == '\n') && (s_line_len == 0U))
            {
                continue; /* LF of a CR LF pair */
            }
            s_line[s_line_len] = '\0';
            cdc_puts("\r\n");
            cdc_command(s_line);
            g_usb_stats.cdc_lines++;
            s_line_len = 0U;
            cdc_puts("> ");
        }
        else if ((c == '\b') || (c == (char)0x7F))
        {
            if (s_line_len != 0U)
            {
                s_line_len--;
                cdc_puts("\b \b");
            }
        }
        else if ((c >= ' ') && (c <= '~') && (s_line_len < (CDC_LINE_MAX - 1U)))
        {
            char e[2];

            s_line[s_line_len] = c;
            s_line_len++;
            e[0] = c;
            e[1] = '\0';
            cdc_puts(e);
        }
        else
        {
            /* control character or full line: dropped */
        }
    }
    (void)tud_cdc_write_flush(); /* not flushed now: retried next round (CC-03) */
    room_last = tud_cdc_write_available(); /* after this round's writes: more room next round = the host took data */
}

static void led_task(void)
{
    static uint32_t last;
    static uint8_t on;

    if (s_led_mode != 0U)
    {
        (void)GPIO_Write(LED_PORT, (uint32_t)(1U << LED_PIN), (s_led_mode == 1U) ? 1U : 0U); /* CC-03: indicator only */
        last = s_ms;
        return;
    }
    if (s_blink_ms == 0U)
    {
        (void)GPIO_Write(LED_PORT, (uint32_t)(1U << LED_PIN), 0U); /* LED: diagnostic indicator, result deliberately discarded (CC-03) */
        last = s_ms; /* the period restarts at resume; a stale stamp would wrap after 49.7 days of suspend (CCL-2 CC-15b) */
        return;
    }
    if ((s_ms - last) >= s_blink_ms)
    {
        last = s_ms;
        on ^= 1U;
        (void)GPIO_Write(LED_PORT, (uint32_t)(1U << LED_PIN), on); /* LED: diagnostic indicator, result deliberately discarded (CC-03) */
    }
}


int main(void)
{
    const tusb_rhport_init_t dev_init = {.role = TUSB_ROLE_DEVICE, .speed = TUSB_SPEED_FULL};
    uint32_t err;
    uint32_t rflags = 0U;

#if EXAMPLE_VCP_LOG
    vcp_init();
#endif
    stack_guard_init();
    VCP_STAGE("H753_TinyUsbComposite: start");
    bkp_init();
    if (RCC_GetResetFlags(&rflags) != SPL_OK)
    {
        rflags = 0U; /* flags could not be read: the IWDG branch does not run, the report prints 0 */
    }
    /* IWDG reset (CCL-2 WDG-06): counted in the backup domain and printed (see H753_TinyUsbVendor). */
    if (((rflags & RCC_RSR_IWDG1RSTF) != 0U) && (s_bkp_ready != 0U))
    {
        if (BKP_WMAGIC != IWDG_MAGIC)
        {
            BKP_WCOUNT = 0U; /* counter first, magic last (CCL-2 RST-03) */
            BKP_WMAGIC = IWDG_MAGIC;
        }
        if (BKP_WCOUNT < 0xFFFFFFFFU) /* saturating (CCL-2 CC-07) */
        {
            BKP_WCOUNT = BKP_WCOUNT + 1U;
        }
    }
#if EXAMPLE_VCP_LOG
    vcp_str("reset");
    vcp_kv("rcc_flags", rflags);
    vcp_kv("iwdg_n", ((s_bkp_ready != 0U) && (BKP_WMAGIC == IWDG_MAGIC)) ? BKP_WCOUNT : 0U);
    vcp_kv("bkp", s_bkp_ready);
    if (s_bkp_ready != 0U)
    {
        vcp_kv("retry", (BKP_RMAGIC == RETRY_MAGIC) ? BKP_RCOUNT : 0U);
        if (BKP_SMAGIC == STAGE_MAGIC)
        {
            vcp_kv("prev_stage", BKP_FSTAGE);
        }
        if (BKP_FMAGIC == FAULT_MAGIC)
        {
            vcp_str(" previous exception");
            vcp_kv("kind", BKP_KIND);
            vcp_kv("pc", BKP_PC);
            vcp_kv("lr", BKP_LR);
            vcp_kv("cfsr", BKP_CFSR);
            vcp_kv("hfsr", BKP_HFSR);
        }
    }
    vcp_str("\r\n");
#endif
    if (s_bkp_ready != 0U)
    {
        BKP_FMAGIC = 0U;
        BKP_SMAGIC = 0U; /* reported once */
    }
    if (RCC_ClearResetFlags() != SPL_OK)
    {
        VCP_STAGE("reset flags not cleared"); /* diagnostics only (CC-03) */
    }
    board_init();
    VCP_STAGE("board_init ok");
    led_init();
    button_init();
    VCP_STAGE("led / button init ok");
    msc_disk_init();
    err = usb_port_init();
    if (err != USB_PORT_OK)
    {
        fault(err);
    }
    VCP_STAGE("usb_port_init ok");
    if (!tusb_init(0, &dev_init))
    {
#if EXAMPLE_VCP_LOG
        vcp_str("tusb_init failed");
        vcp_kv("dwc2_to", usb_port_dwc2_timeout_count());
        vcp_kv("site", usb_port_dwc2_last_timeout_site());
        vcp_str("\r\n");
        vcp_drain();
#endif
        fault(50U);
    }
    VCP_STAGE("tusb_init ok");

#if EXAMPLE_IWDG
    (void)DBGMCU_SetFreeze(DBGMCU_FREEZE_IWDG1, 1U); /* result not needed: debugger convenience only */
    if (IWDG_Start(IWDG_PRESCALER_CODE, IWDG_RELOAD_COUNT, IWDG_START_CONFIRM) != SPL_OK)
    {
        /* the D+ pull-up is already on: release it first so the host sees a disconnect, not a mute device (CCL-2 PRT-11; CC-03) */
        (void)tud_disconnect();
        fault(51U);
    }
#endif
    /* init succeeded: the retry counter is cleared after the last init step (IWDG start included, CCL G18 review) */
    if (s_bkp_ready != 0U)
    {
        BKP_RCOUNT = 0U;
    }
    for (;;)
    {
        tud_task();
        cdc_task();
        button_task();
        kbd_task();
        reconnect_task();
        usb_port_poll();
        led_task();
        stack_guard_check();
#if EXAMPLE_IWDG
        (void)IWDG_Refresh(); /* proof of progress: all loop tasks ran in this round */
#endif
#if EXAMPLE_VCP_LOG
        vcp_status();
#endif
    }
}
