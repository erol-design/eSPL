/* SPDX-License-Identifier: MIT */
/* UCPD_SinkAttach: USB Type-C attach detection as a sink. UCPD1 presents Rd on both CC lines and
 * watches their voltage: a source (charger, PC port) pulls one CC line up through Rp, and the
 * voltage level tells how much current the source offers without USB PD:
 *   VSTATE 0  vRa   nothing attached (or the cable's Ra on the other line)
 *   VSTATE 1  vRd-USB  default USB current (500 / 900 mA)
 *   VSTATE 2  vRd-1.5  1.5 A at 5 V
 *   VSTATE 3  vRd-3.0  3.0 A at 5 V
 * The line that sees Rp gives the cable orientation (CC1 or CC2). Attach is reported after the
 * state was stable for tCCDebounce (here 120 ms), detach after both lines were open for 20 ms
 * (tPDDebounce), as the Type-C specification asks.
 *
 * Pins: UCPD1_CC1 PA8 (Arduino D7), UCPD1_CC2 PB15 (morpho header). NUCLEO-G0B1RE has no Type-C
 * receptacle on these pins: wire a Type-C receptacle breakout (CC1, CC2, GND) or a sink
 * expansion board. Do NOT connect VBUS to the board: after attach the source switches VBUS
 * (5 V) on. The CC pins of the STM32 have their own Rd resistors; no external parts are needed
 * for detection (a TCPP01-style protection is recommended in a product).
 *
 * Shows: caller duties of the UCPD driver: bus clock, SYSCFG clock (UCPD_Strobe writes
 * SYSCFG_CFGR1), ucpd_ker_ck = HSI16 / 2 = 8 MHz (PSC 1, inside 6..9 MHz) with the HBITCLKDIV /
 * TRANSWIN / IFRGAP values for BMC (only needed for USB PD messages, set here anyway), CC pins in
 * analog mode; UCPD_TypeCConfig (ANAMODE = sink) takes effect only after UCPD_Strobe, which also
 * releases the dead-battery pull-downs. Debouncing, VBUS checks and the USB PD protocol are the
 * application's (not done by the driver). */
#include "ex_board.h"

#if SPL_G0_HAS_UCPD

#define ATTACH_DEBOUNCE_MS 120U
#define DETACH_DEBOUNCE_MS 20U

static void CcPins(void)
{
    GPIO_InitTypeDef pin;

    EX_CHECK(RCC_GpioClockEnable(GPIOA));
    EX_CHECK(RCC_GpioClockEnable(GPIOB));
    GPIO_StructInit(&pin);
    pin.mode = (uint32_t)GPIO_MODE_ANALOG; /* the UCPD analog front end owns the pins */
    pin.pull = (uint32_t)GPIO_NO_PULL;
    pin.pins = 1UL << 8U; /* PA8 = UCPD1_CC1 */
    EX_CHECK(GPIO_Init(GPIOA, &pin));
    pin.pins = 1UL << 15U; /* PB15 = UCPD1_CC2 */
    EX_CHECK(GPIO_Init(GPIOB, &pin));
}

static void UcpdSetup(void)
{
    UCPD_ConfigTypeDef cfg = {0};
    UCPD_TypeCTypeDef tc = {0};

    CcPins();
    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_SYSCFG));
    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_UCPD1));

    EX_CHECK(UCPD_Disable(UCPD1)); /* CFGR1 / CFGR2 only with UCPDEN = 0 */
    cfg.prescaler = 1U;            /* HSI16 / 2 = 8 MHz */
    cfg.half_bit_div = 13U;        /* / 14 -> 571 kHz half-bit clock, BMC about 286 kbit/s */
    cfg.transition_win = 7U;       /* / 8 */
    cfg.interframe_gap = 16U;      /* / 17 */
    cfg.rx_ordered_sets = 0U;      /* no USB PD reception in this example */
    EX_CHECK(UCPD_Config(UCPD1, &cfg));
    EX_CHECK(UCPD_Enable(UCPD1));

    tc.sink = 1U;       /* Rd on the CC lines */
    tc.rp_current = 0U; /* sink: must be 0 */
    tc.cc_enable = 3U;  /* both lines: the orientation is not known yet */
    EX_CHECK(UCPD_TypeCConfig(UCPD1, &tc));
    EX_CHECK(UCPD_Strobe(UCPD1)); /* apply ANAMODE, release the dead-battery pull-downs */
}

static void PrintState(uint8_t cc1, uint8_t cc2)
{
    static const char *const level[4] = {"none", "default USB", "1.5 A", "3.0 A"};

    if ((cc1 == 0U) && (cc2 == 0U))
    {
        Ex_Print("detached\r\n");
        return;
    }
    Ex_Print("attached on ");
    Ex_Print((cc1 >= cc2) ? "CC1" : "CC2");
    Ex_Print(", source offers ");
    Ex_Print(level[(cc1 >= cc2) ? cc1 : cc2]);
    Ex_Print(" (CC1 ");
    Ex_PrintU32(cc1);
    Ex_Print(", CC2 ");
    Ex_PrintU32(cc2);
    Ex_Print(")\r\n");
}

int main(void)
{
    uint8_t cc1 = 0U;
    uint8_t cc2 = 0U;
    uint8_t cand1 = 0U;
    uint8_t cand2 = 0U;
    uint8_t rep1 = 0xFFU; /* reported state: nothing reported yet */
    uint8_t rep2 = 0xFFU;
    uint32_t t_change;

    Ex_Init();
    Ex_Print("\r\nUCPD_SinkAttach: UCPD1 sink, CC1 PA8 / CC2 PB15\r\n");
    UcpdSetup();
    t_change = Ex_Millis();

    for (;;)
    {
        EX_CHECK(UCPD_GetCcState(UCPD1, &cc1, &cc2));
        if ((cc1 != cand1) || (cc2 != cand2))
        {
            cand1 = cc1; /* new candidate state: restart the debounce time */
            cand2 = cc2;
            t_change = Ex_Millis();
        }
        else if ((cand1 != rep1) || (cand2 != rep2))
        {
            uint32_t debounce =
                ((cand1 == 0U) && (cand2 == 0U)) ? DETACH_DEBOUNCE_MS : ATTACH_DEBOUNCE_MS;

            if (Ex_Expired(t_change, debounce) != 0U)
            {
                rep1 = cand1;
                rep2 = cand2;
                PrintState(rep1, rep2);
                Ex_Led(((rep1 | rep2) != 0U) ? 1U : 0U); /* LED on while attached */
            }
        }
        else
        {
            /* stable and already reported */
        }
        Ex_DelayMs(5U);
    }
}

#else /* SPL_G0_HAS_UCPD */

int main(void)
{
    Ex_Init();
    Ex_Print("\r\nUCPD_SinkAttach: needs a SKU with UCPD (STM32G071 / G081 / G0B1 / G0C1)\r\n");
    for (;;)
    {
    }
}

#endif /* SPL_G0_HAS_UCPD */
