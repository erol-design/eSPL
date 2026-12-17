/* SPDX-License-Identifier: MIT */
/* PWR_Pvd: programmable voltage detector on the external PVD_IN pin (PB7). PLS = 7 compares PB7
 * with the internal reference VREFINT (about 1.2 V) instead of VDD with a fixed threshold, so the
 * detector can be exercised on the board without changing the supply: turn a potentiometer on
 * PB7 and the PVD output (PVDO) follows. Each crossing raises an interrupt through EXTI line 16
 * (both edges); the main loop prints the state and the number of edges.
 *   PVDO = 1: PB7 below VREFINT ("supply low" in a real design),
 *   PVDO = 0: PB7 above VREFINT.
 *
 * Shows: PWR clock first (caller duty of every PWR call), PB7 in analog mode (caller duty of
 * PWR_PVD_EXT_INPUT; no digital input buffer on a slowly moving voltage), PWR_ConfigPVD with the
 * PVD_IN code (STATE if SYSCFG_CFGR2.PVDL has locked the PVD), EXTI line 16 as a configurable line
 * with both edges, pending bits cleared before unmasking (EXTI and NVIC, KSM-12), the handler
 * clears the EXTI pending bit itself. With both edges the handler cannot tell rising from
 * falling (CCL-2 GPIO-06): the main loop reads the level with PWR_GetPVDOutput. A real brown-out
 * early warning uses the VDD thresholds PWR_PVD_LEVEL0..6 (about 2.0..2.9 V) instead: the
 * application then has a few milliseconds to save data before the BOR reset.
 * ES0431 2.1.3: the handler ends with a DSB. */
#include "ex_board.h"

#define PVD_EXTI_LINE 16U
#define PVD_IN_PORT GPIOB
#define PVD_IN_PIN 7U

static volatile uint32_t g_edges;

void PVD_PVM_IRQHandler(void);

void PVD_PVM_IRQHandler(void)
{
    uint8_t pending = 0U;

    EX_CHECK(EXTI_GetPending(PVD_EXTI_LINE, &pending));
    if (pending != 0U)
    {
        EX_CHECK(EXTI_ClearPending(PVD_EXTI_LINE));
        g_edges++;
    }
    __DSB(); /* ES0431 2.1.3 */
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
    pin.pull = (uint32_t)GPIO_NO_PULL;
    EX_CHECK(GPIO_Init(PVD_IN_PORT, &pin));

    EX_CHECK(PWR_ConfigPVD(PWR_PVD_EXT_INPUT, 1U));
    /* PVDO settles some microseconds after PVDE = 1: wait before the edges are enabled, else
     * the settling transition counts as a first edge. */
    Ex_DelayMs(1U);

    EX_CHECK(EXTI_ClearPending(PVD_EXTI_LINE)); /* an edge latched while PVDE was set */
    EX_CHECK(EXTI_LineConfig(PVD_EXTI_LINE, EXTI_TRIGGER_BOTH, EXTI_MODE_INTERRUPT));
    EX_CHECK(NVIC_SetIrqPriority(PVD_PVM_IRQn, 1U, 0U));
    EX_CHECK(NVIC_ClearPending(PVD_PVM_IRQn));
    EX_CHECK(NVIC_Enable(PVD_PVM_IRQn));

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
