/*
* The MIT License (MIT)
 *
 * Copyright (c) 2024 Ha Thach (tinyusb.org)
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 *
 * This file is part of the TinyUSB stack.
 */

#ifndef TUSB_DWC2_COMMON_H
#define TUSB_DWC2_COMMON_H

#include "common/tusb_common.h"
#include "dwc2_type.h"

#if CFG_TUD_ENABLED
#include "device/dcd.h"
#endif

#if CFG_TUH_ENABLED
#include "host/hcd.h"
#endif

/* Following symbols must be defined by port header
  - _dwc2_controller[]: array of controllers
  - DWC2_EP_MAX: largest EP counts of all controllers
  - dwc2_clock_init(): clock init call before
  - dwc2_phy_init/dwc2_phy_update: phy init called before and after core reset
  - dwc2_phy_deinit(dwc2, hs_phy_type): phy deinit to disable PHY power, only deinit the phy used by core
  - dwc2_dcd_int_enable/dwc2_dcd_int_disable
  - dwc2_remote_wakeup_delay
*/

#if defined(TUP_USBIP_DWC2_STM32)
  #include "dwc2_stm32.h"
#elif defined(TUP_USBIP_DWC2_ESP32)
  #include "dwc2_esp32.h"
#elif TU_CHECK_MCU(OPT_MCU_GD32VF103)
  #include "dwc2_gd32.h"
#elif TU_CHECK_MCU(OPT_MCU_BCM2711, OPT_MCU_BCM2835, OPT_MCU_BCM2837)
  #include "dwc2_bcm.h"
#elif TU_CHECK_MCU(OPT_MCU_EFM32GG)
  #include "dwc2_efm32.h"
#elif TU_CHECK_MCU(OPT_MCU_XMC4000)
  #include "dwc2_xmc.h"
#elif defined(TUP_USBIP_DWC2_AT32)
  #include "dwc2_at32.h"
#elif defined(TUP_USBIP_DWC2_NRF)
  #include "dwc2_nrf.h"
#else
  #error "Unsupported MCUs"
#endif

enum {
  DWC2_CONTROLLER_COUNT = TU_ARRAY_SIZE(_dwc2_controller)
};

enum {
  OTG_INT_COMMON = 0 // GINTSTS_DISCINT | GINTSTS_CONIDSTSCHNG
};

//--------------------------------------------------------------------+
// Core/Controller
//--------------------------------------------------------------------+
TU_ATTR_ALWAYS_INLINE static inline dwc2_regs_t* DWC2_REG(uint8_t rhport) {
  if (rhport >= DWC2_CONTROLLER_COUNT) {
    // user mis-configured, ignore and use first controller
    rhport = 0;
  }
  return (dwc2_regs_t*)_dwc2_controller[rhport].reg_base;
}

//--------------------------------------------------------------------+
// eSPL patch 0001: bounded register waits (no endless loop on a missing PHY clock or a stuck core)
// Every wait for a hardware bit is limited to about DWC2_WAIT_MS milliseconds, counted in loop turns
// (the ISR context may have no running tick). On timeout the wait returns false, dwc2_wait_timeouts is
// incremented, dwc2_wait_last_site records which wait expired (DWC2_WAIT_SITE_*) and the weak hook
// dcd_dwc2_timeout_cb() is called (in the interrupt when the wait ran there).
//--------------------------------------------------------------------+
#ifndef DWC2_WAIT_MS
  // The bits below set within a few PHY / AHB clocks (microseconds); 10 ms is about 1000 times that.
  #define DWC2_WAIT_MS 10u
#endif
#ifndef DWC2_RXFLVL_MAX_POPS
  // Upper bound of RX status pops in one interrupt (an FS RX FIFO of 1.25 KB holds at most 320 words).
  #define DWC2_RXFLVL_MAX_POPS 512u
#endif

enum {
  DWC2_WAIT_SITE_AHBIDL_PRE = 1,  // reset_core: AHB idle before the reset
  DWC2_WAIT_SITE_CSRST = 2,       // reset_core: CSRST self-clear (core < 4.20a)
  DWC2_WAIT_SITE_CSRST_DONE = 3,  // reset_core: CSRST_DONE (core >= 4.20a)
  DWC2_WAIT_SITE_AHBIDL_POST = 4, // reset_core: AHB idle after the reset
  DWC2_WAIT_SITE_TXFFLSH = 5,     // dfifo_flush_tx
  DWC2_WAIT_SITE_RXFFLSH = 6,     // dfifo_flush_rx
  DWC2_WAIT_SITE_INEPNE = 7,      // edpt_disable IN: NAK effective
  DWC2_WAIT_SITE_IN_EPDISD = 8,   // edpt_disable IN: endpoint disabled
  DWC2_WAIT_SITE_BOUTNAKEFF = 9,  // edpt_disable OUT: global OUT NAK effective
  DWC2_WAIT_SITE_OUT_EPDISD = 10, // edpt_disable OUT: endpoint disabled
  DWC2_WAIT_SITE_RXFLVL = 11      // dcd_int_handler: RX FIFO not empty after DWC2_RXFLVL_MAX_POPS pops
};

extern volatile uint32_t dwc2_wait_timeouts;
extern volatile uint8_t dwc2_wait_last_site;
void dwc2_wait_timeout(uint8_t site);
void dcd_dwc2_timeout_cb(uint8_t site); // weak default in dwc2_common.c

// eSPL patch 0005 (CCL-2 KSM-17): OUT bytes dropped because the endpoint stream FIFO was full (interrupt context)
extern volatile uint32_t dwc2_rx_dropped_bytes;
void dwc2_rx_drop(uint8_t epnum, uint16_t bytes);
void dcd_dwc2_rx_drop_cb(uint8_t epnum, uint16_t bytes); // weak default in dwc2_common.c

// eSPL patch 0011 (CCL-2 KSM-13): IN endpoint timeout conditions (DIEPINT.TOC; interrupt context)
extern volatile uint32_t dwc2_in_timeouts;
void dwc2_in_timeout(uint8_t epnum);
void dcd_dwc2_in_timeout_cb(uint8_t epnum); // weak default in dwc2_common.c

// eSPL patch 0005 (CCL-2 KSM-36): defined write-1-to-clear bits of GINTSTS / GOTGINT
#define DWC2_GINTSTS_W1C_ALL (GINTSTS_MMIS | GINTSTS_SOF | GINTSTS_ESUSP | GINTSTS_USBSUSP | GINTSTS_USBRST | \
                              GINTSTS_ENUMDNE | GINTSTS_ISOODRP | GINTSTS_EOPF | GINTSTS_IISOIXFR | \
                              GINTSTS_PXFR_INCOMPISOOUT | GINTSTS_DATAFSUSP | GINTSTS_RSTDET | GINTSTS_LPMINT | \
                              GINTSTS_CONIDSTSCHNG | GINTSTS_DISCINT | GINTSTS_SRQINT | GINTSTS_WKUINT)
#define DWC2_GOTGINT_W1C_ALL (GOTGINT_SEDET | GOTGINT_SRSSCHG | GOTGINT_HNSSCHG | GOTGINT_HNGDET | GOTGINT_ADTOCHG | \
                              GOTGINT_DBCDNE | GOTGINT_IDCHNG)

TU_ATTR_ALWAYS_INLINE static inline uint32_t dwc2_wait_limit(void) {
  // at least 4 core clocks per turn (volatile AHB read + compare + branch)
  uint32_t n = (SystemCoreClock / 4000u) * DWC2_WAIT_MS;
  return (n < 1000u) ? 1000u : n;
}

// true when (*reg & mask) == want before the limit, else false (timeout recorded)
TU_ATTR_ALWAYS_INLINE static inline bool dwc2_wait_bits(volatile uint32_t const* reg, uint32_t mask, uint32_t want, uint8_t site) {
  uint32_t n = dwc2_wait_limit();
  while ((*reg & mask) != want) {
    if (n == 0u) {
      dwc2_wait_timeout(site);
      return false;
    }
    n--;
  }
  return true;
}

// check if highspeed phy should be used
bool dwc2_core_is_highspeed_phy(dwc2_regs_t* dwc2, bool prefer_hs_phy);
bool dwc2_core_init(uint8_t rhport, bool is_hs_phy, bool is_dma);
void dwc2_core_deinit(uint8_t rhport);
void dwc2_core_handle_common_irq(uint8_t rhport, bool in_isr);

//--------------------------------------------------------------------+
// DFIFO
//--------------------------------------------------------------------+
TU_ATTR_ALWAYS_INLINE static inline bool dfifo_flush_tx(dwc2_regs_t* dwc2, uint8_t fnum) {
  // flush TX fifo and wait for it cleared (eSPL patch 0001: bounded, false on timeout)
  dwc2->grstctl = GRSTCTL_TXFFLSH | (fnum << GRSTCTL_TXFNUM_Pos);
  return dwc2_wait_bits(&dwc2->grstctl, GRSTCTL_TXFFLSH_Msk, 0, DWC2_WAIT_SITE_TXFFLSH);
}

TU_ATTR_ALWAYS_INLINE static inline bool dfifo_flush_rx(dwc2_regs_t* dwc2) {
  // flush RX fifo and wait for it cleared (eSPL patch 0001: bounded, false on timeout)
  dwc2->grstctl = GRSTCTL_RXFFLSH;
  return dwc2_wait_bits(&dwc2->grstctl, GRSTCTL_RXFFLSH_Msk, 0, DWC2_WAIT_SITE_RXFFLSH);
}

void dfifo_read_packet(dwc2_regs_t* dwc2, uint8_t* dst, uint16_t len);
void dfifo_write_packet(dwc2_regs_t* dwc2, uint8_t fifo_num, uint8_t const* src, uint16_t len);

//--------------------------------------------------------------------+
// DMA
//--------------------------------------------------------------------+

#endif
