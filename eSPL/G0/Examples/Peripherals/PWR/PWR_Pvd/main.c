/* SPDX-License-Identifier: MIT */
/* PWR_Pvd: programmable voltage detector on the external PVD_IN pin (PB7). PVDRT = 7 compares
 * PB7 with the internal reference VREFINT (about 1.2 V) instead of VDD with a fixed threshold, so
 * the detector can be exercised on the board without changing the supply: turn a potentiometer
 * on PB7 and the PVD output (PVDO) follows. Each crossing raises an interrupt through EXTI line
 * 16 (both edges); the main loop prints the state and the number of edges.
 *   PVDO = 1: PB7 below VREFINT ("supply low" in a real design),
 *   PVDO = 0: PB7 above VREFINT.
 *
 * Shows: PWR clock first (caller duty of every PWR call), PB7 in analog mode (no digital input
 * buffer on a slowly moving voltage), PWR_ConfigPVD with the PVD_IN code, EXTI line 16 as a
 * configurable line with both edges, the PVD interrupt vector of the SKU (PVD_VDDIO2_IRQn on
 * G0B1/G0C1, PVD_IRQn on the other G0x1). The handler clears the EXTI pending bit itself. A real
 * brown-out early warning uses the VDD thresholds (falling 0..6, rising 0..6) instead: the
 * application then has a few milliseconds to save data before the BOR reset.
 * Value line SKUs (G030/G050/G070/G0B0) have no PVD: SPL_G0_HAS_PVD = 0. */
#include "ex_board.h"

#if SPL_G0_HAS_PVD

#define PVD_EXTI_LINE 16U
#define PVD_IN_PORT GPIOB
#define PVD_IN_PIN 7U

#if defined(STM32G0B1xx) || defined(STM32G0C1xx)
#define PVD_IRQ PVD_VDDIO2_IRQn
#define PVD_HANDLER PVD_VDDIO2_IRQHandler
#else
#define PVD_IRQ PVD_IRQn
#define PVD_HANDLER PVD_IRQHandler
#endif

static volatile uint32_t g_edges;

void PVD_HANDLER(void);

void PVD_HANDLER(void)
{
    uint8_t pending = 0U;

    EX_CHECK(EXTI_GetPending(PVD_EXTI_LINE, &pending));
    if (pending != 0U)
    {
        EX_CHECK(EXTI_ClearPending(PVD_EXTI_LINE));
        g_edges++;
    }
}

int main(void)
{
    GPIO_InitTypeDef pin;
    uint8_t below = 0U;
    uint8_t shown = 0xFFU;
    uint32_t edges_shown = 0U;

    Ex_Init();
    Ex_Print("\r\nPWR_Pvd: PVD_IN (PB7) against VREFINT\r\n");

    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_PWR));
    EX_CHECK(RCC_GpioClockEnable(PVD_IN_PORT));
    GPIO_StructInit(&pin);
    pin.pins = 1UL << PVD_IN_PIN;
    pin.mode = (uint32_t)GPIO_MODE_ANALOG; /* pull must stay GPIO_NO_PULL in analog mode */
    EX_CHECK(GPIO_Init(PVD_IN_PORT, &pin));

    /* falling is ignored by the hardware with rising = 7, but still range-checked: pass 0. */
    EX_CHECK(PWR_ConfigPVD(0U, PWR_PVD_RISING_PVD_IN, 1U));

    EX_CHECK(EXTI_ClearPending(PVD_EXTI_LINE));
    EX_CHECK(EXTI_LineConfig(PVD_EXTI_LINE, EXTI_TRIGGER_BOTH, EXTI_MODE_INTERRUPT));
    EX_CHECK(NVIC_ClearPending(PVD_IRQ));
    EX_CHECK(NVIC_SetIrqPriority(PVD_IRQ, 1U));
    EX_CHECK(NVIC_Enable(PVD_IRQ));

    for (;;)
    {
        uint32_t edges = g_edges;

        EX_CHECK(PWR_GetPVDOutput(&below));
        if ((below != shown) || (edges != edges_shown))
        {
            shown = below;
            edges_shown = edges;
            Ex_Print((below != 0U) ? "PB7 below VREFINT (PVDO 1)" : "PB7 above VREFINT (PVDO 0)");
            Ex_Print(", edges ");
            Ex_PrintU32(edges);
            Ex_Print("\r\n");
            Ex_Led(below);
        }
        Ex_DelayMs(100U);
    }
}

#else /* !SPL_G0_HAS_PVD */

int main(void)
{
    Ex_Init();
    Ex_Print("\r\nPWR_Pvd: needs a SKU with PVD\r\n");
    for (;;)
    {
    }
}

#endif /* SPL_G0_HAS_PVD */
