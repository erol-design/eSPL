/* SPDX-License-Identifier: MIT */
/* Board helpers shared by the peripheral examples (Examples/Peripherals): 1 ms tick, LED, user
 * button, text console on the ST-LINK virtual COM port, optional 170 MHz system clock, and the
 * status-check habit of eSPL applications.
 *
 * Default board: NUCLEO-G431RB (STM32G431RBTx, MB1367)
 *   LED LD2      PA5 (high = on)
 *   Button B1    PC13 (pressed = high on MB1367: B1 pulls PC13 to VDD, board pull-down)
 *   Console      LPUART1, PA2 TX / PA3 RX, AF12, 115200 8N1 (ST-LINK virtual COM port)
 *                Kernel clock HSI16: the baud rate does not change with the system clock.
 *   HSE          24 MHz crystal X3; LSE 32.768 kHz crystal X2
 * NUCLEO-G474RE (MB1367 too) uses the same pins. For another board change the EX_* macros.
 *
 * Every SPL call in the examples goes through EX_CHECK or EX_WAIT: a status other than SPL_OK
 * prints the status and the source line on the console and stops in Ex_Fatal (the status stays in
 * g_ex_fatal_status and g_ex_fatal_line for the debugger). An error stays visible; it is never
 * retried silently or hidden. */
#ifndef EX_BOARD_H
#define EX_BOARD_H

#include <stdint.h>
#include "stm32g4_spl.h"

#define EX_LED_PORT GPIOA
#define EX_LED_PIN 5U
#define EX_BUTTON_PORT GPIOC
#define EX_BUTTON_PIN 13U
#define EX_BUTTON_ACTIVE_HIGH 1U /* MB1367: pressed = 1 */
#define EX_CONSOLE LPUART1
#define EX_CONSOLE_AF 12U
#define EX_CONSOLE_BAUD 115200UL
#define EX_HSE_HZ 24000000UL /* X3 crystal; 0 on a board without HSE */
#define EX_SYSCLK_170MHZ 170000000UL

extern volatile SPL_Status g_ex_fatal_status;
extern volatile uint32_t g_ex_fatal_line;

/* SysTick 1 ms tick at SystemCoreClock (HSI16 16 MHz after reset), LED off, button input,
 * console. Call first in main. */
void Ex_Init(void);
/* SysTick reload for a new HCLK; call after every HCLK change (Ex_SystemClock170MHz does it). */
void Ex_TickStart(uint32_t hclk_hz);
/* HSI16 -> 170 MHz from the 24 MHz HSE (PLL M 6, N 85, R 2), Range 1 boost, flash wait states,
 * prefetch and caches, APB1 = APB2 = 170 MHz. Order per RM0440 6.1.5 / 7.2.7 (AHB /2 during the
 * switch, >= 1 us before /1). Updates SystemCoreClock and SysTick. Call once, after Ex_Init,
 * from the reset clock (HSI16, PLL off): the PLL cannot be reconfigured while it runs. */
void Ex_SystemClock170MHz(void);

/* Stops the application: prints the status and line, interrupts off, endless loop. Replace with
 * the product's safe state in a real application. */
void Ex_Fatal(SPL_Status status, uint32_t line);
void Ex_CheckLine(SPL_Status status, uint32_t line);
#define EX_CHECK(call) Ex_CheckLine((call), (uint32_t)__LINE__)

/* eSPL never waits inside a driver: BUSY / WOULD_BLOCK mean "try again later". EX_WAIT repeats
 * the call while it returns one of them and stops with SPL_ERR_TIMEOUT when timeout_ms runs out;
 * any other status than SPL_OK is fatal. The bound matters: a missing crystal or a stuck bus
 * would otherwise hang the loop forever. */
#define EX_WAIT(call, timeout_ms)                                                                  \
    do                                                                                             \
    {                                                                                              \
        uint32_t ex_t0_ = Ex_Millis();                                                             \
        SPL_Status ex_s_ = (call);                                                                 \
        while ((ex_s_ == SPL_BUSY) || (ex_s_ == SPL_WOULD_BLOCK))                                  \
        {                                                                                          \
            if (Ex_Expired(ex_t0_, (timeout_ms)) != 0U)                                            \
            {                                                                                      \
                ex_s_ = SPL_ERR_TIMEOUT;                                                           \
            }                                                                                      \
            else                                                                                   \
            {                                                                                      \
                ex_s_ = (call);                                                                    \
            }                                                                                      \
        }                                                                                          \
        Ex_CheckLine(ex_s_, (uint32_t)__LINE__);                                                   \
    } while (0)

/* Polls a query API (one that writes a uint8_t flag) until the flag is 1, bounded by
 * timeout_ms. Example: EX_WAIT_FLAG(RCC_GetPllReady(&ready), ready, 10U). */
#define EX_WAIT_FLAG(call, flag, timeout_ms)                                                       \
    do                                                                                             \
    {                                                                                              \
        uint32_t ex_t0_ = Ex_Millis();                                                             \
        (flag) = 0U;                                                                               \
        Ex_CheckLine((call), (uint32_t)__LINE__);                                                  \
        while ((flag) == 0U)                                                                       \
        {                                                                                          \
            if (Ex_Expired(ex_t0_, (timeout_ms)) != 0U)                                            \
            {                                                                                      \
                Ex_Fatal(SPL_ERR_TIMEOUT, (uint32_t)__LINE__);                                     \
            }                                                                                      \
            Ex_CheckLine((call), (uint32_t)__LINE__);                                              \
        }                                                                                          \
    } while (0)

uint32_t Ex_Millis(void);
/* 1 when ms milliseconds have passed since start (wrap-around safe). */
uint8_t Ex_Expired(uint32_t start, uint32_t ms);
/* Waits at least ms milliseconds (at most ms + 1). */
void Ex_DelayMs(uint32_t ms);

void Ex_Led(uint8_t on);
void Ex_LedToggle(void);
uint8_t Ex_ButtonPressed(void);

/* Blocking console output (bounded per character). */
void Ex_Print(const char *text);
void Ex_PrintU32(uint32_t value);
void Ex_PrintI32(int32_t value);
void Ex_PrintHex(uint32_t value);
/* Non-blocking console input: 1 and *byte when a character was received, else 0. */
uint8_t Ex_GetChar(uint8_t *byte);
/* 1 when the console has sent its last frame (call before Stop mode or a clock change). */
uint8_t Ex_ConsoleIdle(void);

#endif /* EX_BOARD_H */
