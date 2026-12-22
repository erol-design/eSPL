#ifndef M460_WDT_H
#define M460_WDT_H
#include <stddef.h>
#include <stdint.h>
#include "m460_device.h"
#include "m460_status.h"

/* WDT / WWDT driver: watchdog timer and window watchdog timer (TRM M463/M467 Rev 1.03 sections
 * 6.14 and 6.15, Docs/v0.1_WDT_CONTRACT.md).
 *
 * WDT: free running counter. At the time-out interval the flag (and interrupt) comes, after a
 * further reset delay the chip is reset, unless WDT_Feed was called meanwhile.
 * WWDT: 6-bit down counter from 63. The chip is reset when it reaches 0 and also when it is
 * reloaded too early (counter above the window value). Its configuration can be written ONCE per
 * chip reset.
 *
 * Clocks: CLK_KernelClockConfig(CLK_KERNEL_WDT / CLK_KERNEL_WWDT, ..) and CLK_PERIPH_WDT (one gate
 * for both) before the Init. The WDT configuration is write-protected: register lock open in
 * WDT_Init and WDT_DeInit. Feeding needs no open lock.
 *
 * Caller duties: feed from the place that proves the application alive, not from a timer
 * interrupt; keep 2 WDT clocks (3 WWDT clocks) of margin, a feed takes that long to act. CONFIG0
 * can force the WDT on: WDT_DeInit then reports SPL_ERR_HW.
 *
 * Check level: NULL, clock-off and lock checks are FULL only; field ranges, flag masks, "WWDT
 * already configured" and "WWDT feed outside the window" are checked at every level.
 *
 * Concurrency: no static state. Configuration and flags thread-only; the feed is a single write
 * (WDT) and may be called from any one context. */

/* WDT time-out interval in WDT clocks (WDT_CTL.TOUTSEL): 2^(4 + 2n). At LIRC 10 kHz: 1.6 ms,
 * 6.4 ms, 25.6 ms, 102.4 ms, 409.6 ms, 1.64 s, 6.55 s, 26.2 s, 104.9 s. LIRC is an RC oscillator:
 * its tolerance over voltage and temperature is in the data sheet, not here. Choose the interval
 * for the fastest LIRC (feed often enough) and the reset delay for the slowest. */
#define WDT_INTERVAL_16 0U
#define WDT_INTERVAL_64 1U
#define WDT_INTERVAL_256 2U
#define WDT_INTERVAL_1024 3U
#define WDT_INTERVAL_4096 4U
#define WDT_INTERVAL_16384 5U
#define WDT_INTERVAL_65536 6U
#define WDT_INTERVAL_262144 7U
#define WDT_INTERVAL_1048576 8U

/* Clocks from the time-out to the chip reset (WDT_ALTCTL.RSTDSEL). */
#define WDT_DELAY_1026 0U
#define WDT_DELAY_130 1U
#define WDT_DELAY_18 2U
#define WDT_DELAY_3 3U

/* Flags of WDT_ReadFlags / WDT_ClearFlags (WDT_CTL bits). */
#define WDT_FLAG_TIMEOUT WDT_CTL_IF_Msk
#define WDT_FLAG_RESET WDT_CTL_RSTF_Msk /* the last chip reset came from the WDT */
#define WDT_FLAG_WAKEUP WDT_CTL_WKF_Msk
#define WDT_FLAGS_ALL (WDT_FLAG_TIMEOUT | WDT_FLAG_RESET | WDT_FLAG_WAKEUP)

typedef struct
{
    uint32_t interval;   /* WDT_INTERVAL_* */
    uint32_t resetDelay; /* WDT_DELAY_* */
    uint8_t resetChip;   /* 1: chip reset after the delay */
    uint8_t interrupt;   /* 1: interrupt at the time-out */
    uint8_t wakeup;      /* 1: time-out interrupt wakes the chip (clock LIRC or LXT); needs
                          * interrupt = 1, the wake-up comes from the interrupt (else PARAM) */
} WDT_InitTypeDef;

/* WWDT clock prescaler (WWDT_CTL.PSCSEL): 1, 2, 4, 8, 16, 32, 64, 128, 192, 256, 384, 512, 768,
 * 1024, 1536, 2048 for the codes 0..15. Time to reset = prescaler * 64 clocks. */
#define WWDT_PRESCALER_CODE_MAX 15U

typedef struct
{
    uint32_t prescalerCode; /* 0..15, table above */
    uint32_t window;        /* feeding is allowed while the counter is <= window: 1..62
                             * (code 0: 3..62, code 1: 2..62) */
    uint8_t interrupt;      /* 1: interrupt when the counter reaches the window value */
} WWDT_InitTypeDef;

#ifdef __cplusplus
extern "C"
{
#endif

/* Writes the defaults: interval 16384 clocks, reset delay 1026 clocks, chip reset on, interrupt
 * and wake-up off.
 * PARAM: cfg is NULL.
 * Caller: none */
/* Level: PARAM[F] */
SPL_Status WDT_StructInit(WDT_InitTypeDef *cfg);

/* Clears the counter, writes the configuration, starts the WDT and reads the configuration back.
 * A running WDT (CONFIG0, bootloader) is taken over with the new configuration. The flags are not
 * cleared: the reset cause stays readable.
 * PARAM: cfg is NULL; interval, resetDelay or a switch out of range.
 * STATE: the register lock is closed; the module clock is off.
 * BUSY: an earlier enable / disable has not become active yet (4 WDT clocks); nothing written.
 * HW: the configuration does not read back as written (at FAST also the closed lock): do not rely
 * on the watchdog.
 * State on failure: PARAM / STATE / BUSY: nothing written. HW: undefined which part was taken;
 * there is no mark: WDT_Feed and the other calls still work.
 * Caller: an old time-out flag raises an enabled interrupt at once: read and clear it first;
 * register lock open; WDT kernel clock selected and running; the watchdog acts from 4 WDT
 * clocks after the call (WDT_IsActive). */
/* Level: PARAM[F,r] STATE[F] HW[r] BUSY[r] */
SPL_Status WDT_Init(const WDT_InitTypeDef *cfg);

/* Stops the WDT and switches interrupt, wake-up and reset off.
 * STATE: the register lock is closed; the module clock is off.
 * BUSY: an earlier enable / disable has not become active yet; nothing written.
 * HW: the WDT is still enabled: CONFIG0 forces it on, or (FAST) the lock is closed. Keep feeding.
 * State on failure: HW: still running.
 * Caller: register lock open. */
/* Level: STATE[F] HW[r] BUSY[r] */
SPL_Status WDT_DeInit(void);

/* *active = 1 when the WDT is enabled and the enable has taken effect, else 0.
 * PARAM: active is NULL.
 * STATE: the module clock is off.
 * Caller: none */
/* Level: PARAM[F] STATE[F] */
SPL_Status WDT_IsActive(uint8_t *active);

/* Sets the WDT counter back to 0 (takes 2 WDT clocks).
 * STATE: the module clock is off.
 * Caller: none */
/* Level: STATE[F] */
SPL_Status WDT_Feed(void);

/* *flags = WDT_FLAG_* bits. No side effect.
 * PARAM: flags is NULL.
 * STATE: the module clock is off.
 * Caller: none */
/* Level: PARAM[F] STATE[F] */
SPL_Status WDT_ReadFlags(uint32_t *flags);

/* Clears the given flags; the configuration bits of the same register keep their value and the
 * other flags are not touched.
 * PARAM: flags is 0 or has a bit outside WDT_FLAGS_ALL.
 * STATE: the module clock is off.
 * HW: WDT_FLAG_RESET or WDT_FLAG_WAKEUP still reads 1 after the clear. The vendor header marks
 * WKF write-protected, the TRM (p. 965) does not: with HW for WDT_FLAG_WAKEUP open the register
 * lock (SYS_UnlockRegisters) and call again. WDT_FLAG_TIMEOUT is not read back (a new time-out
 * may set it at once).
 * Caller: clearing WDT_FLAG_TIMEOUT does not stop the reset delay: call WDT_Feed. */
/* Level: PARAM[r] STATE[F] HW[r] */
SPL_Status WDT_ClearFlags(uint32_t flags);

/* Writes the defaults: prescaler code 5 (32), window 32, interrupt off.
 * PARAM: cfg is NULL.
 * Caller: none */
/* Level: PARAM[F] */
SPL_Status WWDT_StructInit(WWDT_InitTypeDef *cfg);

/* Writes the configuration and starts the WWDT. IRREVERSIBLE until the next chip reset.
 * PARAM: cfg is NULL; prescalerCode, window or interrupt out of range (windows the TRM excludes
 * are refused: with them every feed resets the chip or the interrupt never comes).
 * STATE: the module clock is off; the WWDT was already started since the last reset (every level:
 * the second write has no effect).
 * HW: the configuration does not read back: the register was already written once.
 * State on failure: nothing changed.
 * Caller: WWDT kernel clock selected and running. */
/* Level: PARAM[F,r] STATE[F,r] HW[r] */
SPL_Status WWDT_Init(const WWDT_InitTypeDef *cfg);

/* Reloads the WWDT counter (takes 3 WWDT clocks) and clears the window flag.
 * STATE: the module clock is off (FULL); outside the window, or this window was already fed (every
 * level: the write would reset the chip at once). Nothing written.
 * Caller: between two calls wait until the next window opens (interrupt or WWDT_FLAG_WINDOW). */
/* Level: STATE[F,r] */
SPL_Status WWDT_Feed(void);

/* *count = present value of the down counter (0..63).
 * PARAM: count is NULL.
 * STATE: the module clock is off.
 * Caller: none */
/* Level: PARAM[F] STATE[F] */
SPL_Status WWDT_ReadCounter(uint32_t *count);

/* Flags of WWDT_ReadFlags (WWDT_STATUS bits). */
#define WWDT_FLAG_WINDOW WWDT_STATUS_WWDTIF_Msk /* window open, not fed yet */
#define WWDT_FLAG_RESET WWDT_STATUS_WWDTRF_Msk  /* the last chip reset came from the WWDT */

/* *flags = WWDT_FLAG_* bits. No side effect.
 * PARAM: flags is NULL.
 * STATE: the module clock is off.
 * Caller: none */
/* Level: PARAM[F] STATE[F] */
SPL_Status WWDT_ReadFlags(uint32_t *flags);

/* Clears the reset cause flag WWDT_FLAG_RESET. The window flag is cleared by WWDT_Feed only.
 * STATE: the module clock is off.
 * Caller: none */
/* Level: STATE[F] */
SPL_Status WWDT_ClearResetFlag(void);

#ifdef __cplusplus
}
#endif

#endif /* M460_WDT_H */
