/* eSPL LAN / lwIP quick start, STM32F407 with a DP83848 RMII PHY (single file).
 * Clock: ST SystemInit (HSE 25 MHz -> 168 MHz). Board 192.168.50.2/24.
 * ping, UDP echo on port 7000 (+ "tick" once a second to the last sender), TCP echo on port 7001.
 * Set-up, pins and the ST files that are needed: README.md of this folder.
 * Build tested only (Arm Compiler 6.22); not yet run on a board in this form. */
#include <string.h>
#include "stm32f4xx.h"
#include "stm32f4xx_gpio.h"
#include "stm32f4xx_rcc.h"
#include "stm32f4xx_rng.h"
#include "stm32f4xx_eth.h"
#include "eth_phy_dp83848.h"
#include "lan_netif.h"
#include "lan_port.h"
#include "lan_rand.h"
#include "lwip/init.h"
#include "lwip/netif.h"
#include "lwip/timeouts.h"
#include "lwip/udp.h"
#include "lwip/tcp.h"
#include "netif/ethernet.h"

#define NDESC 8U
#define BUFSZ 1536U

/* ---- ETH DMA memory: must be in SRAM1 / SRAM2 (0x20000000 ..); the ETH DMA cannot reach the CCM RAM ---- */
typedef struct
{
    ETH_Desc tx[NDESC];
    ETH_Desc rx[NDESC];
    uint8_t rxb[NDESC][BUFSZ];
    uint8_t txb[NDESC][BUFSZ];
} EthMem;
static EthMem g_mem __attribute__((aligned(4)));
static ETH_Handle g_eth;
static struct netif g_nif;
static uint8_t g_mac[6] = {0x02U, 0x00U, 0x00U, 0x00U, 0x00U, 0x01U}; /* make it unique per board */
static uint32_t g_phy;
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
uint32_t Phy_GetMs(void)
{
    return g_ms;
}

/* ---- hardware ---- */
static void PinAf11(GPIO_TypeDef *port, uint8_t pin)
{
    GPIO_InitTypeDef g;

    GPIO_PinAFConfig(port, pin, GPIO_AF_ETH);
    GPIO_StructInit(&g);
    g.GPIO_Pin = (uint32_t)1U << pin;
    g.GPIO_Mode = GPIO_Mode_AF;
    g.GPIO_Speed = GPIO_Speed_100MHz;
    g.GPIO_OType = GPIO_OType_PP;
    g.GPIO_PuPd = GPIO_PuPd_NOPULL;
    GPIO_Init(port, &g);
}

static void Pins(void)
{
    RCC_AHB1PeriphClockCmd(RCC_AHB1Periph_GPIOA | RCC_AHB1Periph_GPIOB | RCC_AHB1Periph_GPIOC, ENABLE);
    PinAf11(GPIOA, GPIO_PinSource1); /* REF_CLK, 50 MHz from the PHY or its oscillator */
    PinAf11(GPIOA, GPIO_PinSource2); /* MDIO */
    PinAf11(GPIOA, GPIO_PinSource7); /* CRS_DV */
    PinAf11(GPIOC, GPIO_PinSource1); /* MDC */
    PinAf11(GPIOC, GPIO_PinSource4); /* RXD0 */
    PinAf11(GPIOC, GPIO_PinSource5); /* RXD1 */
    /* many boards use PG11 TX_EN, PG13 TXD0, PG14 TXD1 instead: change these three lines and enable GPIOG */
    PinAf11(GPIOB, GPIO_PinSource11); /* TX_EN */
    PinAf11(GPIOB, GPIO_PinSource12); /* TXD0 */
    PinAf11(GPIOB, GPIO_PinSource13); /* TXD1 */
}

/* The order matters: RMII is selected while the MAC is in reset and its clocks are off. */
static SPL_Status MacClocks(void)
{
    SPL_Status st;

    RCC_APB2PeriphClockCmd(RCC_APB2Periph_SYSCFG, ENABLE);
    RCC_AHB1PeriphClockCmd(RCC_AHB1Periph_ETH_MAC | RCC_AHB1Periph_ETH_MAC_Tx | RCC_AHB1Periph_ETH_MAC_Rx, DISABLE);
    RCC_AHB1PeriphResetCmd(RCC_AHB1Periph_ETH_MAC, ENABLE);
    st = ETH_SelectRmii();
    RCC_AHB1PeriphResetCmd(RCC_AHB1Periph_ETH_MAC, DISABLE);
    RCC_AHB1PeriphClockCmd(RCC_AHB1Periph_ETH_MAC | RCC_AHB1Periph_ETH_MAC_Tx | RCC_AHB1Periph_ETH_MAC_Rx, ENABLE);
    return st;
}

static SPL_Status MacInit(void)
{
    ETH_Config c;

    (void)memset(&c, 0, sizeof(c));
    (void)memcpy(c.mac, g_mac, 6U);
    c.hclk_hz = SystemCoreClock; /* HCLK = SYSCLK with the ST SystemInit */
    c.poll_budget = 4000000UL;
    c.tx_ring = g_mem.tx;
    c.tx_count = NDESC;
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
    uint32_t speed = 0U;
    uint32_t full = 0U;
    uint16_t physts = 0U;
    int32_t link;

    if (g_reinit != 0U) /* the last ETH_Stop failed: reset the MAC first, MDIO needs an initialised handle */
    {
        (void)ETH_Abort(&g_eth);
        if (MacInit() != SPL_OK)
        {
            return; /* tried again at the next poll */
        }
        g_reinit = 0U;
    }
    link = Phy_Link(&g_eth, g_phy, &speed, &full, &physts);
    if ((link > 0) && (g_running == 0U))
    {
        if ((ETH_SetLink(&g_eth, speed, full) == SPL_OK) && (ETH_Start(&g_eth) == SPL_OK))
        {
            g_running = 1U;
            netif_set_link_up(&g_nif);
        }
    }
    else if ((link == 0) && (g_running != 0U))
    {
        g_reinit = (ETH_Stop(&g_eth) != SPL_OK) ? 1U : 0U;
        g_running = 0U;
        netif_set_link_down(&g_nif);
    }
    else
    {
        /* nothing to do, or the PHY did not answer (link < 0) */
    }
}

/* returns 0 on success */
static int Lan_Start(void)
{
    ip4_addr_t ip, mask, gw;
    Phy_Scan scan;
    uint32_t ms;

    if ((RCC->CFGR & RCC_CFGR_SWS) != RCC_CFGR_SWS_PLL)
    {
        return 1; /* SystemInit did not reach the PLL: no crystal, or HSE not started */
    }
    if (lan_port_attach(&g_eth, &g_mem.txb[0][0], BUFSZ) != LAN_PORT_OK)
    {
        return 2;
    }
    Pins();
    if ((MacClocks() != SPL_OK) || (MacInit() != SPL_OK))
    {
        return 3; /* typical cause: no 50 MHz RMII reference clock on PA1 */
    }
    Phy_ScanBus(&g_eth, &scan);
    if ((scan.first == PHY_NONE) || (Phy_IsDp83848(scan.id1, scan.id2) == 0U))
    {
        return 4; /* no PHY, or another type */
    }
    g_phy = scan.first;
    if ((Phy_Reset(&g_eth, g_phy, 500U, &ms) != SPL_OK) || (Phy_AnRestart(&g_eth, g_phy) != SPL_OK))
    {
        return 5;
    }

    RCC_AHB2PeriphClockCmd(RCC_AHB2Periph_RNG, ENABLE); /* RNG: needed for the TCP initial sequence number */
    RNG_Cmd(ENABLE);
    if (lan_rand_init() != 0)
    {
        return 6; /* typical cause: PLL48CLK is not 48 MHz */
    }

    lwip_init();
    IP4_ADDR(&ip, 192, 168, 50, 2);
    IP4_ADDR(&mask, 255, 255, 255, 0);
    IP4_ADDR(&gw, 192, 168, 50, 1);
    if (netif_add(&g_nif, &ip, &mask, &gw, g_mac, lan_netif_init, ethernet_input) == NULL)
    {
        return 7;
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

    SystemCoreClockUpdate();
    (void)SysTick_Config(SystemCoreClock / 1000UL);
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
