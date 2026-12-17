/* TinyUSB device controller driver (DCD) for the Nuvoton M460 HSUSBD (USB 2.0 high-speed device, 0x4001_9000).
 *
 * eSPL own driver: the TinyUSB 0.21.0-espl fork has no Nuvoton portable, the fork is not patched. CFG_TUSB_MCU is
 * OPT_MCU_NUC505 (usb_port_config.h): the NUC505 USBD20 is the same controller, and that MCU selection only sets
 * TUP_DCD_ENDPOINT_MAX 12 and TUP_RHPORT_HIGHSPEED 1 in tusb_mcu.h. Source of every register rule: M463/M467 TRM
 * Rev 1.03, chapter 6.34 (HSUSBD); the vendor sample SampleCode/StdDriver/HSUSBD_VCOM_SerialEmulator for the order
 * of the control endpoint steps. Contract and test list: eSPL/USB/port/m460/DCD_CONTRACT_M460.md (U-nn rows).
 *
 * Model: bulk and interrupt endpoints in auto-validate mode, a buffer of one packet (buffer size = max packet size)
 * except bulk IN (DCD_M460_IN_BUF_PKTS packets, default 6, U-14) and, opt-in, bulk OUT (DCD_M460_OUT_BUF_PKTS, default 1,
 * U-15). Data packets move by the controller DMA (DCD_M460_DMA 1, default; the single DMA channel is shared round robin,
 * U-12): one packet per operation, whole packets of a bulk IN transfer in one operation (U-14), the word-aligned buffer
 * data of a multi-packet bulk OUT in one operation (U-15, U-20). EP0, zero length packets, buffers that are not word
 * aligned and OUT data that is not word aligned in a multi-packet buffer use programmed I/O. Isochronous endpoints are
 * not supported (open returns false). Every wait is bounded; there is no recovery: an error is counted and reported, the
 * step is left unfinished. */
#include "tusb_option.h"

#if CFG_TUD_ENABLED && defined(USB_PORT_M460_HSUSBD) && (USB_PORT_M460_HSUSBD == 1)

#include <string.h>
#include "device/dcd.h"
#include "usb_port.h" /* usb_port_controller_reset (U-08) */

#ifndef DCD_M460_HOST_TEST
#include "NuMicro.h"
#define DCD_HSUSBD HSUSBD
#define DCD_FIFO_W32(reg, v) ((reg) = (v))
#define DCD_FIFO_W8(reg, v) ((reg) = (v))
#define DCD_FIFO_R8(reg) (reg)
#define DCD_FIFO_R32(reg) (reg)
#define DCD_SETUP_R(reg) (reg)
#define DCD_SETUP_PENDING() ((DCD_HSUSBD->CEPINTSTS & U_CEP_SETUPPK) != 0U)
#define DCD_IRQ_ENABLE() NVIC_EnableIRQ(USBD20_IRQn)
#define DCD_IRQ_DISABLE() NVIC_DisableIRQ(USBD20_IRQn)
#define DCD_IRQ_IS_ENABLED() (NVIC_GetEnableIRQ(USBD20_IRQn) != 0U)
#endif
#ifndef DCD_EP_DATCNT
#define DCD_EP_DATCNT(slot) (DCD_HSUSBD->EP[(slot)].EPDATCNT & 0xFFFFU) /* host test: hook for a packet sent at this read (U-30) */
#endif
#ifndef DCD_CEP_DATCNT
#define DCD_CEP_DATCNT() (DCD_HSUSBD->CEPDATCNT & 0xFFFFU) /* host test: hook for a packet completing at this read (U-28) */
#endif

/* ---- Register bits (TRM 6.34.7; same values as the BSP hsusbd_reg.h masks, private names so the driver states
 * exactly which bits it writes) ---- */
#define U_GINT_USB (1UL << 0)
#define U_GINT_CEP (1UL << 1)
#define U_GINT_EP0 (1UL << 2) /* EPA; EPA..EPL are bits 2..13 */

#define U_BUS_SOF (1UL << 0)
#define U_BUS_RST (1UL << 1)
#define U_BUS_RESUME (1UL << 2)
#define U_BUS_SUSPEND (1UL << 3)
#define U_BUS_DMADONE (1UL << 5)
#define U_BUS_VBUSDET (1UL << 8)

/* DMACTL (U-12): DMARD 1 = memory -> endpoint buffer (IN), SVINEP selects the IN endpoint of EPNUM */
#define U_DMA_RD (1UL << 4)
#define U_DMA_EN (1UL << 5)
#define U_DMA_RST (1UL << 7)
#define U_DMA_SVINEP (1UL << 8)
#define U_DMA_NONE 0xFFU

#define U_OPER_RESUMEEN (1UL << 0)
#define U_OPER_HISPDEN (1UL << 1)
#define U_OPER_CURSPD (1UL << 2)

#define U_PHY_DPPUEN (1UL << 8)
#define U_PHY_PHYEN (1UL << 9)
#define U_PHY_PHYCLKSTB (1UL << 27)
#define U_PHY_VBUSDET (1UL << 31)

/* CEPCTL (U-03): NAKCLR (bit 0) and STALLEN (bit 1) are updated only when data[1:0] is 00 or 10. A write with
 * data[1:0] = 01 changes FLUSH / ZEROLEN only and leaves the status stage NAK and the stall as they are. */
#define U_CEPCTL_RELEASE 0x0UL   /* NAKCLR = 0: the status stage is answered */
#define U_CEPCTL_STALL 0x2UL     /* STALLEN = 1 with NAKCLR = 0 (TRM: both in one write) */
#define U_CEPCTL_ZLP_KEEP 0x5UL  /* ZEROLEN, data[1:0] = 01: status NAK kept */
#define U_CEPCTL_FLUSH_KEEP 0x9UL /* FLUSH, data[1:0] = 01: status NAK kept */

#define U_CEP_SETUPPK (1UL << 1)
#define U_CEP_OUTTK (1UL << 2)
#define U_CEP_INTK (1UL << 3)
#define U_CEP_TXPK (1UL << 5)
#define U_CEP_RXPK (1UL << 6)
#define U_CEP_STSDONE (1UL << 10)
#define U_CEP_ALL 0x1FFFUL

#define U_EP_TXPK (1UL << 3)
#define U_EP_RXPK (1UL << 4)
#define U_EP_SHORTRX (1UL << 12)
#define U_EP_ALL 0x1FFFUL

/* EPRSPCTL (U-05): TOGGLE (bit 3) reads the data toggle; a written 1 clears it when it is 1. A read-modify-write
 * that copies bit 3 would reset the toggle, so every read-modify-write keeps only MODE and HALT. */
#define U_RSP_FLUSH (1UL << 0)
#define U_RSP_MODE_MASK (3UL << 1)
#define U_RSP_TOGGLE (1UL << 3)
#define U_RSP_HALT (1UL << 4)
#define U_RSP_ZEROLEN (1UL << 5)
#define U_RSP_SHORTTXEN (1UL << 6)
#define U_RSP_KEEP (U_RSP_MODE_MASK | U_RSP_HALT)

#define U_CFG_EN (1UL << 0)
#define U_CFG_BULK (1UL << 1)
#define U_CFG_INT (2UL << 1)
#define U_CFG_IN (1UL << 3)
#define U_CFG_NUM_POS 4U

#define U_HW_EPS 12U                /* EPA..EPL */
#define U_RAM_BYTES 4096U           /* TRM 6.34.2: 4096 bytes endpoint buffer RAM */
#define U_CEP_BUF_BYTES 64U         /* control endpoint buffer at RAM offset 0 */
#define U_EP0_MPS 64U

#ifndef DCD_M460_PHY_POLLS
#define DCD_M460_PHY_POLLS 100000UL /* PHYCLKSTB wait bound (U-02) */
#endif
#ifndef DCD_M460_DMA
#define DCD_M460_DMA 1 /* 1: bulk / interrupt data packets by the controller DMA (U-12); 0: programmed I/O only */
#endif
/* U-14 (default on with DMA): a bulk IN endpoint gets a buffer of DCD_M460_IN_BUF_PKTS packets and one DMA operation
 * per IN transfer of whole packets (DMACNT up to 0xFFFFF, TRM DMACNT); the controller validates every full packet in
 * auto-validate mode while the DMA keeps filling the buffer. The transfer is reported complete when the buffer is empty
 * after DMADONE (U-27, ERR_CL_M46X_209; before, at DMADONE with packets still queued); a short tail or a ZLP waits until
 * the buffer is empty (EPDATCNT 0) and then goes out as a single packet. Board 2026-12-06: IN 13.8 -> 41.6 MiB/s with 6 packets. */
#ifndef DCD_M460_IN_MULTI
#define DCD_M460_IN_MULTI DCD_M460_DMA
#endif
/* bulk IN buffer size in packets (EPBUFST / EPBUFEND). 6: largest that fits the 4096 byte RAM next to EP0 (64) and one
 * bulk OUT (512) at high speed. If the RAM left is too small the endpoint gets one packet and multi-packet DMA off
 * (counted in dcd_m460_in_buf_small): set a smaller value when the configuration has more endpoints. */
#ifndef DCD_M460_IN_BUF_PKTS
#define DCD_M460_IN_BUF_PKTS 6U
#endif
#if (DCD_M460_IN_BUF_PKTS < 1U) || (DCD_M460_IN_BUF_PKTS > 63U)
#error "DCD_M460_IN_BUF_PKTS must be 1 .. 63"
#endif
/* U-19: bulk IN endpoints that may get the multi-packet buffer, bit n = endpoint number n (default: all). The endpoints
 * are opened in the order of the configuration descriptor and the first one takes the buffer RAM: in a configuration with
 * more than one bulk IN (composite device) the endpoints behind it may not fit any more and the configuration fails
 * (board 2026-12-07, CDC + MSC + HID + vendor: the CDC bulk IN took 6 packets, the MSC bulk OUT was refused, Windows code
 * 10; counted in dcd_m460_open_refused). Such a configuration names the one fast endpoint here, e.g. (1U << 1). */
#ifndef DCD_M460_IN_MULTI_EPS
#define DCD_M460_IN_MULTI_EPS 0xFFFEU
#endif
/* U-15: bulk OUT buffer size in packets (default 1). With more than one packet the controller accepts the next packets
 * while the DMA empties the buffer (board: OUT 15.4 -> 19.4 MiB/s with 2 packets and 512-byte transfers, 26.4 MiB/s with
 * 16 KB transfers), but it also appends packets after a short packet and EPxDATCNT gives only the sum: packet
 * boundaries are lost (a short packet ends the transfer only when it is the last data in the buffer). Only for bulk OUT
 * endpoints that carry a byte stream (vendor stream, CDC data); not for MSC or other framed protocols. A request
 * buffer that is not word aligned is read byte by byte (PIO; the buffer read position is not known, fifo_read), so keep
 * request buffers word aligned for speed. Tail rule: the DMA takes only word-aligned buffer data (read position and
 * count multiples of 4); after a short packet whose length is not a multiple of 4 the data is read byte by byte until
 * the buffer has been seen empty (board 2026-12-07: the DMA corrupted the data next to that junction; Nuvoton FAE: byte
 * accesses for non-word-aligned lengths). A bulk OUT endpoint opened before the bulk IN takes RAM from it: the bulk IN
 * gets the packets that still fit (U-14). */
#ifndef DCD_M460_OUT_BUF_PKTS
#define DCD_M460_OUT_BUF_PKTS 1U
#endif
#if (DCD_M460_OUT_BUF_PKTS < 1U) || (DCD_M460_OUT_BUF_PKTS > 63U)
#error "DCD_M460_OUT_BUF_PKTS must be 1 .. 63"
#endif
/* U-25: bulk OUT endpoints that may get the multi-packet buffer, bit n = endpoint number n (default: all, as U-19 for IN).
 * A composite device with an MSC or other framed bulk OUT names only its byte stream endpoint here: a multi-packet buffer
 * loses the packet boundaries (U-15). An endpoint in the mask that gets one packet because the RAM left is too small is
 * counted in dcd_m460_out_buf_small. */
#ifndef DCD_M460_OUT_MULTI_EPS
#define DCD_M460_OUT_MULTI_EPS 0xFFFEU
#endif
#if DCD_M460_IN_MULTI && !DCD_M460_DMA
#error "DCD_M460_IN_MULTI needs DCD_M460_DMA"
#endif
/* e->last of an IN endpoint waiting for an empty buffer (a ZLP in flight also has last 0, so 0 cannot mark it) */
#define U_IN_WAIT 0xFFFFU
/* e->last of a multi-packet IN transfer whose data is all in the buffer: complete when the buffer is empty (U-27). Not a
 * packet length: a multi-packet DMA operation moves a multiple of mps (8..512 bytes for bulk), 0xFFFE is none. */
#define U_IN_DRAIN 0xFFFEU
#ifndef DCD_M460_VBUS_SENSE
#define DCD_M460_VBUS_SENSE 1 /* 1: pull-up only while VBUSDET = 1 (U-08); 0: board without HSUSB_VBUS sense (U-23) */
#endif

#if CFG_TUD_ENDPOINT0_SIZE != 64
#error "DCD M460: CFG_TUD_ENDPOINT0_SIZE must be 64 (control endpoint buffer and EP0 max packet size)"
#endif

typedef struct
{
    uint8_t *buf;
    uint16_t total;
    uint16_t done;
    uint16_t last; /* bytes of the packet in flight (IN) or in the DMA (OUT) */
    uint16_t mps;
    uint8_t addr;  /* endpoint address, 0 = slot free */
    uint8_t busy;
    uint8_t multi; /* bulk IN with a buffer of more than one packet: whole packets in one DMA operation (U-14) */
    uint8_t omulti; /* bulk OUT with a buffer of more than one packet: packet boundaries are not kept (U-15) */
    uint8_t opos;   /* omulti: buffer read position modulo 4, U_OPOS_UNKNOWN: not known (U-15 tail rule) */
} dcd_m460_ep_t;

typedef enum
{
    EP0_IDLE = 0,
    EP0_DATA_IN,   /* waiting for an IN token (INTK) or the data packet ACK (TXPK) */
    EP0_DATA_OUT,  /* waiting for the data packet (RXPK) */
    EP0_STATUS     /* status stage released, waiting for STSDONE */
} dcd_m460_ep0_stage_t;

static dcd_m460_ep_t s_ep[U_HW_EPS];
static uint16_t s_ram_next;
static uint8_t s_want_connect;
static uint8_t s_ctl_reset; /* 1: dcd_disconnect reset the controller, dcd_connect initializes it again (U-08) */
static uint8_t s_speed_hs;  /* dcd_init speed request: 1 high speed (U-07) */
#define U_OPOS_UNKNOWN 4U /* omulti read position not known: byte reads until the buffer was seen empty (U-15) */
static uint8_t s_sof_on;

static uint8_t *s_ep0_buf;
static uint16_t s_ep0_total;
static uint16_t s_ep0_last;
static uint8_t s_ep0_stage;
static uint8_t s_ep0_status_dir; /* endpoint address of the pending status stage: 0x00 or 0x80 */
static uint8_t s_ep0_data_in;    /* setup: device-to-host with wLength > 0 */
static uint8_t s_addr_pending;
static uint8_t s_addr;
#if DCD_M460_DMA
static uint8_t s_dma_slot = U_DMA_NONE; /* slot served by the running DMA operation */
static uint16_t s_dma_wait;             /* one bit per slot: a packet waits for the DMA channel */
static uint8_t *s_dma_ptr;              /* memory address of the running operation (DMAADDR is 32 bits) */
#endif

/* Diagnostics (no recovery, only counted): received bytes beyond the buffer, xfer requests that were refused. */
volatile uint32_t dcd_m460_overrun_bytes;
volatile uint32_t dcd_m460_refused;
volatile uint32_t dcd_m460_phy_timeouts;
volatile uint32_t dcd_m460_recon_errors; /* controller reset or re-init failures in dcd_disconnect / dcd_connect (U-08) */
volatile uint32_t dcd_m460_dma_ops; /* DMA operations started */
volatile uint32_t dcd_m460_dma_pio; /* data packets that took programmed I/O although DMA is on (alignment, overrun) */
volatile uint32_t dcd_m460_in_buf_small; /* bulk IN endpoints opened with fewer than DCD_M460_IN_BUF_PKTS packets (RAM) */
volatile uint32_t dcd_m460_in_room_wait; /* U-30: multi-packet IN waited for buffer room instead of holding the DMA */
volatile uint32_t dcd_m460_open_refused; /* endpoint opens refused: no slot or no buffer RAM left (U-19) */
volatile uint32_t dcd_m460_out_buf_small; /* bulk OUT endpoints in the mask opened with one packet (RAM, U-25) */
volatile uint32_t dcd_m460_setup_torn; /* setup packets read while the next one arrived, not reported (U-22) */
volatile uint32_t dcd_m460_ep0_stall_flush; /* OUT packets that completed while EP0 was stalled, flushed again (U-16) */
volatile uint32_t dcd_m460_ep0_rxpk_lost; /* EP0 OUT data packets found in the buffer without RXPK, read (U-28) */

#ifndef DCD_M460_CEP_TRACE
#define DCD_M460_CEP_TRACE 0 /* 1: ring of the last 16 control endpoint events (board diagnosis, read by the debugger) */
#endif
#if DCD_M460_CEP_TRACE
/* tag: 1 DATA_OUT read, 2 IDLE flush (U-16), 3 EP0 stall, 4 fallback clear, 5 SETUPPK, 6 ep0_xfer OUT data armed,
 * 7 ep0_xfer status armed, 8 ep0_xfer IN data armed, 9 STSDONE, 10 handle_cep entry, 11 U-28 read. Register values
 * before the driver's write. A setup packet that arrives in the OUT data stage, or the first U-28 read, stops the ring
 * (dcd_m460_cep_tr_stop): the entries before it show how the data packet was lost. */
typedef struct
{
    uint8_t tag;
    uint8_t stage;
    uint16_t rxcnt;
    uint16_t datcnt;
    uint16_t inten;
    uint32_t intsts;
    uint32_t cyc;
} dcd_m460_cep_tr_t;
volatile dcd_m460_cep_tr_t dcd_m460_cep_tr[32];
volatile uint32_t dcd_m460_cep_tr_n;
volatile uint32_t dcd_m460_cep_tr_stop;
static void cep_tr(uint8_t tag)
{
    uint32_t k = dcd_m460_cep_tr_n & 31U;

    if (dcd_m460_cep_tr_stop != 0U)
    {
        return;
    }

    dcd_m460_cep_tr[k].tag = tag;
    dcd_m460_cep_tr[k].stage = s_ep0_stage;
    dcd_m460_cep_tr[k].rxcnt = (uint16_t)(DCD_HSUSBD->CEPRXCNT & 0xFFFFU);
    dcd_m460_cep_tr[k].datcnt = (uint16_t)(DCD_HSUSBD->CEPDATCNT & 0xFFFFU);
    dcd_m460_cep_tr[k].inten = (uint16_t)DCD_HSUSBD->CEPINTEN;
    dcd_m460_cep_tr[k].intsts = DCD_HSUSBD->CEPINTSTS;
    dcd_m460_cep_tr[k].cyc = DWT->CYCCNT;
    dcd_m460_cep_tr_n++;
    if (((tag == 5U) && (s_ep0_stage == EP0_DATA_OUT)) || (tag == 11U))
    {
        dcd_m460_cep_tr_stop = 1U;
    }
}
#define CEP_TR(t) cep_tr(t)
#else
#define CEP_TR(t) ((void)0)
#endif

/* Task context guard (ERR_CL_M46X_155, U-13). TinyUSB calls dcd_edpt_open / xfer / stall / clear_stall / close_all,
 * dcd_set_address, dcd_connect and the other controller calls from tud_task with the USB interrupt enabled. They
 * write registers by read-modify-write (GINTEN, EPRSPCTL, PHYCTL) and state (s_ep[], EP0 stage, DMA queue) that the
 * interrupt handler writes too; an interrupt between the read and the write lost the handler's update (example: a bus
 * reset between the GINTEN read and write of dcd_edpt_open re-enabled an endpoint interrupt that the reset had
 * disabled). Each such call runs with the USB interrupt line masked. Only this line is masked (NVIC), not PRIMASK: the
 * other interrupts (EMAC, timers) keep their latency. The previous enable state is restored, so the guard nests and is
 * also correct when the caller has already called dcd_int_disable (TinyUSB osal NO_SYS does that around its queue).
 * NVIC_DisableIRQ ends with DSB / ISB, so the handler cannot run after it returns. A compiler barrier on both sides keeps
 * the accesses to the shared variables inside the guard (armclang __builtin_arm_dsb is not documented as a compiler
 * memory barrier); the variables are therefore read fresh and need no volatile. */
#ifndef DCD_COMPILER_BARRIER
#define DCD_COMPILER_BARRIER() __asm volatile("" ::: "memory")
#endif

static uint32_t crit_enter(void)
{
    uint32_t was = DCD_IRQ_IS_ENABLED() ? 1U : 0U;

    DCD_IRQ_DISABLE();
    DCD_COMPILER_BARRIER();
    return was;
}

static void crit_exit(uint32_t was)
{
    DCD_COMPILER_BARRIER();
    if (was != 0U)
    {
        DCD_IRQ_ENABLE();
    }
}

static void ep0_reset(void)
{
    s_ep0_buf = NULL;
    s_ep0_total = 0U;
    s_ep0_last = 0U;
    s_ep0_stage = EP0_IDLE;
    s_ep0_status_dir = 0U;
}

static int ep_slot(uint8_t ep_addr)
{
    uint32_t i;

    for (i = 0U; i < U_HW_EPS; i++)
    {
        if ((s_ep[i].addr != 0U) && (s_ep[i].addr == ep_addr))
        {
            return (int)i;
        }
    }
    return -1;
}

#if DCD_M460_DMA
static void dma_hw_reset(void)
{
    /* vendor HSUSBD_ResetDMA order: count 0, state machine reset pulse */
    DCD_HSUSBD->DMACNT = 0U;
    DCD_HSUSBD->DMACTL = U_DMA_RST;
    DCD_HSUSBD->DMACTL = 0U;
    s_dma_slot = U_DMA_NONE;
}

static void dma_start(uint32_t slot)
{
    dcd_m460_ep_t *e = &s_ep[slot];
    uint32_t ctl = (uint32_t)tu_edpt_number(e->addr);

    if (tu_edpt_dir(e->addr) == TUSB_DIR_IN)
    {
        ctl |= U_DMA_RD | U_DMA_SVINEP;
    }
    s_dma_slot = (uint8_t)slot;
    s_dma_ptr = e->buf + e->done;
    /* vendor order (HSUSBD_SET_DMA_READ / WRITE, SET_DMA_ADDR, SET_DMA_LEN, ENABLE_DMA): direction first, enable last */
    DCD_HSUSBD->DMACTL = ctl;
    DCD_HSUSBD->DMAADDR = (uint32_t)(uintptr_t)s_dma_ptr;
    DCD_HSUSBD->DMACNT = e->last;
    DCD_HSUSBD->DMACTL = ctl | U_DMA_EN;
    dcd_m460_dma_ops++;
}

/* next waiting slot after the one just served (round robin: an IN and an OUT stream share the channel fairly) */
static void dma_next(uint32_t after)
{
    uint32_t k;

    /* the caller may have started an operation already (dma_done: a short IN tail into an emptied buffer, U-14); a second
     * dma_start would reprogram the running channel: both operations stop part way and the endpoints hang (board
     * 2026-12-07, CPU load 80 %: loop test stopped after a few KB) */
    if (s_dma_slot != U_DMA_NONE)
    {
        return;
    }
    for (k = 1U; k <= U_HW_EPS; k++)
    {
        uint32_t slot = (after + k) % U_HW_EPS;
        if ((s_dma_wait & (1UL << slot)) != 0U)
        {
            s_dma_wait = (uint16_t)(s_dma_wait & ~(1UL << slot));
            dma_start(slot);
            return;
        }
    }
}

static void dma_request(uint32_t slot)
{
    if (s_dma_slot == U_DMA_NONE)
    {
        dma_start(slot);
    }
    else
    {
        s_dma_wait = (uint16_t)(s_dma_wait | (1UL << slot));
    }
}

/* the endpoint is stalled or closed: its waiting packet is dropped; a running operation is stopped, the next one starts */
static void dma_drop(uint32_t slot)
{
    s_dma_wait = (uint16_t)(s_dma_wait & ~(1UL << slot));
    if (s_dma_slot == slot)
    {
        dma_hw_reset();
        dma_next(slot);
    }
}

static bool dma_usable(uint8_t const *p)
{
    return (((uintptr_t)p & 3U) == 0U); /* DMAADDR must be word aligned (TRM DMAADDR) */
}
#endif

static void ep_out_rx(uint32_t slot);

static void ep_close_all_hw(void)
{
    uint32_t i;

    for (i = 0U; i < U_HW_EPS; i++)
    {
        DCD_HSUSBD->EP[i].EPINTEN = 0U;
        DCD_HSUSBD->EP[i].EPCFG = 0U;
        DCD_HSUSBD->EP[i].EPRSPCTL = U_RSP_FLUSH;
        DCD_HSUSBD->EP[i].EPINTSTS = U_EP_ALL;
        s_ep[i].addr = 0U;
        s_ep[i].busy = 0U;
    }
    DCD_HSUSBD->GINTEN = U_GINT_USB | U_GINT_CEP;
    s_ram_next = U_CEP_BUF_BYTES;
#if DCD_M460_DMA
    s_dma_wait = 0U;
    dma_hw_reset();
#endif
}

static void bus_int_enable(void)
{
    uint32_t en = U_BUS_RST | U_BUS_RESUME | U_BUS_SUSPEND;

#if DCD_M460_VBUS_SENSE
    /* U-23: without VBUS sensing the VBUSDET input is not connected; its change interrupt would report a false unplug */
    en |= U_BUS_VBUSDET;
#endif
#if DCD_M460_DMA
    en |= U_BUS_DMADONE;
#endif
    if (s_sof_on != 0U)
    {
        en |= U_BUS_SOF;
    }
    DCD_HSUSBD->BUSINTEN = en;
}

/* Pull-up on D+ (DPPUEN): only when the stack asked for a connection and, with VBUS sensing, VBUS is present. */
static void pullup_update(void)
{
    uint32_t vbus = 1U;

#if DCD_M460_VBUS_SENSE
    vbus = ((DCD_HSUSBD->PHYCTL & U_PHY_VBUSDET) != 0U) ? 1U : 0U;
#endif
    if ((s_want_connect != 0U) && (vbus != 0U))
    {
        DCD_HSUSBD->PHYCTL |= U_PHY_DPPUEN;
    }
    else
    {
        DCD_HSUSBD->PHYCTL &= ~U_PHY_DPPUEN;
    }
}

/* ---- Controller API ---- */

/* controller start (dcd_init, and dcd_connect after a software disconnect): PHY clock, speed, buffers, interrupts,
 * pull-up (follows VBUS) */
static bool ctl_start(void)
{
    uint32_t n;

    /* U-02: PHY on, then a bounded wait for the PHY clock (vendor HSUSBD_Open waits without a usable bound in an ISR
     * context; here a timeout fails dcd_init, so tusb_init() returns false). */
    DCD_HSUSBD->PHYCTL |= U_PHY_PHYEN;
    for (n = 0U; n < DCD_M460_PHY_POLLS; n++)
    {
        if ((DCD_HSUSBD->PHYCTL & U_PHY_PHYCLKSTB) != 0U)
        {
            break;
        }
    }
    if (n == DCD_M460_PHY_POLLS)
    {
        dcd_m460_phy_timeouts++;
        return false;
    }

    /* U-07: HISPDEN 1 = chirp (high speed), 0 = stays full speed. */
    DCD_HSUSBD->OPER = (s_speed_hs != 0U) ? U_OPER_HISPDEN : 0U;
    DCD_HSUSBD->FADDR = 0U;
    DCD_HSUSBD->CEPBUFST = 0U;
    DCD_HSUSBD->CEPBUFEND = U_CEP_BUF_BYTES - 1U;
    ep_close_all_hw();
    ep0_reset();
    s_addr_pending = 0U;
    /* TinyUSB convention: the device is connected when dcd_init returns (dwc2 and the other ports call dcd_connect at
     * the end of dcd_init; the stack itself never calls it). With 0 here the D+ pull-up stayed off and the board was
     * never seen by the host unless the application called tud_connect() (found on the board, M467_UsbTest). The
     * pull-up still follows VBUS (pullup_update below, U-08). */
    s_want_connect = 1U;
    s_ctl_reset = 0U;
    DCD_HSUSBD->BUSINTSTS = U_BUS_SOF | U_BUS_RST | U_BUS_RESUME | U_BUS_SUSPEND | U_BUS_VBUSDET | U_BUS_DMADONE;
    DCD_HSUSBD->CEPINTSTS = U_CEP_ALL;
    DCD_HSUSBD->CEPINTEN = U_CEP_SETUPPK;
    bus_int_enable();
    pullup_update();
    return true;
}

bool dcd_init(uint8_t rhport, const tusb_rhport_init_t *rh_init)
{
    (void)rhport;
    s_speed_hs = ((rh_init != NULL) && (rh_init->speed == TUSB_SPEED_HIGH)) ? 1U : 0U;
    s_sof_on = 0U;
    return ctl_start();
}

void dcd_int_enable(uint8_t rhport)
{
    (void)rhport;
    DCD_IRQ_ENABLE();
}

void dcd_int_disable(uint8_t rhport)
{
    (void)rhport;
    DCD_IRQ_DISABLE();
}

/* U-06: the address is written to FADDR only after the status stage (STSDONE); the status IN is sent here because
 * usbd does not call tud_control_status for SET_ADDRESS. */
void dcd_set_address(uint8_t rhport, uint8_t dev_addr)
{
    uint32_t c = crit_enter();

    if (s_ctl_reset == 0U) /* U-24: a setup of the old connection, the bus reset of the new one sets address 0 */
    {
        s_addr = dev_addr;
        s_addr_pending = 1U;
        (void)dcd_edpt_xfer(rhport, TUSB_DIR_IN_MASK, NULL, 0U, false);
    }
    crit_exit(c);
}

/* RESUMEEN is self-clearing (TRM OPER[0]); usb_port_config.h keeps remote wakeup off until the board check (P5). */
void dcd_remote_wakeup(uint8_t rhport)
{
    uint32_t c = crit_enter();

    (void)rhport;
    if (s_ctl_reset == 0U) /* U-24 */
    {
        DCD_HSUSBD->OPER |= U_OPER_RESUMEEN;
    }
    crit_exit(c);
}

/* U-08: a high-speed host does not see the pull-up alone. dcd_disconnect releases the pull-up and resets the
 * controller (a pending transfer and the DMA are dropped; the host resets the bus on the new connection); until
 * dcd_connect the endpoint API does not start transfers. dcd_connect initializes the controller again (ctl_start). The
 * transceiver stays on: with SYS_USBPHY.HSUSBEN 0 an HSUSBD register access stalls the bus (board 2026-12-07). A
 * failure is counted in dcd_m460_recon_errors / dcd_m460_phy_timeouts; the pull-up then stays off. */
void dcd_connect(uint8_t rhport)
{
    uint32_t c = crit_enter();

    (void)rhport;
    if (s_ctl_reset != 0U)
    {
        if (!ctl_start())
        {
            dcd_m460_recon_errors++;
        }
    }
    else
    {
        s_want_connect = 1U;
        pullup_update();
    }
    crit_exit(c);
}

void dcd_disconnect(uint8_t rhport)
{
    uint32_t c = crit_enter();

    (void)rhport;
    s_want_connect = 0U;
    pullup_update();
    if (usb_port_controller_reset() == USB_PORT_OK)
    {
        uint32_t i;

        /* U-24: the reset also ended every transfer and the DMA operation; the driver state follows, so no later call
         * acts on a slot, an EP0 stage or a waiting DMA operation of the old connection (dma_drop -> dma_next would
         * start the waiting operation in the reset controller) */
        for (i = 0U; i < U_HW_EPS; i++)
        {
            s_ep[i].addr = 0U;
            s_ep[i].busy = 0U;
        }
        s_ram_next = U_CEP_BUF_BYTES;
#if DCD_M460_DMA
        s_dma_wait = 0U;
        s_dma_slot = U_DMA_NONE;
#endif
        ep0_reset();
        s_addr_pending = 0U;
        s_ctl_reset = 1U;
    }
    else
    {
        dcd_m460_recon_errors++;
    }
    crit_exit(c);
}

void dcd_sof_enable(uint8_t rhport, bool en)
{
    uint32_t c = crit_enter();

    (void)rhport;
    s_sof_on = en ? 1U : 0U;
    if (s_ctl_reset == 0U) /* U-24: ctl_start enables the bus interrupts by s_sof_on */
    {
        bus_int_enable();
    }
    crit_exit(c);
}

/* ---- Endpoint API ---- */

static bool edpt_open_locked(tusb_desc_endpoint_t const *desc_ep)
{
    uint8_t addr = desc_ep->bEndpointAddress;
    uint16_t mps = tu_edpt_packet_size(desc_ep);
    uint32_t type;
    uint32_t i;
    uint32_t slot = U_HW_EPS;
    uint32_t multi = 0U;
    uint32_t omulti = 0U;

    if (desc_ep->bmAttributes.xfer == TUSB_XFER_BULK)
    {
        type = U_CFG_BULK;
    }
    else if (desc_ep->bmAttributes.xfer == TUSB_XFER_INTERRUPT)
    {
        type = U_CFG_INT;
    }
    else
    {
        return false; /* isochronous (and control) not supported */
    }
    if ((tu_edpt_number(addr) == 0U) || (mps == 0U) || (mps > 1024U) || (ep_slot(addr) >= 0))
    {
        return false;
    }
    for (i = 0U; i < U_HW_EPS; i++)
    {
        if (s_ep[i].addr == 0U)
        {
            slot = i;
            break;
        }
    }
    /* U-04: buffer RAM 4096 bytes, CEP 0..63, endpoint buffers allocated upwards (word aligned). */
    {
        uint32_t size = ((uint32_t)mps + 3U) & ~3UL;
#if DCD_M460_IN_MULTI
        if ((DCD_M460_IN_BUF_PKTS > 1U) && (type == U_CFG_BULK) && (tu_edpt_dir(addr) == TUSB_DIR_IN) &&
            ((DCD_M460_IN_MULTI_EPS & (1UL << tu_edpt_number(addr))) != 0U) && (slot != U_HW_EPS) &&
            (((uint32_t)s_ram_next + size) <= U_RAM_BYTES))
        {
            /* as many packets as fit, at most DCD_M460_IN_BUF_PKTS */
            uint32_t pkts = (U_RAM_BYTES - (uint32_t)s_ram_next) / size;
            if (pkts >= DCD_M460_IN_BUF_PKTS)
            {
                pkts = DCD_M460_IN_BUF_PKTS;
            }
            else
            {
                dcd_m460_in_buf_small++;
            }
            size *= pkts;
            multi = (pkts > 1U) ? 1U : 0U;
        }
#endif
        if ((DCD_M460_OUT_BUF_PKTS > 1U) && (type == U_CFG_BULK) && (tu_edpt_dir(addr) == TUSB_DIR_OUT) &&
            ((DCD_M460_OUT_MULTI_EPS & (1UL << tu_edpt_number(addr))) != 0U) && (slot != U_HW_EPS) &&
            (((uint32_t)s_ram_next + size) <= U_RAM_BYTES))
        {
            /* one packet must fit: otherwise the open is refused below and only dcd_m460_open_refused counts (ERR_CL_M46X_210) */
            if (((uint32_t)s_ram_next + (size * DCD_M460_OUT_BUF_PKTS)) <= U_RAM_BYTES)
            {
                size *= DCD_M460_OUT_BUF_PKTS;
                omulti = 1U;
            }
            else
            {
                dcd_m460_out_buf_small++; /* U-25: one packet, boundaries kept */
            }
        }
        if ((slot == U_HW_EPS) || (((uint32_t)s_ram_next + size) > U_RAM_BYTES))
        {
            dcd_m460_open_refused++; /* U-19: the configuration does not fit (slots or buffer RAM) */
            return false;
        }
        DCD_HSUSBD->EP[slot].EPINTEN = 0U;
        DCD_HSUSBD->EP[slot].EPBUFST = s_ram_next;
        DCD_HSUSBD->EP[slot].EPBUFEND = (uint32_t)s_ram_next + size - 1U;
        s_ram_next = (uint16_t)(s_ram_next + size);
    }
    DCD_HSUSBD->EP[slot].EPMPS = mps;
    /* auto-validate mode (MODE 00), buffer flushed, toggle DATA0 (U-05) */
    DCD_HSUSBD->EP[slot].EPRSPCTL = U_RSP_FLUSH | U_RSP_TOGGLE;
    DCD_HSUSBD->EP[slot].EPCFG = type | ((tu_edpt_dir(addr) == TUSB_DIR_IN) ? U_CFG_IN : 0U) | U_CFG_EN |
                                 ((uint32_t)tu_edpt_number(addr) << U_CFG_NUM_POS);
    DCD_HSUSBD->EP[slot].EPINTSTS = U_EP_ALL;
    s_ep[slot].addr = addr;
    s_ep[slot].mps = mps;
    s_ep[slot].busy = 0U;
    s_ep[slot].multi = (uint8_t)multi;
    s_ep[slot].omulti = (uint8_t)omulti;
    s_ep[slot].opos = 0U;
    DCD_HSUSBD->GINTEN |= (U_GINT_EP0 << slot);
    return true;
}

bool dcd_edpt_open(uint8_t rhport, tusb_desc_endpoint_t const *desc_ep)
{
    uint32_t c = crit_enter();
    /* U-24: no endpoint is opened in the reset controller (the bus reset of the new connection closes all anyway) */
    bool ok = (s_ctl_reset != 0U) ? false : edpt_open_locked(desc_ep);

    (void)rhport;
    crit_exit(c);
    return ok;
}

void dcd_edpt_close_all(uint8_t rhport)
{
    uint32_t c = crit_enter();

    (void)rhport;
    if (s_ctl_reset == 0U) /* U-24: dcd_disconnect cleared the slots, ctl_start closes the endpoints in the controller */
    {
        ep_close_all_hw();
    }
    crit_exit(c);
}

bool dcd_edpt_iso_alloc(uint8_t rhport, uint8_t ep_addr, uint16_t largest_packet_size)
{
    (void)rhport;
    (void)ep_addr;
    (void)largest_packet_size;
    return false;
}

bool dcd_edpt_iso_activate(uint8_t rhport, tusb_desc_endpoint_t const *desc_ep)
{
    (void)rhport;
    (void)desc_ep;
    return false;
}

static void fifo_write(volatile uint32_t *word, volatile uint8_t *byte, uint8_t const *src, uint32_t n)
{
    uint32_t i = 0U;

    /* word writes push 4 bytes, little endian (vendor HSUSBD_CtrlIn); the tail is written byte by byte */
    while ((n - i) >= 4U)
    {
        uint32_t w = (uint32_t)src[i] | ((uint32_t)src[i + 1U] << 8) | ((uint32_t)src[i + 2U] << 16) |
                     ((uint32_t)src[i + 3U] << 24);
        DCD_FIFO_W32(*word, w);
        i += 4U;
    }
    while (i < n)
    {
        DCD_FIFO_W8(*byte, src[i]);
        i++;
    }
}

/* reads cnt bytes from the FIFO, stores at most room of them; the rest is drained and counted (U-09).
 * Word reads pop 4 bytes, little endian (mirror of the word write); a 512-byte packet takes 128 bus reads instead of 512
 * (board, M467_UsbTest: host-to-device bulk 3.29 -> 11.2 MiB/s). The tail and any overrun are read byte by byte.
 * words = 0: byte reads only. A word read is correct only while the buffer read position is word aligned (board
 * 2026-12-07: after 1..3 bytes left behind it returns bytes of the wrong lanes, byte reads and the DMA are right at any
 * position); see U-15 for when the position is not known. */
static uint32_t fifo_read(volatile uint32_t *word, volatile uint8_t *byte, uint8_t *dst, uint32_t cnt, uint32_t room,
                          uint32_t words)
{
    uint32_t i = 0U;
    uint32_t kept = (cnt < room) ? cnt : room;

    while ((words != 0U) && ((kept - i) >= 4U))
    {
        uint32_t w = DCD_FIFO_R32(*word);
        dst[i] = (uint8_t)w;
        dst[i + 1U] = (uint8_t)(w >> 8);
        dst[i + 2U] = (uint8_t)(w >> 16);
        dst[i + 3U] = (uint8_t)(w >> 24);
        i += 4U;
    }
    for (; i < cnt; i++)
    {
        uint8_t v = DCD_FIFO_R8(*byte);
        if (i < kept)
        {
            dst[i] = v;
        }
    }
    if (cnt > kept)
    {
        dcd_m460_overrun_bytes += cnt - kept;
    }
    return kept;
}

static void ep_in_packet(uint32_t slot)
{
    dcd_m460_ep_t *e = &s_ep[slot];
    uint32_t n = (uint32_t)e->total - e->done;
    uint32_t rsp = DCD_HSUSBD->EP[slot].EPRSPCTL & U_RSP_KEEP;

#if DCD_M460_IN_MULTI
    if ((e->multi != 0U) && ((n < e->mps) || !dma_usable(e->buf + e->done)) &&
        ((DCD_HSUSBD->EP[slot].EPDATCNT & 0xFFFFU) != 0U))
    {
        /* short packet / ZLP behind full packets still in the buffer: wait until it is empty (handle_ep).
         * U-18: the same for a packet written by programmed I/O (unaligned buffer). A multi-packet transfer is complete
         * when its DMA has filled the buffer, up to 6 packets may still be queued; a write into the full buffer
         * overflowed it (board 2026-12-07, UTT_RAW image: EPDATCNT 3584 with 3072 bytes of buffer, IN NAKed for ever).
         * The DMA waits for space itself, programmed I/O does not. */
        e->last = U_IN_WAIT;
        DCD_HSUSBD->EP[slot].EPINTEN = U_EP_TXPK;
        return;
    }
    if ((e->multi != 0U) && (n >= e->mps) && dma_usable(e->buf + e->done))
    {
        /* U-30: whole packets in one DMA operation, but only as many as the buffer has room for now. The DMA waits for
         * buffer space itself, and while it waits it holds the one DMA channel: an IN transfer the host does not read
         * (a source endpoint armed while the host only writes, Linux usbtest against a gadget zero source/sink) kept
         * every other endpoint from the DMA, bulk OUT NAKed for ever (board 2026-12-08, DMACTL 0x131 DMACNT 0x4000,
         * rx 0). TXPK is cleared before the count is read: a packet that goes out after the read raises it again. */
        uint32_t bsz = (DCD_HSUSBD->EP[slot].EPBUFEND - DCD_HSUSBD->EP[slot].EPBUFST) + 1U;
        uint32_t used;
        uint32_t room;

        DCD_HSUSBD->EP[slot].EPINTSTS = U_EP_TXPK;
        used = DCD_EP_DATCNT(slot);
        room = (bsz > used) ? (bsz - used) : 0U;
        room -= room % e->mps;
        if (room == 0U)
        {
            dcd_m460_in_room_wait++;
            e->last = U_IN_WAIT;
            DCD_HSUSBD->EP[slot].EPINTEN = U_EP_TXPK;
            return;
        }
        if (n > room)
        {
            n = room;
        }
        n -= n % e->mps; /* whole packets in one DMA operation */
    }
    else
#endif
    if (n > e->mps)
    {
        n = e->mps;
    }
    e->last = (uint16_t)n;
    DCD_HSUSBD->EP[slot].EPINTSTS = U_EP_TXPK;
    if (n == 0U)
    {
        DCD_HSUSBD->EP[slot].EPRSPCTL = rsp | U_RSP_ZEROLEN;
    }
#if DCD_M460_DMA
    else if (dma_usable(e->buf + e->done))
    {
        /* TXPK is enabled when the DMA has filled the buffer (dma_done) */
        DCD_HSUSBD->EP[slot].EPINTEN = 0U;
        dma_request(slot);
        return;
    }
#endif
    else
    {
#if DCD_M460_DMA
        dcd_m460_dma_pio++;
#endif
        fifo_write(&DCD_HSUSBD->EP[slot].EPDAT, &DCD_HSUSBD->EP[slot].EPDAT_BYTE, e->buf + e->done, n);
        if (n < e->mps)
        {
            /* auto-validate: a full packet is validated by the controller, a short one needs SHORTTXEN */
            DCD_HSUSBD->EP[slot].EPRSPCTL = rsp | U_RSP_SHORTTXEN;
        }
    }
    DCD_HSUSBD->EP[slot].EPINTEN = U_EP_TXPK;
}

/* EP0 OUT data stage: one packet of cnt bytes is in the control buffer. U-21 (U-17 for EP0): RXPK is cleared before the
 * read. The 64-byte control buffer holds one packet; the read empties it and the host may send the next data packet of a
 * longer OUT data stage at once. A clear after the read took that packet's RXPK: ep0_xfer leaves a latched RXPK for the
 * next chunk, there was none, the data stage waited for ever. */
static void ep0_out_read(uint32_t cnt)
{
    uint32_t kept;

    DCD_HSUSBD->CEPINTSTS = U_CEP_RXPK;
    kept = fifo_read(&DCD_HSUSBD->CEPDAT, &DCD_HSUSBD->CEPDAT_BYTE, s_ep0_buf, cnt, s_ep0_total, 1U);
    s_ep0_stage = EP0_IDLE;
    DCD_HSUSBD->CEPINTEN = U_CEP_SETUPPK;
    dcd_event_xfer_complete(0U, 0x00U, kept, XFER_RESULT_SUCCESS, true);
}

static bool ep0_xfer(uint8_t ep_addr, uint8_t *buffer, uint16_t total_bytes)
{
    uint8_t dir_in = (tu_edpt_dir(ep_addr) == TUSB_DIR_IN) ? 1U : 0U;
    uint8_t data_stage = (dir_in == s_ep0_data_in) ? 1U : 0U;

    /* data stage: at most one packet (usbd_control splits into CFG_TUD_ENDPOINT0_SIZE chunks) and a buffer for it (the
     * same contract as the other endpoints, edpt_xfer_locked); more or no buffer is a caller error */
    if ((data_stage != 0U) && ((total_bytes > U_EP0_MPS) || ((buffer == NULL) && (total_bytes != 0U))))
    {
        dcd_m460_refused++;
        return false;
    }
    if ((data_stage == 0U) || ((total_bytes == 0U) && (dir_in == 0U)))
    {
        /* status stage (zero length, opposite direction): NAKCLR = 0 lets the controller answer it (U-03) */
        if (total_bytes != 0U)
        {
            dcd_m460_refused++;
            return false;
        }
        CEP_TR(7U);
        s_ep0_stage = EP0_STATUS;
        s_ep0_status_dir = ep_addr;
        DCD_HSUSBD->CEPINTSTS = U_CEP_STSDONE;
        DCD_HSUSBD->CEPINTEN = U_CEP_SETUPPK | U_CEP_STSDONE;
        DCD_HSUSBD->CEPCTL = U_CEPCTL_RELEASE;
        return true;
    }
    s_ep0_buf = buffer;
    s_ep0_total = total_bytes;
    if (dir_in != 0U)
    {
        /* vendor order: data is written on the IN token (INTK), completion on the ACK (TXPK) */
        CEP_TR(8U);
        s_ep0_stage = EP0_DATA_IN;
        DCD_HSUSBD->CEPINTSTS = U_CEP_INTK | U_CEP_TXPK;
        DCD_HSUSBD->CEPINTEN = U_CEP_SETUPPK | U_CEP_INTK;
    }
    else
    {
        uint32_t cnt;

        /* RXPK is not cleared here: the data packet may already be in the buffer (it follows the setup at once) */
        CEP_TR(6U);
        s_ep0_stage = EP0_DATA_OUT;
        DCD_HSUSBD->CEPINTEN = U_CEP_SETUPPK | U_CEP_RXPK;
        /* U-28 (ERR_CL_M46X_211, board 2026-12-08): a data packet whose reception starts while SETUPPK is still set (the
         * interrupt was late at the setup packet) is stored, but the controller raises no RXPK for it; waiting for the
         * flag hangs the data stage. Data in the buffer without RXPK is that packet: read here (the USB interrupt is
         * masked, U-13) and counted. Order: RXPK, then the count, then RXPK again: a packet that completes between the
         * reads raises its flag with the count and is left to the interrupt. A pending setup packet ends this transfer:
         * nothing is read (the setup branch keeps the buffer). */
        if ((DCD_HSUSBD->CEPINTSTS & U_CEP_RXPK) == 0U)
        {
            cnt = DCD_CEP_DATCNT();
            if ((cnt != 0U) && ((DCD_HSUSBD->CEPINTSTS & (U_CEP_RXPK | U_CEP_SETUPPK)) == 0U))
            {
                CEP_TR(11U);
                dcd_m460_ep0_rxpk_lost++;
                ep0_out_read(cnt);
            }
        }
    }
    return true;
}

static bool edpt_xfer_locked(uint8_t ep_addr, uint8_t *buffer, uint16_t total_bytes)
{
    int slot;

    if (tu_edpt_number(ep_addr) == 0U)
    {
        return ep0_xfer(ep_addr, buffer, total_bytes);
    }
    slot = ep_slot(ep_addr);
    if ((slot < 0) || (s_ep[slot].busy != 0U) || ((buffer == NULL) && (total_bytes != 0U)))
    {
        dcd_m460_refused++;
        return false;
    }
    s_ep[slot].buf = buffer;
    s_ep[slot].total = total_bytes;
    s_ep[slot].done = 0U;
    s_ep[slot].busy = 1U;
    if (tu_edpt_dir(ep_addr) == TUSB_DIR_IN)
    {
        ep_in_packet((uint32_t)slot);
    }
    else
    {
        /* RXPK / SHORTRX are not cleared: a packet received before the request is read now (latched flags) */
        DCD_HSUSBD->EP[slot].EPINTEN = U_EP_RXPK | U_EP_SHORTRX;
        /* U-15: data left in the buffer by the previous request (flags cleared). U-32: also with a one-packet buffer. A
         * zero-length packet leaves the count 0; ep_out_rx reads that count, then clears RXPK / SHORTRX. A packet the host
         * sends between the two (the buffer is empty) loses its RXPK to that clear: its data stayed in the buffer with no
         * flag and the next request waited for ever (board 2026-12-09, UTT_RAW image, multi-packet writes ended by a
         * ZLP: loop stopped after 18..57 MB, OUT EPDATCNT 512 with RXPK / SHORTRX clear, about one run in five). The
         * data is found here, when the class arms the next request after the ZLP. */
        if (DCD_EP_DATCNT(slot) != 0U)
        {
            ep_out_rx((uint32_t)slot);
        }
    }
    return true;
}

bool dcd_edpt_xfer(uint8_t rhport, uint8_t ep_addr, uint8_t *buffer, uint16_t total_bytes, bool is_isr)
{
    uint32_t c = crit_enter();
    /* U-08: after a software disconnect the controller is in reset until dcd_connect: the transfer is accepted and
     * dropped by the bus reset of the new connection */
    bool ok = (s_ctl_reset != 0U) ? true : edpt_xfer_locked(ep_addr, buffer, total_bytes);

    (void)rhport;
    (void)is_isr;
    crit_exit(c);
    return ok;
}

static void edpt_stall_locked(uint8_t ep_addr)
{
    int slot;

    if (tu_edpt_number(ep_addr) == 0U)
    {
        CEP_TR(3U);
        ep0_reset();
        /* U-16: at high speed the controller answers PING by buffer space, also with STALLEN set: bytes left in the buffer
         * make it NAK the PINGs of the data stage until the next setup (host time-out). An OUT packet that was being
         * received while the buffer was flushed lands after the flush, so the flush is repeated in the interrupt for every
         * OUT packet that completes while EP0 is stalled (RXPK stays enabled; the next setup disables it). RXPK is cleared
         * before the flush: a packet completing after it raises the flag again. */
        DCD_HSUSBD->CEPINTSTS = U_CEP_RXPK;
        DCD_HSUSBD->CEPINTEN = U_CEP_SETUPPK | U_CEP_RXPK;
        DCD_HSUSBD->CEPCTL = U_CEPCTL_FLUSH_KEEP; /* OUT data of the refused request must not stay in the buffer (U-11) */
        DCD_HSUSBD->CEPCTL = U_CEPCTL_STALL; /* cleared by the controller on the next setup token */
        return;
    }
    slot = ep_slot(ep_addr);
    if (slot < 0)
    {
        return;
    }
    s_ep[slot].busy = 0U;
    DCD_HSUSBD->EP[slot].EPINTEN = 0U;
#if DCD_M460_DMA
    dma_drop((uint32_t)slot);
#endif
    /* a DMA operation stopped part way leaves the OUT buffer read position unknown (U-15) */
    s_ep[slot].opos = U_OPOS_UNKNOWN;
    /* U-29 (ERR_CL_M46X_212, board 2026-12-08): an IN transfer stalled part way leaves its packets in the endpoint
     * buffer (DMA filled it ahead of the host); the controller answers STALL while HALT is set and sends them after
     * CLEAR_FEATURE(HALT), in front of the next transfer (MSC: in front of the CSW). The stalled transfer is never
     * completed (TinyUSB drops it), so its data has no owner: the IN buffer is flushed with the halt, as DWC2 flushes
     * its TX FIFO. OUT is not flushed: packets in the OUT buffer were acknowledged to the host. */
    DCD_HSUSBD->EP[slot].EPRSPCTL = (DCD_HSUSBD->EP[slot].EPRSPCTL & U_RSP_MODE_MASK) | U_RSP_HALT |
                                    ((tu_edpt_dir(ep_addr) == TUSB_DIR_IN) ? U_RSP_FLUSH : 0U);
}

void dcd_edpt_stall(uint8_t rhport, uint8_t ep_addr)
{
    uint32_t c = crit_enter();

    (void)rhport;
    if (s_ctl_reset == 0U) /* U-24 */
    {
        edpt_stall_locked(ep_addr);
    }
    crit_exit(c);
}

void dcd_edpt_clear_stall(uint8_t rhport, uint8_t ep_addr)
{
    uint32_t c = crit_enter();
    int slot = ep_slot(ep_addr);

    (void)rhport;
    if ((slot >= 0) && (s_ctl_reset == 0U)) /* U-24 */
    {
        dcd_m460_ep_t *e = &s_ep[slot];

        /* HALT = 0 and toggle back to DATA0 (TinyUSB contract) */
        DCD_HSUSBD->EP[slot].EPRSPCTL = (DCD_HSUSBD->EP[slot].EPRSPCTL & U_RSP_MODE_MASK) | U_RSP_TOGGLE;
        /* U-05: this write also clears ZEROLEN and SHORTTXEN. A zero-length or short packet armed on a busy IN
         * endpoint (clear without a halt, e.g. WinUsb_ResetPipe after a transfer of whole packets) is then never sent
         * and the transfer never ends (board 2026-12-07, full speed rpipe: IN stuck on TXPK). The transfer goes on as
         * on DWC2: the pending packet is armed again unless it has already gone (TXPK set). TXPK is enabled only while
         * an IN transfer is in progress (handle_ep, stall and close disable it). */
        if (((DCD_HSUSBD->EP[slot].EPINTEN & U_EP_TXPK) != 0U) && ((DCD_HSUSBD->EP[slot].EPINTSTS & U_EP_TXPK) == 0U))
        {
            uint32_t rsp = DCD_HSUSBD->EP[slot].EPRSPCTL & U_RSP_KEEP;

            if (e->last == 0U)
            {
                DCD_HSUSBD->EP[slot].EPRSPCTL = rsp | U_RSP_ZEROLEN;
            }
            else if ((e->last < e->mps) && ((DCD_HSUSBD->EP[slot].EPDATCNT & 0xFFFFU) != 0U))
            {
                DCD_HSUSBD->EP[slot].EPRSPCTL = rsp | U_RSP_SHORTTXEN;
            }
            else
            {
                /* full packets are validated by the controller; U_IN_WAIT waits for an empty buffer */
            }
        }
    }
    crit_exit(c);
}

/* ---- Interrupt ---- */

static void bus_reset(void)
{
    tusb_speed_t speed = ((DCD_HSUSBD->OPER & U_OPER_CURSPD) != 0U) ? TUSB_SPEED_HIGH : TUSB_SPEED_FULL;

    DCD_HSUSBD->FADDR = 0U;
    s_addr_pending = 0U;
    ep_close_all_hw();
    ep0_reset();
    DCD_HSUSBD->CEPCTL = U_CEPCTL_FLUSH_KEEP;
    DCD_HSUSBD->CEPINTSTS = U_CEP_ALL;
    DCD_HSUSBD->CEPINTEN = U_CEP_SETUPPK;
    dcd_event_bus_reset(0U, speed, true);
}

#if DCD_M460_DMA
static void dma_done(void)
{
    uint32_t slot = s_dma_slot;
    dcd_m460_ep_t *e;
    uint32_t again = 0U;

    if (slot == U_DMA_NONE)
    {
        return;
    }
    s_dma_slot = U_DMA_NONE;
    e = &s_ep[slot];
    if (e->busy != 0U)
    {
        if (tu_edpt_dir(e->addr) == TUSB_DIR_IN)
        {
#if DCD_M460_IN_MULTI
            if ((e->multi != 0U) && (e->last >= e->mps))
            {
                /* whole packets moved: the controller sends them */
                e->done = (uint16_t)(e->done + e->last);
                e->last = 0U;
                if (e->done >= e->total)
                {
                    /* U-27: complete only when the buffer is empty, i.e. when the packets have gone out (as on DWC2).
                     * Reported at the end of the DMA, a class that stalls the endpoint right after the data (MSC data
                     * residue: data, STALL, CSW) set HALT while up to 6 packets were still in the buffer, and after the
                     * clear those packets went out in front of the next transfer (ERR_CL_M46X_209). TXPK is cleared
                     * before the count is read: a packet that goes out after the read raises it again (cleared after the
                     * read, the flag of the last packet could be lost and the transfer would wait for ever). */
                    DCD_HSUSBD->EP[slot].EPINTSTS = U_EP_TXPK;
                    if ((DCD_HSUSBD->EP[slot].EPDATCNT & 0xFFFFU) == 0U)
                    {
                        e->busy = 0U;
                        dcd_event_xfer_complete(0U, e->addr, e->done, XFER_RESULT_SUCCESS, true);
                    }
                    else
                    {
                        e->last = U_IN_DRAIN;
                        DCD_HSUSBD->EP[slot].EPINTEN = U_EP_TXPK;
                    }
                }
                else
                {
                    ep_in_packet(slot); /* tail: waits for an empty buffer */
                }
                dma_next(slot);
                return;
            }
#endif
            if (e->last < e->mps)
            {
                /* a full packet is validated by the controller, a short one needs SHORTTXEN (as for PIO) */
                DCD_HSUSBD->EP[slot].EPRSPCTL = (DCD_HSUSBD->EP[slot].EPRSPCTL & U_RSP_KEEP) | U_RSP_SHORTTXEN;
            }
            DCD_HSUSBD->EP[slot].EPINTEN = U_EP_TXPK;
        }
        else
        {
            e->done = (uint16_t)(e->done + e->last);
            if ((e->last < e->mps) || (e->done >= e->total) || ((e->omulti != 0U) && ((e->last % e->mps) != 0U)))
            {
                e->busy = 0U;
                dcd_event_xfer_complete(0U, e->addr, e->done, XFER_RESULT_SUCCESS, true);
            }
            else
            {
                /* RXPK latches: a packet that arrived meanwhile raises the interrupt at once */
                DCD_HSUSBD->EP[slot].EPINTEN = U_EP_RXPK | U_EP_SHORTRX;
                /* U-15: with a multi-packet buffer a packet can arrive between the EPDATCNT read and the flag clear;
                 * its data is in the buffer without RXPK */
                again = ((e->omulti != 0U) && ((DCD_HSUSBD->EP[slot].EPDATCNT & 0xFFFFU) != 0U)) ? 1U : 0U;
            }
        }
    }
    dma_next(slot);
    if (again != 0U)
    {
        ep_out_rx(slot);
    }
}
#endif

static void handle_bus(void)
{
    uint32_t st = DCD_HSUSBD->BUSINTSTS & DCD_HSUSBD->BUSINTEN;

    if ((st & U_BUS_RST) != 0U)
    {
        DCD_HSUSBD->BUSINTSTS = U_BUS_RST;
        bus_reset();
    }
#if DCD_M460_DMA
    if ((st & U_BUS_DMADONE) != 0U)
    {
        DCD_HSUSBD->BUSINTSTS = U_BUS_DMADONE;
        dma_done();
    }
#endif
#if DCD_M460_VBUS_SENSE
    if ((st & U_BUS_VBUSDET) != 0U)
    {
        DCD_HSUSBD->BUSINTSTS = U_BUS_VBUSDET;
        pullup_update();
        if ((DCD_HSUSBD->PHYCTL & U_PHY_VBUSDET) == 0U)
        {
            dcd_event_bus_signal(0U, DCD_EVENT_UNPLUGGED, true);
        }
    }
#endif
    if ((st & U_BUS_SUSPEND) != 0U)
    {
        DCD_HSUSBD->BUSINTSTS = U_BUS_SUSPEND;
        dcd_event_bus_signal(0U, DCD_EVENT_SUSPEND, true);
    }
    if ((st & U_BUS_RESUME) != 0U)
    {
        DCD_HSUSBD->BUSINTSTS = U_BUS_RESUME;
        dcd_event_bus_signal(0U, DCD_EVENT_RESUME, true);
    }
    if ((st & U_BUS_SOF) != 0U)
    {
        DCD_HSUSBD->BUSINTSTS = U_BUS_SOF;
        dcd_event_sof(0U, (DCD_HSUSBD->FRAMECNT >> 3) & 0x7FFU, true);
    }
}

static void handle_cep(void)
{
    uint32_t st = DCD_HSUSBD->CEPINTSTS & DCD_HSUSBD->CEPINTEN;

    CEP_TR(10U);
    if ((st & U_CEP_SETUPPK) != 0U)
    {
        uint8_t setup[8];
        uint32_t w[4];
        bool torn;

        CEP_TR(5U);
        /* SETUPPK must be cleared before the next setup packet can be received (TRM CEPINTSTS[1], vendor order) */
        DCD_HSUSBD->CEPINTSTS = U_CEP_SETUPPK | U_CEP_INTK | U_CEP_TXPK | U_CEP_STSDONE | U_CEP_OUTTK;
        w[0] = DCD_SETUP_R(DCD_HSUSBD->SETUP1_0);
        w[1] = DCD_SETUP_R(DCD_HSUSBD->SETUP3_2);
        w[2] = DCD_SETUP_R(DCD_HSUSBD->SETUP5_4);
        w[3] = DCD_SETUP_R(DCD_HSUSBD->SETUP7_6);
        /* U-22: a setup packet that arrives while the four registers are read leaves parts of two packets in w[]. A second
         * read shows it: every register that changed was read before the new packet. Such a read is not reported; the new
         * packet has set SETUPPK again and is read by the next interrupt (a new setup ends the old control transfer). */
        torn = ((DCD_SETUP_R(DCD_HSUSBD->SETUP1_0) != w[0]) || (DCD_SETUP_R(DCD_HSUSBD->SETUP3_2) != w[1]) ||
                (DCD_SETUP_R(DCD_HSUSBD->SETUP5_4) != w[2]) || (DCD_SETUP_R(DCD_HSUSBD->SETUP7_6) != w[3]));
        /* U-22: a packet stored after the clear and before the first read is in both reads and sets SETUPPK again: reported
         * here it would be reported a second time by the next interrupt (ERR_CL_M46X_207). SETUPPK set again after the reads
         * means a newer packet: it is read whole by the next interrupt. Read after the registers, always. */
        if (DCD_SETUP_PENDING())
        {
            torn = true;
        }
        if (torn)
        {
            dcd_m460_setup_torn++;
            return;
        }
        setup[0] = (uint8_t)w[0];
        setup[1] = (uint8_t)(w[0] >> 8);
        setup[2] = (uint8_t)w[1];
        setup[3] = (uint8_t)(w[1] >> 8);
        setup[4] = (uint8_t)w[2];
        setup[5] = (uint8_t)(w[2] >> 8);
        setup[6] = (uint8_t)w[3];
        setup[7] = (uint8_t)(w[3] >> 8);
        ep0_reset();
        s_ep0_data_in = (((setup[0] & 0x80U) != 0U) && ((setup[6] | setup[7]) != 0U)) ? 1U : 0U;
        DCD_HSUSBD->CEPINTEN = U_CEP_SETUPPK;
        dcd_event_setup_received(0U, setup, true);
        return; /* a new setup ends whatever the old control transfer had pending */
    }
    if (((st & U_CEP_INTK) != 0U) && (s_ep0_stage == EP0_DATA_IN))
    {
        DCD_HSUSBD->CEPINTSTS = U_CEP_INTK | U_CEP_TXPK;
        /* the CEP buffer is emptied before the packet is written: bytes left by an earlier control transfer (OUT data of a
         * refused request, an abandoned data stage) stay in the buffer otherwise and go out before the new data; seen on the
         * board as 11 stale bytes in front of the BOS descriptor and 0x0403 as GET_STATUS(interface) answer (U-11) */
        DCD_HSUSBD->CEPCTL = U_CEPCTL_FLUSH_KEEP;
        if (s_ep0_total == 0U)
        {
            /* zero length data packet; NAK of the status stage is kept (U-03). Completion on TXPK like a data packet,
             * not here: reported at once, the stack queued the status stage and its CEPCTL write (NAKCLR = 0) came
             * before the controller had sent the latched ZEROLEN; the host never got the ZLP and reset the device
             * after a 5 s time-out (board, M467_UsbTest: 64-byte string descriptor, wLength 255; U-10). */
            DCD_HSUSBD->CEPCTL = U_CEPCTL_ZLP_KEEP;
            s_ep0_last = 0U;
            DCD_HSUSBD->CEPINTEN = U_CEP_SETUPPK | U_CEP_TXPK;
        }
        else
        {
            fifo_write(&DCD_HSUSBD->CEPDAT, &DCD_HSUSBD->CEPDAT_BYTE, s_ep0_buf, s_ep0_total);
            s_ep0_last = s_ep0_total;
            DCD_HSUSBD->CEPTXCNT = s_ep0_total;
            DCD_HSUSBD->CEPINTEN = U_CEP_SETUPPK | U_CEP_TXPK;
        }
        return;
    }
    if (((st & U_CEP_TXPK) != 0U) && (s_ep0_stage == EP0_DATA_IN))
    {
        DCD_HSUSBD->CEPINTSTS = U_CEP_TXPK;
        s_ep0_stage = EP0_IDLE;
        DCD_HSUSBD->CEPINTEN = U_CEP_SETUPPK;
        dcd_event_xfer_complete(0U, TUSB_DIR_IN_MASK, s_ep0_last, XFER_RESULT_SUCCESS, true);
        return;
    }
    if (((st & U_CEP_RXPK) != 0U) && (s_ep0_stage == EP0_DATA_OUT))
    {
        CEP_TR(1U);
        ep0_out_read(DCD_HSUSBD->CEPRXCNT & 0xFFFFU);
        return;
    }
    if (((st & U_CEP_RXPK) != 0U) && (s_ep0_stage == EP0_IDLE))
    {
        /* EP0 stalled (U-16): an OUT packet completed after the stall flush; flushed again, STALLEN is kept */
        CEP_TR(2U);
        DCD_HSUSBD->CEPINTSTS = U_CEP_RXPK;
        DCD_HSUSBD->CEPCTL = U_CEPCTL_FLUSH_KEEP;
        dcd_m460_ep0_stall_flush++;
        return;
    }
    if (((st & U_CEP_STSDONE) != 0U) && (s_ep0_stage == EP0_STATUS))
    {
        uint8_t dir = s_ep0_status_dir;

        CEP_TR(9U);
        DCD_HSUSBD->CEPINTSTS = U_CEP_STSDONE;
        if (s_addr_pending != 0U)
        {
            DCD_HSUSBD->FADDR = s_addr;
            s_addr_pending = 0U;
        }
        ep0_reset();
        DCD_HSUSBD->CEPINTEN = U_CEP_SETUPPK;
        dcd_event_xfer_complete(0U, dir, 0U, XFER_RESULT_SUCCESS, true);
        return;
    }
    /* enabled flag without a matching stage: cleared so the interrupt does not repeat */
    CEP_TR(4U);
    DCD_HSUSBD->CEPINTSTS = st & ~U_CEP_SETUPPK;
}

static void handle_ep(uint32_t slot)
{
    dcd_m460_ep_t *e = &s_ep[slot];
    uint32_t st = DCD_HSUSBD->EP[slot].EPINTSTS & DCD_HSUSBD->EP[slot].EPINTEN;

    if (e->busy == 0U)
    {
        DCD_HSUSBD->EP[slot].EPINTEN = 0U;
        return;
    }
    if (tu_edpt_dir(e->addr) == TUSB_DIR_IN)
    {
        if ((st & U_EP_TXPK) == 0U)
        {
            return;
        }
        DCD_HSUSBD->EP[slot].EPINTSTS = U_EP_TXPK;
#if DCD_M460_IN_MULTI
        if (e->last == U_IN_WAIT)
        {
            ep_in_packet(slot); /* waiting for an empty buffer: ep_in_packet checks EPDATCNT and waits again if needed */
            return;
        }
        if (e->last == U_IN_DRAIN)
        {
            /* U-27: TXPK cleared above, then the count: a packet that goes out after this read raises TXPK again */
            if ((DCD_HSUSBD->EP[slot].EPDATCNT & 0xFFFFU) == 0U)
            {
                e->last = 0U;
                DCD_HSUSBD->EP[slot].EPINTEN = 0U;
                e->busy = 0U;
                dcd_event_xfer_complete(0U, e->addr, e->done, XFER_RESULT_SUCCESS, true);
            }
            return;
        }
#endif
        e->done = (uint16_t)(e->done + e->last);
        if (e->done < e->total)
        {
            ep_in_packet(slot);
            return;
        }
        DCD_HSUSBD->EP[slot].EPINTEN = 0U;
        e->busy = 0U;
        dcd_event_xfer_complete(0U, e->addr, e->done, XFER_RESULT_SUCCESS, true);
        return;
    }
    if ((st & (U_EP_RXPK | U_EP_SHORTRX)) != 0U)
    {
        ep_out_rx(slot);
    }
}

/* OUT data in the endpoint buffer. U-20 (MISRA C:2012 17.2): a loop, not a call of itself; with a multi-packet buffer
 * (U-15) it goes on while the buffer is not empty and the transfer is not complete. A turn that goes on has read a
 * multiple of the max packet size (at least one packet) into the request, so the loop ends after total / mps turns. */
static void ep_out_rx(uint32_t slot)
{
    dcd_m460_ep_t *e = &s_ep[slot];

    for (;;)
    {
        uint32_t cnt = DCD_EP_DATCNT(slot); /* host test hook: a packet arriving right after this read (U-32) */
        uint32_t seen = cnt; /* buffer contents before the read (U-15 tail rule) */
        uint32_t rem = (uint32_t)e->total - e->done;
        uint32_t fl = 0U;
        uint32_t kept;

        if (e->omulti != 0U)
        {
            /* U-20: flags read after the count, so every packet in the count has raised its flags; only these flags are
             * cleared (below). A short packet whose flag is cleared while data stays in the buffer leaves a junction that
             * may not be word aligned: the read position becomes unknown. A flag that arrives later stays set and is seen
             * by the next turn. */
            fl = DCD_HSUSBD->EP[slot].EPINTSTS & (U_EP_RXPK | U_EP_SHORTRX);
            /* U-15: the rest stays in the buffer for the next request (also without DMA: the drain of fifo_read would
             * throw it away and count it as overrun) */
            if ((cnt > rem) && (rem != 0U))
            {
                cnt = rem;
            }
        }
#if DCD_M460_DMA
        /* U-15 / U-20 tail rule: with a multi-packet buffer the DMA takes only word-aligned data (read position 0, count a
         * multiple of 4) and no data behind a short packet: full packets are multiples of 4, a junction that is not word
         * aligned can only follow a short packet (board 2026-12-07: the DMA corrupted the data next to it; 101 + 103 = 204
         * and 481 + 512 limited to 512 have an aligned count with such a junction inside) */
        if ((cnt != 0U) && (cnt <= rem) && dma_usable(e->buf + e->done) &&
            ((e->omulti == 0U) || ((e->opos == 0U) && ((cnt & 3U) == 0U) && ((fl & U_EP_SHORTRX) == 0U))))
        {
            /* flags cleared before the DMA empties the buffer: with a one-packet buffer the next packet cannot arrive
             * before that, and its RXPK must not be lost by a later clear (multi-packet buffer: dma_done looks again) */
            if (e->omulti == 0U)
            {
                DCD_HSUSBD->EP[slot].EPINTSTS = U_EP_RXPK | U_EP_SHORTRX;
            }
            else
            {
                DCD_HSUSBD->EP[slot].EPINTSTS = fl; /* U-20: the flags seen (0: data left by the previous request) */
            }
            DCD_HSUSBD->EP[slot].EPINTEN = 0U;
            e->last = (uint16_t)cnt;
            dma_request(slot);
            return;
        }
        if (cnt != 0U)
        {
            dcd_m460_dma_pio++;
        }
#endif
        /* U-15: a packet that arrives while the buffer is not empty is stored right behind the previous one, and a request
         * can leave 1..3 bytes behind: a multi-packet buffer is read by bytes here (word reads only at a known aligned
         * position would need the same tracking as the DMA; the DMA path above takes the aligned case) */
        if (e->omulti == 0U)
        {
            /* U-17: one-packet buffer: flags cleared before the read, as for the DMA. The read empties the buffer and the
             * host may send the next packet at once; a clear after the read took that packet's RXPK, its data stayed in
             * the buffer with no interrupt and the next request waited for ever (board 2026-12-07, UTT_RAW image,
             * unaligned buffers by programmed I/O, 1-byte writes: loop stopped after 3080 bytes, EPDATCNT 1, EPINTSTS
             * without RXPK) */
            DCD_HSUSBD->EP[slot].EPINTSTS = U_EP_RXPK | U_EP_SHORTRX;
        }
        kept = fifo_read(&DCD_HSUSBD->EP[slot].EPDAT, &DCD_HSUSBD->EP[slot].EPDAT_BYTE, e->buf + e->done, cnt, rem,
                         (e->omulti != 0U) ? 0U : 1U);
        if (e->omulti != 0U)
        {
            /* multi-packet buffer: the flags of the data just read; a packet that arrived during the read keeps its flags
             * and the buffer count is looked at below */
            DCD_HSUSBD->EP[slot].EPINTSTS = fl;
        }
        e->done = (uint16_t)(e->done + kept);
        if (e->omulti != 0U)
        {
            /* U-15 tail rule: read position after this read (the FIFO read moved cnt bytes). Buffer seen empty: the next
             * packet starts word aligned. Everything seen was read but the buffer is not empty: a packet arrived during
             * the read, either behind the last byte or word aligned into the emptied buffer, so the position is not
             * known. U-20: data left behind a short packet whose flag was cleared may hold a junction that is not word
             * aligned: unknown too. */
            uint32_t left = DCD_HSUSBD->EP[slot].EPDATCNT & 0xFFFFU;

            if (left == 0U)
            {
                e->opos = 0U;
            }
            else if (e->opos == U_OPOS_UNKNOWN)
            {
                /* stays unknown until the buffer was seen empty */
            }
            else if ((fl & U_EP_SHORTRX) != 0U)
            {
                e->opos = U_OPOS_UNKNOWN; /* U-20 */
            }
            else if ((cnt == seen) && (((e->opos + cnt) & 3U) != 0U))
            {
                e->opos = U_OPOS_UNKNOWN; /* aligned or not, depending on when the packet arrived */
            }
            else
            {
                e->opos = (uint8_t)((e->opos + cnt) & 3U); /* position known (data left behind, or aligned either way) */
            }
        }
        /* U-26: a short packet ends the transfer. With a multi-packet buffer the count is the sum of the packets seen: a
         * zero-length packet behind full packets (512 + 0) or short packets that add up to whole packets (256 + 256) leave a
         * count that is a multiple of mps; the SHORTRX flag seen with that count and cleared above is then the only sign of
         * the end: complete here (a count limited to the request completes by the total anyway). Packets that arrived
         * during the read belong to the next request (their flags were not cleared). ERR_CL_M46X_206. */
        if ((cnt < e->mps) || (e->done >= e->total) ||
            ((e->omulti != 0U) && (((cnt % e->mps) != 0U) || ((fl & U_EP_SHORTRX) != 0U))))
        {
            DCD_HSUSBD->EP[slot].EPINTEN = 0U;
            e->busy = 0U;
            dcd_event_xfer_complete(0U, e->addr, e->done, XFER_RESULT_SUCCESS, true);
            return;
        }
        if ((e->omulti == 0U) || ((DCD_HSUSBD->EP[slot].EPDATCNT & 0xFFFFU) == 0U))
        {
            return; /* next packet: RXPK */
        }
        /* U-15: packets that arrived during the read: next turn */
    }
}

void dcd_int_handler(uint8_t rhport)
{
    uint32_t g = DCD_HSUSBD->GINTSTS & DCD_HSUSBD->GINTEN;
    uint32_t i;

    (void)rhport;
    if ((g & U_GINT_USB) != 0U)
    {
        handle_bus();
    }
    /* U-31 (ERR_CL_M46X_267, board 2026-12-09): data endpoints before the control endpoint. When the interrupt is
     * late (higher-priority load), the completion of an IN transfer the host has already read and the host's next
     * setup packet are pending together; reported setup first, the class got the request before the completion of
     * the data that came before it on the bus (M467_UsbTest midstall under stress 600 / 500: status block sent, next
     * request refused as "previous round still running"). Bus events stay first. */
    for (i = 0U; i < U_HW_EPS; i++)
    {
        if ((g & (U_GINT_EP0 << i)) != 0U)
        {
            handle_ep(i);
        }
    }
    if ((g & U_GINT_CEP) != 0U)
    {
        handle_cep();
    }
}

#endif
