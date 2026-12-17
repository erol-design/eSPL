/* Random numbers for the lwIP stack (see lan_rand.h). */
#include <string.h>
#include "lan_rand.h"

LAN_RandStats g_lan_rand;

static uint8_t g_key[16];
static uint32_t g_ctr;

static uint64_t Rotl(uint64_t x, uint32_t b)
{
    return (x << b) | (x >> (64U - b));
}

static uint64_t Load64(const uint8_t *p)
{
    uint64_t v = 0U;
    uint32_t i;

    for (i = 0U; i < 8U; i++)
    {
        v |= ((uint64_t)p[i]) << (8U * i);
    }
    return v;
}

#define SIP_ROUND()                                                                                                     \
    do                                                                                                                  \
    {                                                                                                                   \
        v0 += v1;                                                                                                       \
        v1 = Rotl(v1, 13U);                                                                                             \
        v1 ^= v0;                                                                                                       \
        v0 = Rotl(v0, 32U);                                                                                             \
        v2 += v3;                                                                                                       \
        v3 = Rotl(v3, 16U);                                                                                             \
        v3 ^= v2;                                                                                                       \
        v0 += v3;                                                                                                       \
        v3 = Rotl(v3, 21U);                                                                                             \
        v3 ^= v0;                                                                                                       \
        v2 += v1;                                                                                                       \
        v1 = Rotl(v1, 17U);                                                                                             \
        v1 ^= v2;                                                                                                       \
        v2 = Rotl(v2, 32U);                                                                                             \
    } while (0)

uint64_t lan_siphash24(const uint8_t key[16], const uint8_t *msg, uint32_t len)
{
    uint64_t k0 = Load64(key);
    uint64_t k1 = Load64(&key[8]);
    uint64_t v0 = 0x736f6d6570736575ULL ^ k0;
    uint64_t v1 = 0x646f72616e646f6dULL ^ k1;
    uint64_t v2 = 0x6c7967656e657261ULL ^ k0;
    uint64_t v3 = 0x7465646279746573ULL ^ k1;
    uint64_t b = ((uint64_t)len) << 56;
    uint32_t off = 0U;
    uint32_t i;

    while ((len - off) >= 8U)
    {
        uint64_t m = Load64(&msg[off]);
        v3 ^= m;
        SIP_ROUND();
        SIP_ROUND();
        v0 ^= m;
        off += 8U;
    }
    for (i = 0U; i < (len - off); i++)
    {
        b |= ((uint64_t)msg[off + i]) << (8U * i);
    }
    v3 ^= b;
    SIP_ROUND();
    SIP_ROUND();
    v0 ^= b;
    v2 ^= 0xffU;
    SIP_ROUND();
    SIP_ROUND();
    SIP_ROUND();
    SIP_ROUND();
    return v0 ^ v1 ^ v2 ^ v3;
}

int lan_rand_init(void)
{
    uint32_t w;
    uint32_t i;

    g_lan_rand.init_ok = 0U;
    for (i = 0U; i < 4U; i++)
    {
        if (lan_port_random(&w) != 0)
        {
            g_lan_rand.rng_fail++;
            (void)memset(g_key, 0, sizeof(g_key));
            return -1;
        }
        (void)memcpy(&g_key[4U * i], &w, 4U);
    }
    g_lan_rand.init_ok = 1U;
    return 0;
}

uint32_t lan_rand(void)
{
    uint32_t w;
    uint8_t m[4];

    if (lan_port_random(&w) == 0)
    {
        return w;
    }
    g_lan_rand.rng_fail++;
    g_ctr++;
    (void)memcpy(m, &g_ctr, sizeof(m));
    return (uint32_t)lan_siphash24(g_key, m, sizeof(m));
}

uint32_t lan_tcp_isn_u32(uint32_t local_ip, uint16_t local_port, uint32_t remote_ip, uint16_t remote_port, uint32_t now_ms)
{
    uint8_t m[12];

    (void)memcpy(&m[0], &local_ip, 4U);
    (void)memcpy(&m[4], &remote_ip, 4U);
    (void)memcpy(&m[8], &local_port, 2U);
    (void)memcpy(&m[10], &remote_port, 2U);
    g_lan_rand.isn_count++;
    return (now_ms * 250U) + (uint32_t)lan_siphash24(g_key, m, sizeof(m));
}
