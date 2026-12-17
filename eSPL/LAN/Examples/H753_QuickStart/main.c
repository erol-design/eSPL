/* eSPL LAN / lwIP quick start, NUCLEO-H753ZI (single file).
 * After reset clock (HSI 64 MHz), caches off: no PLL and no MPU set-up needed. Board 192.168.50.2/24.
 * ping, UDP echo on port 7000 (+ "tick" once a second to the last sender), TCP echo on port 7001.
 * Build tested only (Arm Compiler 6.22); not yet run on the board. */
#include <string.h>
#include "stm32h7_eth.h"
#include "stm32h7_gpio.h"
#include "stm32h7_rcc.h"
#include "stm32h7_rng.h"
#include "lan_netif.h"
#include "lan_port.h"
#include "lan_rand.h"
#include "lwip/init.h"
#include "lwip/netif.h"
#include "lwip/timeouts.h"
#include "lwip/udp.h"
#include "lwip/tcp.h"
#include "netif/ethernet.h"

#define HCLK_HZ 64000000UL
#define NDESC 8U
#define BUFSZ 1536U

/* ---- ETH DMA memory: AXI SRAM (the ETH DMA cannot reach DTCM) ---- */
typedef struct
{
    ETH_Desc tx[NDESC];
    ETH_Desc rx[NDESC];
    uint8_t rxb[NDESC][BUFSZ];
    uint8_t txb[NDESC][BUFSZ];
} EthMem;
static EthMem g_mem __attribute__((section(".ARM.__at_0x24000000"), aligned(32)));
static const uint8_t *g_cookie[NDESC];
static ETH_Handle g_eth;
static struct netif g_nif;
static uint8_t g_mac[6] = {0x02U, 0x00U, 0x00U, 0x00U, 0x00U, 0x01U}; /* make it unique per board */
static uint32_t g_phy = 32U;
static uint32_t g_running;
static uint32_t g_reinit;

/* ---- time base ---- */
static volatile uint32_t g_ms;
void SysTick_Handler(void);
void SysTick_Handler(void)
{
    g_ms++;
}
u32_t sys_now(void);
u32_t sys_now(void)
{
    return g_ms;
}
static void DelayMs(uint32_t ms)
{
    uint32_t t = g_ms;

    while ((g_ms - t) <= ms)
    {
    }
}

/* ---- hardware ---- */
static void Pins(void)
{
    GPIO_InitTypeDef g;

    (void)RCC_EnablePeriphClock(RCC_PERIPH_GPIOA);
    (void)RCC_EnablePeriphClock(RCC_PERIPH_GPIOB);
    (void)RCC_EnablePeriphClock(RCC_PERIPH_GPIOC);
    (void)RCC_EnablePeriphClock(RCC_PERIPH_GPIOG);
    (void)GPIO_StructInit(&g);
    g.mode = GPIO_MODE_AF;
    g.otype = GPIO_OTYPE_PP;
    g.speed = GPIO_SPEED_VERY_HIGH;
    g.pull = GPIO_PULL_NONE;
    g.alternate = 11U;
    g.pins = 0x0086U; /* PA1 REF_CLK, PA2 MDIO, PA7 CRS_DV */
    (void)GPIO_Init(GPIOA, &g);
    g.pins = 0x2000U; /* PB13 TXD1 */
    (void)GPIO_Init(GPIOB, &g);
    g.pins = 0x0032U; /* PC1 MDC, PC4 RXD0, PC5 RXD1 */
    (void)GPIO_Init(GPIOC, &g);
    g.pins = 0x2800U; /* PG11 TX_EN, PG13 TXD0 */
    (void)GPIO_Init(GPIOG, &g);
}

static SPL_Status MacInit(void)
{
    ETH_Config c;

    (void)memset(&g_mem, 0, sizeof(g_mem));
    (void)memset(&c, 0, sizeof(c));
    (void)memcpy(c.mac, g_mac, 6U);
    c.hclk_hz = HCLK_HZ;
    c.poll_budget = 1000000UL;
    c.tx_ring = g_mem.tx;
    c.tx_count = NDESC;
    c.tx_cookie = g_cookie;
    c.rx_ring = g_mem.rx;
    c.rx_count = NDESC;
    c.rx_buf = &g_mem.rxb[0][0];
    c.rx_buf_size = BUFSZ;
    c.offload = ETH_OFFLOAD_TX_CSUM | ETH_OFFLOAD_RX_CSUM;
    return ETH_Init(&g_eth, &c);
}

/* follow the cable: call every 250 ms */
static void LinkPoll(void)
{
    uint16_t bsr = 0U;
    uint16_t scsr = 0U;
    uint32_t link;
    uint32_t mode;

    /* BSR link bit is latched low: read twice */
    if ((ETH_MdioRead(&g_eth, g_phy, 1U, &bsr) != SPL_OK) || (ETH_MdioRead(&g_eth, g_phy, 1U, &bsr) != SPL_OK) ||
        (bsr == 0xFFFFU))
    {
        return;
    }
    link = ((bsr & 0x0004U) != 0U) ? 1U : 0U;
    if ((link != 0U) && (g_running == 0U))
    {
        if (g_reinit != 0U)
        {
            (void)ETH_Abort(&g_eth);
            if (MacInit() != SPL_OK)
            {
                return;
            }
            g_reinit = 0U;
        }
        /* LAN8742A register 31 bits 4:2: 1 = 10 half, 5 = 10 full, 2 = 100 half, 6 = 100 full */
        if (ETH_MdioRead(&g_eth, g_phy, 31U, &scsr) != SPL_OK)
        {
            return;
        }
        mode = ((uint32_t)scsr >> 2) & 7U;
        if ((mode != 1U) && (mode != 5U) && (mode != 2U) && (mode != 6U))
        {
            return;
        }
        if ((ETH_SetLink(&g_eth, ((mode & 2U) != 0U) ? 100U : 10U, ((mode & 4U) != 0U) ? 1U : 0U) == SPL_OK) &&
            (ETH_Start(&g_eth) == SPL_OK))
        {
            g_running = 1U;
            netif_set_link_up(&g_nif);
        }
    }
    else if ((link == 0U) && (g_running != 0U))
    {
        g_reinit = (ETH_Stop(&g_eth) != SPL_OK) ? 1U : 0U;
        g_running = 0U;
        netif_set_link_down(&g_nif);
    }
    else
    {
        /* nothing to do */
    }
}

/* returns 0 on success */
static int Lan_Start(void)
{
    ip4_addr_t ip, mask, gw;
    uint32_t a;
    uint16_t id1 = 0U;

    if (lan_port_attach(&g_eth, &g_mem.txb[0][0], BUFSZ) != LAN_PORT_OK)
    {
        return 1;
    }
    Pins();
    (void)RCC_EnablePeriphClock(RCC_PERIPH_SYSCFG);
    (void)ETH_SelectRmii(); /* before the ETH clocks are enabled */
    (void)RCC_EnablePeriphClock(RCC_PERIPH_ETH1MAC);
    (void)RCC_EnablePeriphClock(RCC_PERIPH_ETH1TX);
    (void)RCC_EnablePeriphClock(RCC_PERIPH_ETH1RX);
    if (MacInit() != SPL_OK)
    {
        return 2; /* typical cause: no RMII reference clock from the PHY */
    }
    for (a = 0U; (a < 32U) && (g_phy == 32U); a++)
    {
        if ((ETH_MdioRead(&g_eth, a, 2U, &id1) == SPL_OK) && (id1 == 0x0007U))
        {
            g_phy = a;
        }
    }
    if (g_phy == 32U)
    {
        return 3;
    }
    (void)ETH_MdioWrite(&g_eth, g_phy, 0U, 0x8000U); /* PHY reset */
    DelayMs(250U);
    (void)ETH_MdioWrite(&g_eth, g_phy, 0U, 0x1200U); /* auto-negotiation */

    (void)RCC_StartOsc(RCC_OSC_HSI48); /* RNG: needed for the TCP initial sequence number */
    DelayMs(2U);
    (void)RCC_EnablePeriphClock(RCC_PERIPH_RNG);
    (void)RCC_SetRngKernelSource(RCC_RNGSRC_HSI48);
    (void)RNG_Enable();
    if (lan_rand_init() != 0)
    {
        return 4;
    }

    lwip_init();
    IP4_ADDR(&ip, 192, 168, 50, 2);
    IP4_ADDR(&mask, 255, 255, 255, 0);
    IP4_ADDR(&gw, 192, 168, 50, 1);
    if (netif_add(&g_nif, &ip, &mask, &gw, g_mac, lan_netif_init, ethernet_input) == NULL)
    {
        return 5;
    }
    netif_set_default(&g_nif);
    netif_set_up(&g_nif);
    netif_set_link_down(&g_nif);
    return 0;
}

/* call on every turn of the main loop */
static void Lan_Poll(void)
{
    static uint32_t t_link;

    if (g_running != 0U)
    {
        (void)lan_rx_service(&g_nif, 4U); /* the receive callbacks run inside this call */
        lan_tx_reclaim();
    }
    sys_check_timeouts();
    if ((sys_now() - t_link) >= 250U)
    {
        t_link = sys_now();
        LinkPoll();
    }
}

/* ---- UDP: echo and periodic send ---- */
static struct udp_pcb *g_udp;
static ip_addr_t g_peer;
static u16_t g_peer_port;

static err_t Udp_Send(const void *data, u16_t len, const ip_addr_t *addr, u16_t port)
{
    struct pbuf *p = pbuf_alloc(PBUF_TRANSPORT, len, PBUF_RAM);
    err_t e;

    if (p == NULL)
    {
        return ERR_MEM;
    }
    (void)memcpy(p->payload, data, len);
    e = udp_sendto(g_udp, p, addr, port);
    (void)pbuf_free(p);
    return e;
}

static void Udp_Recv(void *arg, struct udp_pcb *pcb, struct pbuf *p, const ip_addr_t *addr, u16_t port)
{
    (void)arg;
    ip_addr_set(&g_peer, addr);
    g_peer_port = port;
    (void)udp_sendto(pcb, p, addr, port); /* echo */
    (void)pbuf_free(p);
}

/* ---- TCP: echo server ---- */
static err_t Tcp_Recv(void *arg, struct tcp_pcb *pcb, struct pbuf *p, err_t err)
{
    struct pbuf *q;

    (void)arg;
    (void)err;
    if (p == NULL) /* the peer closed */
    {
        tcp_recv(pcb, NULL);
        if (tcp_close(pcb) != ERR_OK)
        {
            tcp_abort(pcb);
            return ERR_ABRT;
        }
        return ERR_OK;
    }
    if ((tcp_sndbuf(pcb) < p->tot_len) || ((tcp_sndqueuelen(pcb) + pbuf_clen(p)) >= TCP_SND_QUEUELEN))
    {
        return ERR_MEM; /* do not free: lwIP offers the same data again later */
    }
    for (q = p; q != NULL; q = q->next)
    {
        if (tcp_write(pcb, q->payload, q->len, TCP_WRITE_FLAG_COPY) != ERR_OK)
        {
            (void)pbuf_free(p);
            tcp_abort(pcb);
            return ERR_ABRT;
        }
    }
    tcp_recved(pcb, p->tot_len);
    (void)pbuf_free(p);
    (void)tcp_output(pcb);
    return ERR_OK;
}

static err_t Tcp_Accept(void *arg, struct tcp_pcb *pcb, err_t err)
{
    (void)arg;
    if ((err != ERR_OK) || (pcb == NULL))
    {
        return ERR_VAL;
    }
    ip_set_option(pcb, SOF_KEEPALIVE);
    tcp_recv(pcb, Tcp_Recv);
    return ERR_OK;
}

static int App_Start(void)
{
    struct tcp_pcb *t;

    g_udp = udp_new();
    if ((g_udp == NULL) || (udp_bind(g_udp, IP_ANY_TYPE, 7000U) != ERR_OK))
    {
        return 1;
    }
    udp_recv(g_udp, Udp_Recv, NULL);
    t = tcp_new();
    if ((t == NULL) || (tcp_bind(t, IP_ANY_TYPE, 7001U) != ERR_OK))
    {
        return 2;
    }
    t = tcp_listen(t);
    if (t == NULL)
    {
        return 3;
    }
    tcp_accept(t, Tcp_Accept);
    return 0;
}

volatile int g_boot_error; /* watch in the debugger: 0 = started */

int main(void)
{
    uint32_t t_tick = 0U;

    (void)SysTick_Config(HCLK_HZ / 1000UL);
    g_boot_error = Lan_Start();
    if (g_boot_error == 0)
    {
        g_boot_error = 10 * App_Start();
    }
    if (g_boot_error != 0)
    {
        for (;;)
        {
        }
    }
    for (;;)
    {
        Lan_Poll();
        if ((g_peer_port != 0U) && ((sys_now() - t_tick) >= 1000U))
        {
            t_tick = sys_now();
            (void)Udp_Send("tick\n", 5U, &g_peer, g_peer_port);
        }
    }
}
