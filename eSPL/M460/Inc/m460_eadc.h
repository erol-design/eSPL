#ifndef M460_EADC_H
#define M460_EADC_H
#include <stddef.h>
#include <stdint.h>
#include "m460_device.h"
#include "m460_status.h"

/* EADC0..EADC2 driver: calibration, 19 sample modules, triggers, averaging, four interrupt lines,
 * PDMA requests (TRM M463/M467 Rev 1.03 section 6.44, Docs/v0.1_EADC_CONTRACT.md).
 *
 * Bring-up: VREF (pin, or SYS_VREFCTL with its pre-load time), kernel clock (CLK_KERNEL_EADCn),
 * module clock, pins PBn as EADC inputs with the digital path off, then EADC_Init, EADC_PollReady
 * until SPL_OK, EADC_ModuleConfig for each sample module, EADC_Start or a hardware trigger.
 *
 * A sample module is one conversion job with its own result register: channel, trigger, sampling
 * time. Modules that wait together are converted in the order of their numbers, 0 first. Results
 * have 12 bits, right aligned, also with averaging.
 *
 * Not in v0.1: differential input, 8 and 10 bits, sums without averaging, trigger delay, double
 * buffer, compare monitors.
 *
 * Check level: instance and module clock checks, NULL pointers are FULL only. Module
 * numbers, masks, channel, trigger and the state of the converter are checked at every level.
 *
 * Concurrency: EADC_ReadResult, EADC_Start, EADC_ReadFlags and EADC_ClearFlags have no
 * read-modify-write and may run in an interrupt handler. Everything else: one context per instance.
 * One trigger owner per sample module: EADC_Start of a module is called from one context only.
 * Its "not busy, result read" check and the trigger write are not one step, so two contexts that
 * start the same module can both get SPL_OK for one conversion (external review M460-019).
 * EADC_ModuleConfig of a module never runs while another context may start it. The driver takes
 * no lock (R3). */

#define EADC_MODULE_COUNT 19U
#define EADC_MODULES_ALL 0x7FFFFU
#define EADC_MODULE_VBG 16U    /* band-gap voltage; SYS_VREFCTL.VBGISEL = 2 suggested by the TRM */
#define EADC_MODULE_VTEMP 17U  /* temperature sensor; on in SYS_IVSCTL */
#define EADC_MODULE_VBAT_4 18U /* VBAT / 4; on in SYS_IVSCTL */

/* Trigger of modules 0..15. */
#define EADC_TRIGGER_SOFTWARE 0x00U
#define EADC_TRIGGER_PIN_RISING 0x21U /* EADCn_ST */
#define EADC_TRIGGER_PIN_FALLING 0x41U
#define EADC_TRIGGER_PIN_BOTH 0x61U
#define EADC_TRIGGER_LINE0 0x02U /* end of a conversion of interrupt line 0: repeats for ever */
#define EADC_TRIGGER_LINE1 0x03U
#define EADC_TRIGGER_TIMER0 0x04U /* TIMER1..3: + 1..3 */
#define EADC_TRIGGER_TIMER1 0x05U
#define EADC_TRIGGER_TIMER2 0x06U
#define EADC_TRIGGER_TIMER3 0x07U
#define EADC_TRIGGER_EPWM0_0 0x08U /* EPWM0 channel 0..5: + 0..5 */
#define EADC_TRIGGER_EPWM1_0 0x0EU /* EPWM1 channel 0..5: + 0..5 */
#define EADC_TRIGGER_BPWM0 0x14U
#define EADC_TRIGGER_BPWM1 0x15U

/* Conversions per trigger, averaged by the chip. */
#define EADC_AVERAGE_1 0U
#define EADC_AVERAGE_2 1U
#define EADC_AVERAGE_4 2U
#define EADC_AVERAGE_8 3U
#define EADC_AVERAGE_16 4U
#define EADC_AVERAGE_32 5U
#define EADC_AVERAGE_64 6U
#define EADC_AVERAGE_128 7U
#define EADC_AVERAGE_256 8U

typedef struct
{
    uint32_t channel;      /* 0..15; modules 16..18: 0 */
    uint32_t trigger;      /* EADC_TRIGGER_*; modules 16..18: EADC_TRIGGER_SOFTWARE */
    uint32_t sampleClocks; /* sampling time in EADC clocks, 1..256; a conversion takes 19 more */
    uint32_t average;      /* EADC_AVERAGE_*; modules 16..18: EADC_AVERAGE_1 */
} EADC_ModuleTypeDef;

#define EADC_LINE_COUNT 4U

/* Flags of EADC_ReadFlags. */
#define EADC_FLAG_LINE0 EADC_STATUS2_ADIF0_Msk /* a module of interrupt line 0 has converted */
#define EADC_FLAG_LINE1 EADC_STATUS2_ADIF1_Msk
#define EADC_FLAG_LINE2 EADC_STATUS2_ADIF2_Msk
#define EADC_FLAG_LINE3 EADC_STATUS2_ADIF3_Msk
#define EADC_FLAG_LINE0_AGAIN EADC_STATUS2_ADOVIF0_Msk /* once more before the flag was cleared */
#define EADC_FLAG_LINE1_AGAIN EADC_STATUS2_ADOVIF1_Msk
#define EADC_FLAG_LINE2_AGAIN EADC_STATUS2_ADOVIF2_Msk
#define EADC_FLAG_LINE3_AGAIN EADC_STATUS2_ADOVIF3_Msk
#define EADC_FLAG_TRIGGER_LOST EADC_STATUS2_STOVF_Msk /* a module was triggered while it waited */
#define EADC_FLAGS_ALL 0x02000F0FU

#ifdef __cplusplus
extern "C"
{
#endif

/* Clears the whole configuration, enables the converter and starts its calibration.
 * PARAM: not an EADC instance (FULL).
 * STATE: the module clock is off (FULL); the converter is enabled or converts: EADC_Disable; the
 * clock comes from HCLK, PCLK1 is slower than HCLK and the clock is above half of PCLK1.
 * HW: the enable does not read back; the converter is off: EADC_PollReady, EADC_ModuleConfig,
 * EADC_Start, EADC_LineConfig and EADC_DmaConfig answer STATE until EADC_Init succeeds.
 * Caller: EADC clock 12..90 MHz (60 MHz below 2.5 V of VREF), VREF stable. Above half of PCLK1
 * about every second calibration gives wrong results without an error (HW-077); the safe exception
 * is a clock from HCLK while PCLK1 is HCLK. A PLL clock is not checked here. */
/* Level: STATE[r] HW[r] */
SPL_Status EADC_Init(EADC_T *eadc);

/* SPL_OK when the calibration is finished.
 * PARAM: not an EADC instance (FULL).
 * STATE: the module clock is off (FULL); the converter is not enabled.
 * BUSY: calibration runs; call again.
 * Caller: bound the polling; about 600 EADC clocks. */
/* Level: STATE[r] BUSY[r] */
SPL_Status EADC_PollReady(EADC_T *eadc);

/* Cancels waiting conversions, turns interrupts, PDMA requests and the converter off.
 * PARAM: not an EADC instance (FULL).
 * STATE: the module clock is off (FULL).
 * BUSY: a conversion still runs; call again.
 * Caller: the PDMA channel and the triggers are separate. Next use: EADC_Init. */
/* Level: BUSY[r] */
SPL_Status EADC_Disable(EADC_T *eadc);

/* Channel 0, software trigger, sampling time 1 clock, no averaging.
 * PARAM: config is NULL (FULL).
 * Caller: the sampling time follows from the source impedance, see the data sheet. */
/* Level: PARAM[F] */
SPL_Status EADC_ModuleStructInit(EADC_ModuleTypeDef *config);

/* Sets one sample module and drops its old result.
 * PARAM: not an EADC instance, config is NULL (FULL); module above 18; a value outside its field;
 * modules 16..18 with channel, trigger or average other than 0.
 * STATE: the module clock is off (FULL); the calibration is not finished.
 * BUSY: the module waits or converts; its hardware trigger is off now; call again.
 * HW: the setting does not read back.
 * State on failure: PARAM and STATE write nothing. BUSY and HW: no hardware trigger; modules
 * 0..15 keep a mark (a trigger delay) and EADC_Start answers STATE for them until a good
 * EADC_ModuleConfig.
 * Modules 16..18 have no place for the mark: after HW they convert their channel with sampling
 * time 1 when started. A module never configured converts channel 0 (reset setting, no mark).
 * Caller: the source of a hardware trigger starts after this call. */
/* Level: PARAM[F,r] STATE[r] HW[r] BUSY[r] */
SPL_Status EADC_ModuleConfig(EADC_T *eadc, uint32_t module, const EADC_ModuleTypeDef *config);

/* Triggers the sample modules of the mask (1U << module).
 * PARAM: not an EADC instance (FULL); modules is empty or above EADC_MODULES_ALL.
 * STATE: the module clock is off (FULL); the calibration is not finished; EADC_ModuleConfig of a
 * module failed (HW); a module not served by PDMA has a result that was not read (the next
 * EADC_ReadResult would give the old value with SPL_OK; read it first, it tells "lost").
 * BUSY: one of the modules still waits or converts; nothing is triggered.
 * State on failure: nothing written.
 * Caller: the module is configured. */
/* Level: PARAM[r] STATE[r] BUSY[r] */
SPL_Status EADC_Start(EADC_T *eadc, uint32_t modules);

/* Takes the result of a sample module. *value: 0..4095. *lost: 1 when an older result was
 * overwritten before it was read, else 0.
 * PARAM: not an EADC instance, a pointer is NULL (FULL); module above 18.
 * STATE: the module clock is off (FULL).
 * WOULD_BLOCK: no new result; *value and *lost are not changed.
 * Caller: not for a module that is served by PDMA: the read takes the result away. */
/* Level: PARAM[F,r] WOULD_BLOCK[r] */
SPL_Status EADC_ReadResult(EADC_T *eadc, uint32_t module, uint32_t *value, uint32_t *lost);

/* Interrupt line (0..3) requested by the end of conversion of these modules; old flags of the
 * line are cleared. modules 0: line off.
 * PARAM: not an EADC instance (FULL); line above 3; modules above EADC_MODULES_ALL.
 * STATE: the module clock is off (FULL); the converter is not enabled; modules not 0 while PDMA
 * requests are on (TRM PDMACTL: every interrupt line must be off then). Nothing written.
 * HW: the setting does not read back; the line is off.
 * Caller: EADCnl_IRQn in the NVIC (n instance, l line). Not from an interrupt handler
 * (read-modify-write). */
/* Level: PARAM[r] STATE[r] HW[r] */
SPL_Status EADC_LineConfig(EADC_T *eadc, uint32_t line, uint32_t modules);

/* *flags = EADC_FLAG_* bits that are set. No side effect.
 * PARAM: not an EADC instance, flags is NULL (FULL).
 * STATE: the module clock is off (FULL).
 * Caller: none */
/* Level: PARAM[F] */
SPL_Status EADC_ReadFlags(EADC_T *eadc, uint32_t *flags);

/* Clears flags; others are not touched.
 * PARAM: not an EADC instance (FULL); flags is empty or not inside EADC_FLAGS_ALL.
 * STATE: the module clock is off (FULL).
 * Caller: in an interrupt handler clear first, then read the results. */
/* Level: PARAM[r] */
SPL_Status EADC_ClearFlags(EADC_T *eadc, uint32_t flags);

/* PDMA requests for the results of these modules; old results of them are dropped. modules 0: off.
 * PARAM: not an EADC instance (FULL); modules above EADC_MODULES_ALL.
 * STATE: the module clock is off (FULL); the calibration is not finished; modules not 0 while an
 * interrupt line is on (TRM PDMACTL asks for every ADCIENn = 0). Nothing written.
 * HW: the setting does not read back; no requests.
 * Caller: PDMA channel started before the first trigger: PDMA_REQUEST_EADCn_RX, source
 * &eadc->CURDAT fixed, 16 or 32 bits, single requests. With several modules the results come in the
 * order of their numbers; transfer count a multiple of the number of modules. With 16-bit items
 * the overrun bit (CURDAT bit 16) is not moved: a lost result is not seen. */
/* Level: PARAM[r] STATE[r] HW[r] */
SPL_Status EADC_DmaConfig(EADC_T *eadc, uint32_t modules);

#ifdef __cplusplus
}
#endif

#endif /* M460_EADC_H */
