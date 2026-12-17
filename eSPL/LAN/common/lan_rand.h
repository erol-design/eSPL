/* Random numbers for the lwIP stack, family independent (no SPL or device header): LWIP_RAND and the RFC 6528 TCP initial
 * sequence number (LWIP-012, LWIP-013 T6; eSPL issues #228, #229, #344).
 *
 * The entropy comes from the family port (lan_port_random, e.g. the H7 RNG). lan_rand_init draws a 128-bit secret once;
 * TCP / DHCP / DNS must not be started when it fails (the ISN would be predictable). */
#ifndef LAN_RAND_H
#define LAN_RAND_H

#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

    typedef struct
    {
        uint32_t init_ok;   /* 1 after a successful lan_rand_init */
        uint32_t rng_fail;  /* lan_port_random failures (lan_rand then falls back to the keyed generator) */
        uint32_t isn_count; /* initial sequence numbers handed out */
    } LAN_RandStats;

    extern LAN_RandStats g_lan_rand;

    /* Family port: one 32-bit word from a hardware random source. Returns 0 on success. */
    int lan_port_random(uint32_t *out);

    /* Draws the secret key. Returns 0 on success, -1 when the hardware source failed (key not set). */
    int lan_rand_init(void);

    /* LWIP_RAND: a hardware random word; if the source fails, a keyed SipHash of a counter (counted in rng_fail). */
    uint32_t lan_rand(void);

    /* RFC 6528: ISN = M + F(local ip, local port, remote ip, remote port, secret); M = now_ms * 250 (a 4 us clock),
     * F = SipHash-2-4 keyed with the secret, low 32 bits. Addresses in network byte order as stored by lwIP. */
    uint32_t lan_tcp_isn_u32(uint32_t local_ip, uint16_t local_port, uint32_t remote_ip, uint16_t remote_port,
                             uint32_t now_ms);

    /* SipHash-2-4 (Aumasson, Bernstein), 64-bit result; exported for the host test vectors. */
    uint64_t lan_siphash24(const uint8_t key[16], const uint8_t *msg, uint32_t len);

#ifdef __cplusplus
}
#endif

#endif /* LAN_RAND_H */
