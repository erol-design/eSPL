/* Optional cycle profiler of the LAN receive / transmit path (LAN_PROF = 1). Family independent: the application supplies
 * the time source (lan_prof_now, e.g. the Cortex-M DWT cycle counter). With LAN_PROF = 0 (default) every hook is an empty
 * macro and nothing is compiled: no code, no RAM, no cycle.
 *
 * Model: exclusive time. The application opens a base section (LAN_PROF_IDLE) once; every LAN_PROF_ENTER pushes a section
 * and every LAN_PROF_LEAVE pops it. The cycles between two consecutive hook events are charged to the section on top of the
 * stack, so every cycle is charged to exactly one section and the sections add up to the elapsed time. The hook cost itself
 * is measured once (lan_prof_calibrate) and removed from the numbers lan_prof_snapshot returns: per call of a section
 * (its own enter / leave) and per child entered from it.
 *
 * Interrupt handlers are charged to the section they interrupt. Not reentrant: hooks only from one context (the lwIP
 * NO_SYS main loop). */
#ifndef LAN_PROF_H
#define LAN_PROF_H

#include <stdint.h>

#ifndef LAN_PROF
#define LAN_PROF 0
#endif

#ifdef __cplusplus
extern "C"
{
#endif

    /* Section ids used by the LAN layer; the application continues at LAN_PROF_APP. */
    enum
    {
        LAN_PROF_IDLE = 0,      /* base: application loop outside any other section */
        LAN_PROF_RX_POLL = 1,   /* lan_port_rx_poll that returned a frame (driver ETH_RxPoll) */
        LAN_PROF_RX_EMPTY = 2,  /* lan_port_rx_poll that found nothing (the idle poll cost) */
        LAN_PROF_RX_PBUF = 3,   /* pbuf for the received frame: zero-copy swap or copy */
        LAN_PROF_STACK_IN = 4,  /* netif->input: lwIP receive path, including the replies lwIP sends by itself */
        LAN_PROF_RX_REL = 5,    /* lan_port_rx_release */
        LAN_PROF_TX_LOW = 6,    /* lan_low_output (linkoutput) without the parts below */
        LAN_PROF_TX_COPY = 7,   /* copy of a frame into a Tx slot (no zero-copy) */
        LAN_PROF_TX_SUBMIT = 8, /* lan_port_tx_submit / submit2 (driver ETH_TxSubmit*) */
        LAN_PROF_TX_RECLAIM = 9, /* lan_tx_reclaim that returned or dropped frames, including their pbuf_free */
        LAN_PROF_TX_RECL_EMPTY = 10, /* lan_tx_reclaim that found nothing finished (the per-turn cost) */
        LAN_PROF_APP = 11       /* first id for the application */
    };

#define LAN_PROF_MAX 24U  /* section ids 0 .. LAN_PROF_MAX - 1 */
#define LAN_PROF_DEPTH 8U /* nesting depth; deeper ENTERs are counted in g_lan_prof_overflow and ignored */

#if LAN_PROF
    /* Supplied by the application: a free-running 32-bit cycle counter. */
    uint32_t lan_prof_now(void);

    void lan_prof_enter(uint32_t id);
    void lan_prof_leave(void);
    void lan_prof_relabel(uint32_t id); /* the open section is charged to id from its start on */
    /* Clears all counters, opens LAN_PROF_IDLE as the base section and measures the hook cost (call once at start). */
    void lan_prof_calibrate(void);
    /* Copies the cycles (hook cost removed) and calls of sections 0 .. n - 1 since the last snapshot, then clears them;
     * returns the elapsed cycles of the period. cyc / calls may be NULL. */
    uint32_t lan_prof_snapshot(uint32_t *cyc, uint32_t *calls, uint32_t n);
    extern volatile uint32_t g_lan_prof_overflow;

#define LAN_PROF_ENTER(id) lan_prof_enter(id)
#define LAN_PROF_LEAVE() lan_prof_leave()
#define LAN_PROF_RELABEL(id) lan_prof_relabel(id)
#else
#define LAN_PROF_ENTER(id) ((void)0)
#define LAN_PROF_LEAVE() ((void)0)
#define LAN_PROF_RELABEL(id) ((void)0)
#endif

#ifdef __cplusplus
}
#endif

#endif /* LAN_PROF_H */
