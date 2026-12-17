/* lwIP netif glue over a family LAN port (see lan_netif.h). */
#include <string.h>
#include "lan_netif.h"
#include "lan_port.h"
#include "lwip/pbuf.h"
#include "lwip/etharp.h"
#include "lan_prof.h"

LAN_Stats g_lan;
volatile LAN_LwipDiag g_lan_lwip_diag;

#if LAN_PROF
/* Cycle profiler core (lan_prof.h). Every hook event reads the time once; the cycles since the previous event go to the
 * section on top of the stack. The hook's own cycles fall partly on both sides of that read: c_self per call of a section
 * and c_kid per child entered from it, both measured by lan_prof_calibrate and removed in lan_prof_snapshot. */
volatile uint32_t g_lan_prof_overflow;
static uint32_t g_prof_cyc[LAN_PROF_MAX];
static uint32_t g_prof_calls[LAN_PROF_MAX];
static uint32_t g_prof_kids[LAN_PROF_MAX];
static uint8_t g_prof_stack[LAN_PROF_DEPTH];
static uint32_t g_prof_mark[LAN_PROF_DEPTH]; /* cycles of the section at its ENTER (lan_prof_relabel moves only this call) */
static uint32_t g_prof_depth; /* entries in g_prof_stack; 0 before lan_prof_calibrate */
static uint32_t g_prof_skip;  /* ENTERs ignored because the stack was full (their LEAVEs are ignored too) */
static uint32_t g_prof_last;
static uint32_t g_prof_t0;    /* start of the current snapshot period */
static uint32_t g_prof_c_self, g_prof_c_kid;

static void lan_prof_charge(uint32_t t)
{
    if (g_prof_depth != 0U)
    {
        g_prof_cyc[g_prof_stack[g_prof_depth - 1U]] += t - g_prof_last;
    }
    g_prof_last = t;
}

void lan_prof_enter(uint32_t id)
{
    uint32_t t = lan_prof_now();

    if ((g_prof_depth == 0U) || (g_prof_depth >= LAN_PROF_DEPTH) || (id >= LAN_PROF_MAX))
    {
        g_prof_skip++;
        g_lan_prof_overflow++;
        return;
    }
    lan_prof_charge(t);
    g_prof_kids[g_prof_stack[g_prof_depth - 1U]]++;
    g_prof_stack[g_prof_depth] = (uint8_t)id;
    g_prof_mark[g_prof_depth] = g_prof_cyc[id];
    g_prof_depth++;
    g_prof_calls[id]++;
}

void lan_prof_leave(void)
{
    uint32_t t = lan_prof_now();

    if (g_prof_skip != 0U)
    {
        g_prof_skip--;
        return;
    }
    if (g_prof_depth <= 1U) /* the base section is never left */
    {
        g_lan_prof_overflow++;
        return;
    }
    lan_prof_charge(t);
    g_prof_depth--;
}

void lan_prof_relabel(uint32_t id)
{
    if ((g_prof_skip == 0U) && (g_prof_depth > 1U) && (id < LAN_PROF_MAX))
    {
        uint32_t old = g_prof_stack[g_prof_depth - 1U];
        uint32_t mine;

        lan_prof_charge(lan_prof_now()); /* time so far goes to the old label, then this call's part is moved over */
        mine = g_prof_cyc[old] - g_prof_mark[g_prof_depth - 1U];
        g_prof_cyc[old] -= mine;
        g_prof_cyc[id] += mine;
        g_prof_calls[old]--;
        g_prof_calls[id]++;
        g_prof_stack[g_prof_depth - 1U] = (uint8_t)id;
        g_prof_mark[g_prof_depth - 1U] = g_prof_cyc[id] - mine;
    }
}

static void lan_prof_clear(void)
{
    (void)memset(g_prof_cyc, 0, sizeof(g_prof_cyc));
    (void)memset(g_prof_calls, 0, sizeof(g_prof_calls));
    (void)memset(g_prof_kids, 0, sizeof(g_prof_kids));
    (void)memset(g_prof_mark, 0, sizeof(g_prof_mark)); /* open sections restart from 0 as well */
}

void lan_prof_calibrate(void)
{
    uint32_t k;

    /* two scratch ids at the top of the range: an empty child inside an empty parent, 64 times */
    g_prof_depth = 1U;
    g_prof_stack[0] = (uint8_t)LAN_PROF_IDLE;
    g_prof_skip = 0U;
    lan_prof_clear();
    g_prof_last = lan_prof_now();
    lan_prof_enter(LAN_PROF_MAX - 2U);
    for (k = 0U; k < 64U; k++)
    {
        lan_prof_enter(LAN_PROF_MAX - 1U);
        lan_prof_leave();
    }
    lan_prof_leave();
    lan_prof_enter(LAN_PROF_MAX - 2U);
    lan_prof_leave();
    g_prof_c_self = g_prof_cyc[LAN_PROF_MAX - 1U] / 64U;
    /* parent: 2 calls of its own (c_self each) + 64 children */
    g_prof_c_kid = (g_prof_cyc[LAN_PROF_MAX - 2U] > (2U * g_prof_c_self))
                       ? ((g_prof_cyc[LAN_PROF_MAX - 2U] - (2U * g_prof_c_self)) / 64U)
                       : 0U;
    lan_prof_clear();
    g_lan_prof_overflow = 0U;
    g_prof_last = lan_prof_now();
    g_prof_t0 = g_prof_last;
}

uint32_t lan_prof_snapshot(uint32_t *cyc, uint32_t *calls, uint32_t n)
{
    uint32_t t = lan_prof_now();
    uint32_t span;
    uint32_t i;

    lan_prof_charge(t);
    span = t - g_prof_t0;
    for (i = 0U; (i < n) && (i < LAN_PROF_MAX); i++)
    {
        uint32_t hook = (g_prof_calls[i] * g_prof_c_self) + (g_prof_kids[i] * g_prof_c_kid);

        if (cyc != NULL)
        {
            cyc[i] = (g_prof_cyc[i] > hook) ? (g_prof_cyc[i] - hook) : 0U;
        }
        if (calls != NULL)
        {
            calls[i] = g_prof_calls[i];
        }
    }
    lan_prof_clear();
    g_prof_t0 = t;
    return span;
}
#endif /* LAN_PROF */

/* Zero-copy Tx (port with lan_port_tx_zero_copy() = 1 and a Tx ring of at most LAN_TX_REF_MAX descriptors): one entry per
 * frame queued on the port, in queue order: the pbuf of a zero-copy frame (one reference held until its descriptor is
 * reclaimed), NULL for a copied frame. Descriptors finish in queue order (ring), so the oldest entry belongs to the next
 * reclaimed descriptor. A port without zero-copy (or with a larger ring) never uses the entries: every frame is copied. */
#ifndef LAN_TX_REF_MAX
#define LAN_TX_REF_MAX 16U
#endif
static struct pbuf *g_tx_ref[LAN_TX_REF_MAX];
static uint32_t g_tx_ref_tail; /* oldest entry */
static uint32_t g_tx_ref_n;    /* entries in use */

/* 1 when the frame can go out without a copy: one pbuf, or a chain of two (lwIP header pbuf + data pbuf of a TCP write
 * without TCP_WRITE_FLAG_COPY), every part non-empty and accepted by the port (lan_port_tx_ref_ok). */
static uint32_t lan_tx_zc_frame(const struct pbuf *p)
{
    const struct pbuf *q = p->next;

    if (p->len == 0U)
    {
        return 0U;
    }
    /* RATIONALE: PBUF_REF data is volatile (lwIP PBUF_NEEDS_COPY): the caller may reuse its buffer as soon as the call
     * returns, while the DMA would still read it. Copied, as lwIP itself copies such pbufs before queueing them (etharp).
     * PBUF_ROM (tcp_write without TCP_WRITE_FLAG_COPY: the data stays until acked) and RAM / POOL pbufs stay zero-copy. */
    if ((PBUF_NEEDS_COPY(p) != 0U) || ((q != NULL) && (PBUF_NEEDS_COPY(q) != 0U)))
    {
        return 0U;
    }
    if (q == NULL)
    {
        return ((p->len == p->tot_len) && (lan_port_tx_ref_ok(p->payload, p->len) != 0U)) ? 1U : 0U;
    }
    return ((q->next == NULL) && (q->len != 0U) && (((uint32_t)p->len + q->len) == p->tot_len) &&
            (lan_port_tx_ref_ok(p->payload, p->len) != 0U) && (lan_port_tx_ref_ok(q->payload, q->len) != 0U)) ? 1U : 0U;
}

static void lan_tx_ref_push(struct pbuf *p)
{
    g_tx_ref[(g_tx_ref_tail + g_tx_ref_n) % LAN_TX_REF_MAX] = p;
    g_tx_ref_n++;
}

static void lan_tx_ref_pop(void)
{
    struct pbuf *p = g_tx_ref[g_tx_ref_tail];

    g_tx_ref[g_tx_ref_tail] = NULL;
    g_tx_ref_tail = (g_tx_ref_tail + 1U) % LAN_TX_REF_MAX;
    g_tx_ref_n--;
    if (p != NULL)
    {
        (void)pbuf_free(p);
    }
}

/* Zero-copy Rx (lan_rx_zc_setup). Every Rx buffer (ring and spares) is a slot carved by the LAN layer: the lwIP custom pbuf
 * header sits in front of the buffer (LAN_RX_ZC_HDR bytes), so the pbuf is PBUF_RAM-like (struct and data contiguous) and
 * lwIP can put the headers of a reply back in place (udp_sendto, icmp echo, etharp_output reuse the received pbuf; a REF
 * pbuf would need an extra header pbuf from the heap for each reply). A buffer is in the ring (driver table), a spare (free
 * list) or lent to lwIP. At a swap the top spare goes to the ring and the received buffer is lent; when lwIP frees the
 * pbuf (same NO_SYS context) lan_rx_zc_free puts the slot on the free list. The number of buffers never changes.
 * RATIONALE (bound): pbuf_add_header lets the payload move down to the slot start + SIZEOF_STRUCT_PBUF, i.e. over
 * custom_free_function and the padding. lwIP only re-adds headers it removed (Ethernet + IP + transport): the payload never
 * goes below the frame start, the buffer address. The checks below keep that true (no VLAN, no link encapsulation). */
#if ETHARP_SUPPORT_VLAN || (PBUF_LINK_ENCAPSULATION_HLEN != 0)
#error "zero-copy Rx: lwIP must not add headers in front of the Ethernet header (VLAN / link encapsulation)"
#endif
#ifndef LAN_RX_ZC_MAX
#define LAN_RX_ZC_MAX 8U /* spares */
#endif
#ifndef LAN_RX_ZC_MIN
#define LAN_RX_ZC_MIN 256U /* shorter frames (TCP ACKs, ARP) are copied: the copy is cheap and the spares stay free */
#endif
typedef struct
{
    struct pbuf_custom pc; /* first member: the struct pbuf * lwIP passes to the free function is the slot */
} LAN_RxZcSlot;
typedef char lan_rx_zc_hdr_fits[(sizeof(LAN_RxZcSlot) <= LAN_RX_ZC_HDR) ? 1 : -1];
typedef char lan_rx_zc_hdr_align[((LAN_RX_ZC_HDR % 4U) == 0U) ? 1 : -1];

static LAN_RxZcSlot *g_rxzc_free[LAN_RX_ZC_MAX];
static uint32_t g_rxzc_nfree;
static uint32_t g_rxzc_spares; /* spares made by lan_rx_zc_setup (0: off) */
static uint32_t g_rxzc_bufsz;  /* buffer size given to lan_rx_zc_setup */

static LAN_RxZcSlot *lan_rx_zc_slot(uint8_t *buf)
{
    return (LAN_RxZcSlot *)(void *)(buf - LAN_RX_ZC_HDR);
}

static uint8_t *lan_rx_zc_buf(LAN_RxZcSlot *z)
{
    return (uint8_t *)(void *)z + LAN_RX_ZC_HDR;
}

static void lan_rx_zc_free(struct pbuf *p)
{
    /* RATIONALE: a slot is on the free list only while it is neither in the ring nor lent, so the list (LAN_RX_ZC_MAX =
     * the number of spares) never overflows; a second free of the same pbuf is an lwIP bug that pbuf_free asserts on */
    g_rxzc_free[g_rxzc_nfree] = (LAN_RxZcSlot *)(void *)p;
    g_rxzc_nfree++;
}

uint32_t lan_rx_zc_setup(uint8_t *mem, uint32_t size, uint8_t **table, uint32_t ring, uint32_t buf_size)
{
    uint32_t stride = LAN_RX_ZC_HDR + buf_size;
    uint32_t n;
    uint32_t i;

    if (g_rxzc_spares != 0U)
    {
        return g_rxzc_spares; /* once: buffers may be in the ring or lent to lwIP */
    }
    if ((mem == NULL) || (table == NULL) || (ring == 0U) || (buf_size == 0U) || ((buf_size & 3U) != 0U) ||
        ((((uint32_t)(uintptr_t)mem) & 3U) != 0U) || (buf_size > (0xFFFFFFFFUL - LAN_RX_ZC_HDR)))
    {
        return 0U;
    }
    n = size / stride;
    if (n <= ring)
    {
        return 0U; /* no spare */
    }
    if ((n - ring) > LAN_RX_ZC_MAX)
    {
        n = ring + LAN_RX_ZC_MAX;
    }
    for (i = 0U; i < n; i++)
    {
        /* the DMA writes every buffer: same memory rule as zero-copy Tx */
        if (lan_port_tx_ref_ok(&mem[(i * stride) + LAN_RX_ZC_HDR], lan_port_max_frame()) == 0U)
        {
            return 0U;
        }
    }
    for (i = 0U; i < n; i++)
    {
        LAN_RxZcSlot *z = (LAN_RxZcSlot *)(void *)&mem[i * stride];

        z->pc.custom_free_function = lan_rx_zc_free;
        if (i < ring)
        {
            table[i] = lan_rx_zc_buf(z);
        }
        else
        {
            g_rxzc_free[i - ring] = z;
        }
    }
    g_rxzc_nfree = n - ring;
    g_rxzc_bufsz = buf_size;
    g_rxzc_spares = n - ring;
    return g_rxzc_spares;
}

/* pbuf for the frame held at b: its own buffer (zero-copy, a spare goes to the ring) or a PBUF_POOL copy; NULL: no pbuf */
static struct pbuf *lan_rx_pbuf(uint8_t *b, uint32_t len)
{
    struct pbuf *p;
    LAN_RxZcSlot *z;

    /* RATIONALE: the port must run on the table lan_rx_zc_setup filled (rx_bufs, a buffer size not above the slots'), else
     * b has no slot in front of it */
    if ((g_rxzc_spares != 0U) && (len >= LAN_RX_ZC_MIN) && (lan_port_rx_zero_copy() != 0U) &&
        (lan_port_rx_buf_size() <= g_rxzc_bufsz))
    {
        if (g_rxzc_nfree == 0U)
        {
            g_lan.rx_zc_empty++;
        }
        else if (lan_port_rx_swap(lan_rx_zc_buf(g_rxzc_free[g_rxzc_nfree - 1U])) == LAN_PORT_OK)
        {
            g_rxzc_nfree--;
            z = lan_rx_zc_slot(b);
            /* PBUF_RAM type: struct and data contiguous (headers can be re-added in place); the custom flag makes
             * pbuf_free call lan_rx_zc_free and pbuf_realloc skip mem_trim */
            p = pbuf_alloced_custom(PBUF_RAW, (u16_t)len, PBUF_RAM, &z->pc, b, (u16_t)len);
            if (p == NULL)
            {
                /* not expected (offset 0 for PBUF_RAW, length = payload_mem_len): the received buffer becomes a spare,
                 * the frame is dropped (counted by the caller) */
                lan_rx_zc_free(&z->pc.pbuf);
                return NULL;
            }
            g_lan.rx_zc++;
            return p;
        }
        else
        {
            /* swap refused (MAC no longer running): copy */
        }
    }
    p = pbuf_alloc(PBUF_RAW, (u16_t)len, PBUF_POOL);
    if (p != NULL)
    {
        (void)pbuf_take(p, b, (u16_t)len);
    }
    return p;
}

void lan_stats_clear(void)
{
    (void)memset(&g_lan, 0, sizeof(g_lan));
}

/* LWIP-012 (eSPL issue #228): DHCP, DNS, TCP and IGMP use LWIP_RAND (transaction ids, source ports, ISN); it must come from
 * a real random source (e.g. the H7 RNG driver), never the lwIP default. */
#if (LWIP_TCP || LWIP_DHCP || LWIP_DNS || LWIP_IGMP) && !defined(LWIP_RAND)
#error "LWIP_RAND must be defined (hardware RNG) when TCP, DHCP, DNS or IGMP is enabled (LWIP-012)"
#endif

#if LWIP_TCP
#include "lwip/sys.h"
#include "lan_rand.h"
#include "lan_hooks.h"

/* LWIP_HOOK_TCP_ISN (lwipopts.h): RFC 6528 ISN, IPv4 addresses in network byte order */
u32_t lan_tcp_isn(const ip_addr_t *local_ip, u16_t local_port, const ip_addr_t *remote_ip, u16_t remote_port)
{
    return (u32_t)lan_tcp_isn_u32(ip4_addr_get_u32(ip_2_ip4(local_ip)), local_port, ip4_addr_get_u32(ip_2_ip4(remote_ip)),
                                  remote_port, (uint32_t)sys_now());
}
#endif

/* RATIONALE (LWIP-009): a failed lwIP assert is a broken invariant; continuing turns it into silent corruption. The
 * default stops visibly with the site recorded (debugger: g_lan_lwip_diag); no automatic recovery hides the error. */
__attribute__((weak)) void lan_lwip_assert(const char *msg, const char *file, int line)
{
    g_lan_lwip_diag.assert_msg = msg;
    g_lan_lwip_diag.assert_file = file;
    g_lan_lwip_diag.assert_line = (uint32_t)line;
    g_lan_lwip_diag.assert_count++;
    for (;;)
    {
    }
}

void lan_lwip_error(const char *msg, const char *file, int line)
{
    g_lan_lwip_diag.error_msg = msg;
    g_lan_lwip_diag.error_file = file;
    g_lan_lwip_diag.error_line = (uint32_t)line;
    g_lan_lwip_diag.error_count++;
}

/* Reclaim completed Tx descriptors: at most one ring per call, and any status other than "completed" (OK) or "completed
 * with a hardware error" (HW) ends the loop at once (no unbounded loop, every return value leaves it). */
static void lan_tx_reclaim_body(void);

void lan_tx_reclaim(void)
{
#if LAN_PROF
    uint32_t done = g_lan.tx_reclaimed + g_lan.tx_stale;

    LAN_PROF_ENTER(LAN_PROF_TX_RECLAIM);
    lan_tx_reclaim_body();
    if ((g_lan.tx_reclaimed + g_lan.tx_stale) == done)
    {
        LAN_PROF_RELABEL(LAN_PROF_TX_RECL_EMPTY);
    }
    LAN_PROF_LEAVE();
#else
    lan_tx_reclaim_body();
#endif
}

static void lan_tx_reclaim_body(void)
{
    uint32_t n;
    uint32_t i;
    LAN_PortStatus s;

    /* fast path of the per-turn call: no finished descriptor and no stale entry (lan_port_tx_done, one descriptor read) */
    if ((lan_port_tx_done() == 0U) && (g_tx_ref_n <= lan_port_tx_inflight()))
    {
        return;
    }
    n = lan_port_tx_ring();
    for (i = 0U; i < n; i++)
    {
        s = lan_port_tx_reclaim();
        if ((s != LAN_PORT_OK) && (s != LAN_PORT_HW))
        {
            break;
        }
        if (s == LAN_PORT_HW)
        {
            g_lan.tx_hw++;
        }
        g_lan.tx_reclaimed++;
        if (g_tx_ref_n != 0U)
        {
            lan_tx_ref_pop(); /* the oldest queued frame finished: its pbuf (if zero-copy) is free again */
        }
    }
    /* RATIONALE: ETH_Stop / ETH_Init drop every queued frame without returning it; the port then reports fewer frames in
     * flight than entries remain. The oldest entries are those dropped frames: the DMA no longer reads them. */
    while ((g_tx_ref_n != 0U) && (g_tx_ref_n > lan_port_tx_inflight()))
    {
        lan_tx_ref_pop();
        g_lan.tx_stale++;
    }
}

static LAN_PortStatus lan_tx_submit_prof(uint8_t *b, uint32_t l, uint8_t *b2, uint32_t l2)
{
    LAN_PortStatus s;

    LAN_PROF_ENTER(LAN_PROF_TX_SUBMIT);
    s = (b2 == NULL) ? lan_port_tx_submit(b, l) : lan_port_tx_submit2(b, l, b2, l2);
    LAN_PROF_LEAVE();
    return s;
}

static err_t lan_low_output_body(struct netif *n, struct pbuf *p);

static err_t lan_low_output(struct netif *n, struct pbuf *p)
{
    err_t e;

    LAN_PROF_ENTER(LAN_PROF_TX_LOW);
    e = lan_low_output_body(n, p);
    LAN_PROF_LEAVE();
    return e;
}

static err_t lan_low_output_body(struct netif *n, struct pbuf *p)
{
    uint8_t *slot;
    LAN_PortStatus s;
    uint32_t zc;
    uint32_t ring = lan_port_tx_ring();         /* read once per frame */
    uint32_t inflight = lan_port_tx_inflight(); /* read again only after a reclaim */

    /* RATIONALE: the application reclaims every turn (lan_tx_reclaim); here only when at most one descriptor is free (F4
     * fills all tx_count, the H7 driver tx_count - 1), so a burst of frames from one lwIP call does not probe the ring once
     * per frame (the probe found nothing most times) */
    /* also when entries outnumber the descriptors in flight (ETH_Stop / ETH_Init dropped the queue): the stale entries go
     * before a new one is added, so the entries never exceed the ring (<= LAN_TX_REF_MAX) */
    if (((inflight + 1U) >= ring) || (g_tx_ref_n > inflight))
    {
        lan_tx_reclaim();
        inflight = lan_port_tx_inflight();
    }
    if (p->tot_len > lan_port_max_frame())
    {
        return ERR_MEM;
    }
    /* RATIONALE: a netif set up for offload (lan_netif_init) whose MAC was initialised again without it would send frames
     * with zero checksums; refused and counted instead */
    if (((n->chksum_flags & NETIF_CHECKSUM_GEN_IP) == 0U) && (lan_port_tx_csum_offload() == 0U))
    {
        g_lan.tx_err++;
        return ERR_IF;
    }
    /* Zero-copy (one pbuf, or two, hold the whole frame in memory the DMA reads): the MAC sends the pbufs themselves; one
     * reference on the head keeps the chain; lan_tx_reclaim drops it when the descriptor finishes. lwIP does not rewrite a referenced TCP segment
     * (tcp_output_segment_busy); other callers must not change a pbuf they passed to the stack (lwIP rule for queued pbufs). */
    zc = ((ring <= LAN_TX_REF_MAX) && (lan_port_tx_zero_copy() != 0U)) ? 1U : 0U;
    if ((zc != 0U) && (lan_tx_zc_frame(p) != 0U))
    {
        s = (p->next == NULL) ? lan_tx_submit_prof((uint8_t *)p->payload, p->len, NULL, 0U)
                              : lan_tx_submit_prof((uint8_t *)p->payload, p->len, (uint8_t *)p->next->payload, p->next->len);
        if (s == LAN_PORT_OK)
        {
            pbuf_ref(p);
            lan_tx_ref_push(p);
            g_lan.tx_ok++;
            g_lan.tx_zc++;
            return ERR_OK;
        }
        if (s == LAN_PORT_FULL)
        {
            g_lan.tx_full++;
            return ERR_MEM;
        }
        g_lan.tx_err++; /* port not attached or MAC not running: nothing was queued */
        return ERR_IF;
    }
    /* RATIONALE: with every descriptor in use the slot of the next descriptor is still the buffer of the oldest queued frame
     * (the DMA may be reading it): nothing is copied there, the frame is refused as FULL before the copy */
    if (inflight >= ring)
    {
        g_lan.tx_full++;
        return ERR_MEM;
    }
    slot = lan_port_tx_slot();
    if (slot == NULL) /* port not attached, MAC not running or no free descriptor: nothing was copied or queued */
    {
        g_lan.tx_err++;
        return ERR_IF;
    }
    LAN_PROF_ENTER(LAN_PROF_TX_COPY);
    (void)pbuf_copy_partial(p, slot, p->tot_len, 0U);
    LAN_PROF_LEAVE();
    s = lan_tx_submit_prof(slot, p->tot_len, NULL, 0U);
    if (s == LAN_PORT_OK)
    {
        if (zc != 0U)
        {
            lan_tx_ref_push(NULL); /* keeps the entries in step with the descriptors (ring <= LAN_TX_REF_MAX: never full) */
        }
        g_lan.tx_ok++;
        return ERR_OK;
    }
    if (s == LAN_PORT_FULL)
    {
        g_lan.tx_full++;
    }
    else
    {
        g_lan.tx_err++;
    }
    return ERR_MEM;
}

err_t lan_netif_init(struct netif *n)
{
    if (n->state == NULL)
    {
        return ERR_ARG;
    }
    n->name[0] = 'e';
    n->name[1] = '0';
    n->output = etharp_output;
    n->linkoutput = lan_low_output;
    n->hwaddr_len = 6U;
    (void)memcpy(n->hwaddr, n->state, 6U);
    n->mtu = 1500U;
    n->flags = NETIF_FLAG_BROADCAST | NETIF_FLAG_ETHARP;
    /* Checksum offload (AIDP Campaign 2 IMP-010): when the MAC inserts the transmit checksums, lwIP leaves them at 0 (ICMP
     * over IPv4 must be 0x0000 for the MAC, RM0433 58.5.5); receive checksums are always checked by lwIP. Read once here:
     * attach the port and initialise the MAC with its offload setting before netif_add. */
    if (lan_port_tx_csum_offload() != 0U)
    {
        NETIF_SET_CHECKSUM_CTRL(n, NETIF_CHECKSUM_ENABLE_ALL & ~(NETIF_CHECKSUM_GEN_IP | NETIF_CHECKSUM_GEN_UDP |
                                                                 NETIF_CHECKSUM_GEN_TCP | NETIF_CHECKSUM_GEN_ICMP));
    }
    else
    {
        NETIF_SET_CHECKSUM_CTRL(n, NETIF_CHECKSUM_ENABLE_ALL);
    }
    return ERR_OK;
}

uint32_t lan_rx_service(struct netif *n, uint32_t budget)
{
    uint8_t *b = NULL;
    uint32_t len = 0U;
    uint32_t i;
    LAN_PortStatus s;
    struct pbuf *p;

    for (i = 0U; i < budget; i++)
    {
        LAN_PROF_ENTER(LAN_PROF_RX_POLL);
        /* fast path of the empty poll: lan_port_rx_ready reads one descriptor; the full poll only when a frame waits */
        s = (lan_port_rx_ready() != 0U) ? lan_port_rx_poll(&b, &len) : LAN_PORT_NONE;
        if (s == LAN_PORT_NONE)
        {
            LAN_PROF_RELABEL(LAN_PROF_RX_EMPTY);
            LAN_PROF_LEAVE();
            return 0U;
        }
        LAN_PROF_LEAVE();
        if ((s != LAN_PORT_OK) && (s != LAN_PORT_HW)) /* FATAL: the handle is unusable, nothing to release */
        {
            g_lan.rx_err++;
            return 0U;
        }
        if (s == LAN_PORT_OK)
        {
            g_lan.len_last = len;
            LAN_PROF_ENTER(LAN_PROF_RX_PBUF);
            p = lan_rx_pbuf(b, len);
            LAN_PROF_LEAVE();
            if (p != NULL)
            {
                /* Receive checksum offload (FINAL-001): only a frame the MAC verified skips the lwIP software checks, for this
                 * frame only (NO_SYS: n->input runs the whole receive path before it returns, then the flags are restored).
                 * A frame the MAC marked bad or did not check keeps the software checks: lwIP drops a bad one and counts it
                 * (fallback), so the engine verdict alone never drops or accepts a frame. */
                u16_t keep = n->chksum_flags;
                uint32_t cs = lan_port_rx_csum();
                err_t in_err;

                if (cs == LAN_RXCSUM_OK)
                {
                    NETIF_SET_CHECKSUM_CTRL(n, keep & (u16_t)~(NETIF_CHECKSUM_CHECK_IP | NETIF_CHECKSUM_CHECK_UDP |
                                                               NETIF_CHECKSUM_CHECK_TCP | NETIF_CHECKSUM_CHECK_ICMP));
                    g_lan.rx_csum_hw++;
                }
                else if (cs == LAN_RXCSUM_BAD)
                {
                    g_lan.rx_csum_bad++;
                }
                else
                {
                    /* not checked by the MAC: lwIP checks */
                }
                LAN_PROF_ENTER(LAN_PROF_STACK_IN);
                in_err = n->input(p, n);
                LAN_PROF_LEAVE();
                NETIF_SET_CHECKSUM_CTRL(n, keep);
                if (in_err == ERR_OK)
                {
                    g_lan.rx_ok++;
                }
                else
                {
                    (void)pbuf_free(p); /* refused by the stack: the pbuf is still ours */
                    g_lan.rx_drop++;
                }
            }
            else
            {
                g_lan.rx_drop++;
            }
        }
        else
        {
            g_lan.rx_err++;
        }
        LAN_PROF_ENTER(LAN_PROF_RX_REL);
        lan_port_rx_release();
        LAN_PROF_LEAVE();
    }
    return 1U; /* budget used up: more frames wait for the next turn */
}
