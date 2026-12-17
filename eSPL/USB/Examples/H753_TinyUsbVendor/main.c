/* H753_TinyUsbVendor - STM32H7 SPL + TinyUSB 0.21.0 (dwc2) example (NUCLEO-H753ZI, USB OTG FS connector CN13).
 *
 * Purpose: H7 counterpart of G431_TinyUsbVendor (EP0 + bulk OUT 0x01 / IN 0x81 64 B, vendor class, WinUSB) and verification of the
 * H7 port on the board. The application is a loopback: every byte received on bulk OUT returns on bulk IN.
 *
 * Layers:
 *   board (this file)     clock (HSI 64 MHz, reset state), LED, main loop, application logic
 *   USB/port/stm32h7      USB supply, HSI48 + USBSEL + CRS, pins, OTG clock, interrupt, UID
 *   USB/common            vendor + WinUSB descriptors
 *   ThirdParty/tinyusb    USB stack (portable/synopsys/dwc2)
 *
 * Clock: PLL1 400 MHz from HSI 64 MHz with EXAMPLE_FAST_CLOCK = 1 (default; HSI 64 MHz without it: OTG needs AHB of at least
 * 30 MHz). USB 48 MHz = HSI48 + CRS (USB2 SOF).
 * Pins: PA11 DM, PA12 DP (AF10), PA9 VBUS (analog); CN13 USB OTG FS. PD10 (USB_PWR_EN) is not touched (HW-914).
 * BOARD WARNING (UM2407 7.6.6): CN13 CANNOT power the board; power the board from ST-LINK CN1 first, then plug in the CN13 cable.
 * LED LD1 (PB0): not connected 4 Hz, enumerated 1 Hz, suspend off, init failure = steady on + step in fault_stage.
 *
 * Error policy: if an init step fails, fault_stage shows which step failed (debugger / VCP): 1..9 board and clock, 20..21 LED,
 * 30..40 USB port (usb_port.h), 50 tusb_init. The stage is also kept in the RTC backup registers and printed after the reset
 * (CCL-2 WDG-05b: during the clock switch the VCP is stopped). The LED lights, the VCP is written, after 1 s the system resets and the step is
 * retried (at most FAULT_MAX_RETRIES times, counter in the RTC backup registers); if all fail it stops with the LED on (CCL-2 UYG-08).
 * The NMI and HardFault handlers write the record (PC, LR, CFSR / HFSR / BFAR / MMFAR) to the RTC backup registers, print it on the
 * VCP and reset; at startup the previous fault and the RCC reset flags are printed (CCL-2 WDG-05a / WDG-12 / WDG-05b / RST-01a).
 * Independent watchdog: EXAMPLE_IWDG (default 1, about 2 s, refreshed every main loop round; start failure = stage 51). */
#include <stdint.h>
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
#include "usb_vendor_winusb.h"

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

/* Test request (vendor, OUT, device, wLength 0): the device releases the D+ pull-up (tud_disconnect) and reconnects after 300 ms.
 * On the PC side it gives fast, automatic re-enumeration instead of unplugging the cable (Docs/v0.11_USB_TEST_PLAN.md C1).
 * The application's own request: does not clash with the MS OS 2.0 code (0x20). */
#define APP_REQ_RECONNECT 0x30U
/* Test request (vendor, OUT, device, wLength 0, wValue = TRIM 0..63): CRS automatic trimming is released, HSI48 TRIM is written
 * by hand; after 4 s automatic trimming comes back (if USB drops, the PC does not need to send a request). Measures the FS margin
 * of unlocked HSI48 (plan D2, HW-908). */
#define APP_REQ_TRIM 0x31U
#define TRIM_RESTORE_MS 4000U
/* Test request (vendor, OUT, device, wLength 0, wValue = mode): 0 loopback (default), 1 sink (bulk OUT read and discarded), 2 source
 * (bulk IN filled with a byte counter). One-direction throughput measurement (usbtest.ps1 sink / source). Test builds only. */
#define APP_REQ_MODE 0x32U
#define APP_MODE_LOOPBACK 0U
#define APP_MODE_SINK     1U
#define APP_MODE_SOURCE   2U

#define LED_PORT GPIOB
#define LED_PIN  0U /* LD1 green */

/* Status output to the ST-LINK virtual COM port (USART3 PD8, 115200 8N1): init steps and USB / CRS status once per second.
 * Diagnostics only; set to 0 and it is not compiled (less code and RAM). */
#define EXAMPLE_VCP_LOG 1

/* Error path experiments: 1 = HardFault by an undefined instruction after 8 s (fault handler + reset + report at startup); 2 = artificial
 * init failure at startup (retry counter, stop after FAULT_MAX_RETRIES); 3 = corrupts the stack guard word after 8 s (kind 3);
 * 4 = pends NMI by software after 8 s (kind 1); 5 = tries PWR_SetUsbSupply(OFF) after 8 s (SCUEN lock: STATE expected, field 'e3');
 * 6 = software reset after 5 s (startup time test, field 'ms'); 7 = main loop hangs after 8 s (IWDG resets if EXAMPLE_IWDG = 1);
 * 8 = USB kernel clock off before tusb_init (the bounded dwc2 core reset wait of TinyUSB patch 0001 expires: tusb_init false,
 * fault stage 50 with 'dwc2_to' / 'site', no hang); 9 = after 8 s the bulk IN completion interrupt is masked once and a lost event
 * is simulated (the loopback IN deadline must recover by a software reconnect, field 'lrec'). 0 = off. */
#define EXAMPLE_FAULT_TEST 0

/* Test vendor requests (0x30 software reconnect, 0x31 manual CRS TRIM; PC tool usbtest.ps1 recon / trim): 1 only in the test build.
 * 0 in the product build: requests that change the D+ connection and the USB clock trimming must not be open to the host
 * (CCL-2 YAP-02, CLK-11b). */
#define EXAMPLE_TEST_REQUESTS 0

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
    uint32_t rx_bytes;     /* read from bulk OUT */
    uint32_t tx_bytes;     /* written to bulk IN */
    uint32_t tx_short;     /* write() accepted less than requested (should not happen) */
    uint32_t mount_count;
    uint32_t umount_count;
    uint32_t suspend_count;
    uint32_t vendor_req_count; /* number of tud_vendor_control_xfer_cb SETUP stages */
    uint32_t vendor_req_last;  /* last request: bmRequestType | bRequest << 8 | wIndex << 16 */
    uint32_t vendor_req_ok;    /* usb_winusb_control_xfer returned true */
    uint32_t vendor_stage_data; /* number of DATA stages */
    uint32_t vendor_stage_ack;  /* number of ACK stages (host completed the status stage) */
    uint32_t vendor_wlength;    /* wLength of the last request */
    uint32_t reconnect_count;   /* software disconnect / reconnect done (APP_REQ_RECONNECT or the loopback IN deadline) */
    uint32_t loop_recover;      /* loopback IN deadline expired after a lost event: software reconnect started (CCL-2 UYG-01) */
} usb_stats_t;

volatile usb_stats_t g_usb_stats;
volatile uint32_t fault_stage; /* 0 = no error */

static volatile uint32_t s_ms;
static uint32_t s_blink_ms = 125U;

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

/* Once per second: OTG GINTSTS / DSTS / DCTL / GCCFG, CRS CR / ISR, counters. */
static uint32_t stack_used_bytes(void);
#if EXAMPLE_FAULT_TEST == 5
static uint32_t s_e3_ret = 0xFFU;
#endif

static void vcp_status(void)
{
    static uint32_t last;

    if ((s_ms - last) < 1000U)
    {
        return;
    }
    last = s_ms;
    vcp_str("[usb]");
    vcp_kv("GINTSTS", USB2_OTG_FS->GINTSTS);
    vcp_kv("GCCFG", USB2_OTG_FS->GCCFG);
    vcp_kv("CRS_CR", CRS->CR);
    vcp_kv("CRS_ISR", CRS->ISR);
    vcp_kv("CRS_CFGR", CRS->CFGR);
    vcp_kv("DSTS", *(volatile uint32_t *)(USB2_OTG_FS_PERIPH_BASE + 0x808UL));
    vcp_kv("mount", g_usb_stats.mount_count);
    vcp_kv("susp", g_usb_stats.suspend_count);
    vcp_kv("crs_err", usb_port_crs_error_count());
    vcp_kv("v33_lost", usb_port_supply_fault_count());
    vcp_kv("vcp_lost", s_vcp_lost);
    vcp_kv("recon", g_usb_stats.reconnect_count);
    vcp_kv("stk", stack_used_bytes());
    vcp_kv("dwc2_to", usb_port_dwc2_timeout_count());
    vcp_kv("evdrop", usb_port_event_drop_count());
    vcp_kv("lrec", g_usb_stats.loop_recover);
    vcp_kv("rxdrop", usb_port_rx_drop_bytes());
    vcp_kv("intoc", usb_port_in_timeout_count());
    vcp_kv("evskip", tud_event_skip_count());
#if EXAMPLE_FAULT_TEST == 5
    vcp_kv("e3", s_e3_ret);
#endif
    vcp_kv("TRIM", (CRS->CR & CRS_CR_TRIM) >> CRS_CR_TRIM_Pos);
    vcp_kv("umount", g_usb_stats.umount_count);
    vcp_kv("vreq", g_usb_stats.vendor_req_count);
    vcp_kv("vreq_ok", g_usb_stats.vendor_req_ok);
    vcp_kv("vreq_last", g_usb_stats.vendor_req_last);
    vcp_kv("v_data", g_usb_stats.vendor_stage_data);
    vcp_kv("v_ack", g_usb_stats.vendor_stage_ack);
    vcp_kv("v_wlen", g_usb_stats.vendor_wlength);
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

/* ---- TinyUSB callbacks ---- */
void tud_mount_cb(void)
{
    g_usb_stats.mount_count++;
    s_blink_ms = 500U;
}

void tud_umount_cb(void)
{
    g_usb_stats.umount_count++;
    s_blink_ms = 125U;
}

void tud_suspend_cb(bool remote_wakeup_en)
{
    (void)remote_wakeup_en;
    g_usb_stats.suspend_count++;
    s_blink_ms = 0U;
}

void tud_resume_cb(void)
{
    s_blink_ms = tud_mounted() ? 500U : 125U;
}

/* Software reconnect (every build): started by the loopback IN deadline (CCL-2 UYG-01) and, in test builds, by APP_REQ_RECONNECT
 * and the TRIM restore. */
static uint32_t s_rc_state; /* 0 idle, 1 waits (status stage), 2 disconnected, waits to reconnect */
static uint32_t s_rc_t;

static void reconnect_task(void)
{
    /* tud_disconnect / tud_connect return false only if the port lacks D+ control; dwc2 has it (CC-03: result deliberately discarded). */
    if ((s_rc_state == 1U) && ((s_ms - s_rc_t) >= 20U)) /* let the status stage reach the host */
    {
        (void)tud_disconnect();
        s_rc_t = s_ms;
        s_rc_state = 2U;
    }
    else if ((s_rc_state == 2U) && ((s_ms - s_rc_t) >= 300U))
    {
        (void)tud_connect();
        g_usb_stats.reconnect_count++;
        s_rc_state = 0U;
    }
    else
    {
        /* idle or waiting */
    }
}

/* WinUSB (MS OS 2.0) first; this example has no vendor request of its own: the rest is STALL. */
#if EXAMPLE_TEST_REQUESTS

static volatile uint32_t s_app_mode; /* APP_MODE_* (test builds) */
static uint32_t s_src_byte;
static uint32_t s_trim_state; /* 0 idle, 1 to be written, 2 manual TRIM active (waits for restore) */
static uint32_t s_trim_val;
static uint32_t s_trim_t;

static void trim_task(void)
{
    /* Test path (CC-03): in this order the CRS calls can only return SPL_OK (CRS clock enabled in usb_port_init, value 0..63
     * checked in the request); the result is deliberately discarded, its effect is measured by the PC tool from the bus behavior. */
    if (s_trim_state == 1U)
    {
        (void)CRS_Disable();
        (void)CRS_SetAutoTrim(0U);
        (void)CRS_SetTrim(s_trim_val);
        (void)CRS_Enable();
        s_trim_t = s_ms;
        s_trim_state = 2U;
    }
    else if ((s_trim_state == 2U) && ((s_ms - s_trim_t) >= TRIM_RESTORE_MS))
    {
        (void)CRS_Disable();
        (void)CRS_SetAutoTrim(1U);
        (void)CRS_Enable();
        s_trim_state = 0U;
        /* software reconnect (reconnect_task) to recover a USB bus corrupted by the unlocked clock */
        if (s_rc_state == 0U)
        {
            s_rc_t = s_ms;
            s_rc_state = 1U;
        }
    }
    else
    {
        /* idle or waiting for restore */
    }
}
#endif /* EXAMPLE_TEST_REQUESTS */

bool tud_vendor_control_xfer_cb(uint8_t rhport, uint8_t stage, const tusb_control_request_t *request)
{
    bool ok;

#if EXAMPLE_TEST_REQUESTS
    if ((request->bmRequestType_bit.type == TUSB_REQ_TYPE_VENDOR) && (request->bmRequestType_bit.direction == TUSB_DIR_OUT) &&
        (request->bmRequestType_bit.recipient == TUSB_REQ_RCPT_DEVICE) && (request->bRequest == APP_REQ_RECONNECT) && (request->wLength == 0U) &&
        (request->wIndex == 0U))
    {
        if (stage == CONTROL_STAGE_SETUP)
        {
            if (s_rc_state != 0U)
            {
                return false; /* previous reconnect still in progress */
            }
            s_rc_t = s_ms;
            s_rc_state = 1U;
            return tud_control_status(rhport, request);
        }
        return true;
    }
    if ((request->bmRequestType_bit.type == TUSB_REQ_TYPE_VENDOR) && (request->bmRequestType_bit.direction == TUSB_DIR_OUT) &&
        (request->bmRequestType_bit.recipient == TUSB_REQ_RCPT_DEVICE) && (request->bRequest == APP_REQ_TRIM) && (request->wLength == 0U) &&
        (request->wIndex == 0U))
    {
        if (stage == CONTROL_STAGE_SETUP)
        {
            if ((request->wValue > CRS_TRIM_MAX) || (s_trim_state == 1U))
            {
                return false;
            }
            s_trim_val = request->wValue;
            s_trim_state = 1U;
            return tud_control_status(rhport, request);
        }
        return true;
    }
    if ((request->bmRequestType_bit.type == TUSB_REQ_TYPE_VENDOR) && (request->bmRequestType_bit.direction == TUSB_DIR_OUT) &&
        (request->bmRequestType_bit.recipient == TUSB_REQ_RCPT_DEVICE) && (request->bRequest == APP_REQ_MODE) && (request->wLength == 0U) &&
        (request->wIndex == 0U))
    {
        if (stage == CONTROL_STAGE_SETUP)
        {
            if (request->wValue > APP_MODE_SOURCE)
            {
                return false;
            }
            s_app_mode = request->wValue;
            s_src_byte = 0U;
            return tud_control_status(rhport, request);
        }
        return true;
    }
#endif
    ok = usb_winusb_control_xfer(rhport, stage, request);

    if (stage == CONTROL_STAGE_DATA)
    {
        g_usb_stats.vendor_stage_data++;
    }
    if (stage == CONTROL_STAGE_ACK)
    {
        g_usb_stats.vendor_stage_ack++;
    }
    if (stage == CONTROL_STAGE_SETUP)
    {
        g_usb_stats.vendor_wlength = request->wLength;
        g_usb_stats.vendor_req_count++;
        g_usb_stats.vendor_req_last = (uint32_t)request->bmRequestType | ((uint32_t)request->bRequest << 8) | ((uint32_t)request->wIndex << 16);
        if (ok)
        {
            g_usb_stats.vendor_req_ok++;
        }
    }
    return ok;
}

/* Loopback: read only as much as there is room on the IN side, so no byte is dropped. */
#if EXAMPLE_TEST_REQUESTS
/* Test modes (APP_REQ_MODE): sink discards bulk OUT data, source keeps bulk IN full with a byte counter. */
static void test_mode_task(void)
{
    static uint8_t tbuf[2048];
    uint32_t n;
    uint32_t i;

    if (!tud_vendor_mounted())
    {
        return;
    }
    if (s_app_mode == APP_MODE_SINK)
    {
        n = tud_vendor_read(tbuf, sizeof(tbuf));
        g_usb_stats.rx_bytes += n;
    }
    else
    {
        n = tud_vendor_write_available();
        if (n > sizeof(tbuf))
        {
            n = sizeof(tbuf);
        }
        for (i = 0U; i < n; i++)
        {
            tbuf[i] = (uint8_t)s_src_byte;
            s_src_byte++;
        }
        if (n != 0U)
        {
            g_usb_stats.tx_bytes += tud_vendor_write(tbuf, n);
            (void)tud_vendor_write_flush(); /* not flushed now: retried next round (test path) */
        }
    }
}
#endif

/* Deadline of the bulk IN completion (CCL-2 UYG-01). Queued IN data leaves the TX FIFO only when the previous IN transfer
 * completes; if that completion event is lost (event queue full: TinyUSB patch 0002, or an expired dwc2 wait: patch 0001), the
 * FIFO never drains and the loopback is dead while the device still looks enumerated. A host that simply does not read is normal
 * flow control and is not a fault, so the deadline acts only when a lost-event counter moved: then, if the IN side made no
 * progress for LOOP_TX_DEADLINE_MS, a software reconnect (reconnect_task) restarts the USB device state (data in flight is lost,
 * the host re-enumerates).
 * Deliberate limit (CCL-2 UYG-01, G8): a stall with no lost-event count is not recovered. From the device side it cannot be told
 * apart from a host that does not read (the IN endpoint simply stays busy), and a reconnect there would break a legitimate host;
 * every known way to lose the completion (queue overflow, expired dwc2 wait) is counted. */
#define LOOP_TX_DEADLINE_MS 1000U
static uint32_t s_tx_ok_t;      /* last time the IN side was empty or freed space */
static uint32_t s_tx_room_last; /* TX FIFO free space at the previous round */
static uint32_t s_loss_ref;     /* lost-event counters at s_tx_ok_t */
#if EXAMPLE_FAULT_TEST == 9
static uint32_t s_fake_loss;    /* simulated lost event (test 9) */
#endif

static uint32_t usb_loss_count(void)
{
    uint32_t n = usb_port_event_drop_count() + usb_port_dwc2_timeout_count() + tud_event_skip_count(); /* TinyUSB 0012 */

#if EXAMPLE_FAULT_TEST == 9
    n += s_fake_loss;
#endif
    return n;
}

static void tx_deadline_task(uint32_t room)
{
    if (room > s_tx_room_last)
    {
        s_tx_ok_t = s_ms; /* progress: an IN transfer completed, so earlier lost events did not block this endpoint */
        s_loss_ref = usb_loss_count();
    }
    else if (room >= (uint32_t)CFG_TUD_VENDOR_TX_BUFSIZE)
    {
        s_tx_ok_t = s_ms; /* nothing queued: no deadline runs; a loss seen now still counts when data queues up later */
    }
    else if (((s_ms - s_tx_ok_t) >= LOOP_TX_DEADLINE_MS) && (usb_loss_count() != s_loss_ref) && (s_rc_state == 0U))
    {
        g_usb_stats.loop_recover++;
        s_rc_t = s_ms;
        s_rc_state = 1U;
        s_tx_ok_t = s_ms; /* one recovery per lost event */
        s_loss_ref = usb_loss_count();
    }
    else
    {
        /* waiting: no data queued for long, or the host is not reading (flow control) */
    }
    s_tx_room_last = room;
}

static void loopback_task(void)
{
    static uint8_t buf[2048]; /* static: 1 KB stack, a local buffer this size does not fit on it (the stack guard fired once at 512 B) */
    uint32_t room;
    uint32_t n;
    uint32_t w;

    if (!tud_vendor_mounted())
    {
        s_tx_ok_t = s_ms;
        s_tx_room_last = 0U;
        return;
    }
    room = tud_vendor_write_available();
    tx_deadline_task(room);
    if (room == 0U)
    {
        return;
    }
    if (room > sizeof(buf))
    {
        room = sizeof(buf);
    }
    n = tud_vendor_read(buf, room);
    if (n == 0U)
    {
        return;
    }
    g_usb_stats.rx_bytes += n;
    w = tud_vendor_write(buf, n);
    g_usb_stats.tx_bytes += w;
    if (w != n)
    {
        g_usb_stats.tx_short++;
    }
    /* if flush fails the data stays in the FIFO and is retried in the next main loop round: result discarded on purpose (CCL-2 CC-03). */
    (void)tud_vendor_write_flush();
}

static void led_task(void)
{
    static uint32_t last;
    static uint8_t on;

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
    VCP_STAGE("H753_TinyUsbVendor: start");
    bkp_init();
    if (RCC_GetResetFlags(&rflags) != SPL_OK)
    {
        rflags = 0U; /* flags could not be read: the IWDG branch does not run, the report prints 0 */
    }
    /* IWDG reset (CCL-2 WDG-06): the main loop hung in the previous run. The counter accumulates in the backup domain and is
     * printed; any other reaction to repeated IWDG resets (safe state, running without USB) is the product's decision: this
     * example only counts. */
    if (((rflags & RCC_RSR_IWDG1RSTF) != 0U) && (s_bkp_ready != 0U))
    {
        /* The counter is trusted only with its magic word (CCL-2 RST-03): a backup domain that kept another image's data, or a
         * partly written pair, starts the count again from 0. */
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
    {
        vcp_str("reset");
        vcp_kv("rcc_flags", rflags);
        vcp_kv("iwdg", ((rflags & RCC_RSR_IWDG1RSTF) != 0U) ? 1U : 0U);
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
    }
#endif
    if (s_bkp_ready != 0U)
    {
        BKP_FMAGIC = 0U;
        BKP_SMAGIC = 0U; /* reported once */
    }
    if (RCC_ClearResetFlags() != SPL_OK)
    {
        /* RMVF write did not take effect (CC-03): flags show as accumulated at the next startup; affects diagnostics, not operation */
        VCP_STAGE("reset flags not cleared");
    }
    board_init();
    VCP_STAGE("board_init ok");
    led_init();
    VCP_STAGE("led_init ok");
#if EXAMPLE_FAULT_TEST == 2
    fault(99U);
#endif
    {
#if EXAMPLE_VCP_LOG
        const uint32_t init_t0 = s_ms;
#endif
        err = usb_port_init();
        if (err != USB_PORT_OK)
        {
            fault(err);
        }
#if EXAMPLE_VCP_LOG
        vcp_str("usb_port_init ok");
        vcp_kv("ms", s_ms - init_t0);
        vcp_str("\r\n");
        vcp_drain();
#endif
    }
#if EXAMPLE_FAULT_TEST == 8
    (void)RCC_SetUsbKernelSource(RCC_USBSRC_OFF); /* test: no PHY clock, the dwc2 core reset cannot finish */
#endif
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
        /* the D+ pull-up is already on (tusb_init): release it first, otherwise the host sees a device that stops answering for
         * the 1 s fault wait (CCL-2 PRT-11); it sees a disconnect instead. CC-03: dwc2 has D+ control, the result is not needed. */
        (void)tud_disconnect();
        fault(51U);
    }
#endif
    /* init succeeded: the retry counter is cleared after the last init step (IWDG start included), otherwise a lasting IWDG
     * start failure (stage 51) reset it on every boot and the retry limit was never reached (CCL G18 review) */
    if (s_bkp_ready != 0U)
    {
        BKP_RCOUNT = 0U;
    }
    for (;;)
    {
        tud_task();
#if EXAMPLE_TEST_REQUESTS
        if (s_app_mode != APP_MODE_LOOPBACK)
        {
            test_mode_task();
        }
        else
#endif
        {
            loopback_task();
        }
        usb_port_poll();
        led_task();
        reconnect_task();
#if EXAMPLE_TEST_REQUESTS
        trim_task();
#endif
        stack_guard_check();
#if EXAMPLE_FAULT_TEST == 1
        if (s_ms > 8000U)
        {
            __asm volatile("udf #0");
        }
#endif
#if EXAMPLE_FAULT_TEST == 3
        if (s_ms > 8000U)
        {
            stack_guard_base()[0] = 0U;
        }
#endif
#if EXAMPLE_FAULT_TEST == 4
        if (s_ms > 8000U)
        {
            SCB->ICSR = SCB_ICSR_NMIPENDSET_Msk; /* software NMI: NMI_Handler (kind 1) */
        }
#endif
#if EXAMPLE_FAULT_TEST == 5
        if ((s_ms > 8000U) && (s_e3_ret == 0xFFU))
        {
            s_e3_ret = (uint32_t)PWR_SetUsbSupply(PWR_USB_SUPPLY_OFF);
        }
#endif
#if EXAMPLE_FAULT_TEST == 6
        if (s_ms > 5000U)
        {
            NVIC_SystemReset();
        }
#endif
#if EXAMPLE_FAULT_TEST == 9
        if ((s_ms > 8000U) && (s_fake_loss == 0U))
        {
            /* the bulk IN endpoint interrupt (DAINTMSK IEPM, EP1 IN) is masked: the next IN completion never reaches TinyUSB,
             * as with a lost event; the bus reset of the recovery restores the mask */
            *(volatile uint32_t *)(USB2_OTG_FS_PERIPH_BASE + 0x81CUL) &= ~(1UL << 1);
            s_fake_loss = 1U;
        }
#endif
#if EXAMPLE_FAULT_TEST == 7
        if (s_ms > 8000U)
        {
            for (;;)
            {
                __NOP(); /* main loop hung */
            }
        }
#endif
#if EXAMPLE_IWDG
        (void)IWDG_Refresh(); /* proof of progress: all loop tasks ran in this round */
#endif
#if EXAMPLE_VCP_LOG
        vcp_status();
#endif
    }
}
