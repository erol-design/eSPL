/* Minimal DP83848 PHY helper for the Autometry F4 ETH driver (application side: the driver itself carries MDIO only). All register access goes through ETH_MdioRead / ETH_MdioWrite.
 *
 * Register facts used here (DP83848 datasheet, TI SNOSAT3; IEEE 802.3 clause 22 for registers 0..6):
 *   0x00 BMCR    bit 15 reset (self-clearing), bit 13 speed select, bit 12 auto-negotiation enable, bit 11 power down,
 *                bit 10 isolate, bit 9 restart auto-negotiation (self-clearing), bit 8 duplex
 *   0x01 BMSR    bit 5 auto-negotiation complete, bit 2 link status (latched low: read twice)
 *   0x02 PHYIDR1 0x2000 (OUI bits 3..18)
 *   0x03 PHYIDR2 0x5C9x (OUI bits 19..24 = 010111, model 0x09, revision in bits 3:0)
 *   0x04 ANAR    advertisement (bit 8 100BASE-TX FD, 7 100BASE-TX, 6 10BASE-T FD, 5 10BASE-T, 4:0 selector 00001)
 *   0x10 PHYSTS  bit 0 link status (not latched), bit 1 speed status (1 = 10 Mbit/s), bit 2 duplex status (1 = full),
 *                bit 4 auto-negotiation complete
 *   0x17 RBR     bit 5 RMII mode (strap)
 *   0x19 PHYCR   bits 4:0 PHY address (strap)
 * Seen on an STM32F407 board: ID 0x2000 / 0x5C90, RMII mode, 100 Mbit/s full duplex. Verify the values against the data
 * sheet of the fitted part (DP83848C / I / J ...).
 * Note (DP83848 datasheet, PHY address strap): address 0 puts the PHY into isolate mode after reset; a PHY found at
 * address 0 is reported. */
#ifndef ETH_PHY_DP83848_H
#define ETH_PHY_DP83848_H

#include <stdint.h>
#include "stm32f4xx_eth.h"

#define PHY_REG_BMCR 0x00U
#define PHY_REG_BMSR 0x01U
#define PHY_REG_ID1 0x02U
#define PHY_REG_ID2 0x03U
#define PHY_REG_ANAR 0x04U
#define PHY_REG_PHYSTS 0x10U
#define PHY_REG_RBR 0x17U
#define PHY_REG_PHYCR 0x19U

#define PHY_BMCR_RESET 0x8000U
#define PHY_BMCR_ANEN 0x1000U
#define PHY_BMCR_PWRDOWN 0x0800U
#define PHY_BMCR_ISOLATE 0x0400U
#define PHY_BMCR_ANRESTART 0x0200U
#define PHY_BMSR_ANDONE 0x0020U
#define PHY_BMSR_LINK 0x0004U
#define PHY_PHYSTS_LINK 0x0001U
#define PHY_PHYSTS_SPEED10 0x0002U
#define PHY_PHYSTS_FULL 0x0004U
#define PHY_PHYSTS_ANDONE 0x0010U

#define DP83848_ID1 0x2000U
#define DP83848_ID2 0x5C90U
#define DP83848_ID2_MASK 0xFFF0U /* revision nibble ignored */

#define PHY_NONE 32U

typedef struct
{
    uint32_t found;     /* number of addresses that answered with a plausible ID */
    uint32_t first;     /* first answering address, PHY_NONE if none */
    uint16_t id1;       /* ID of the first answering address */
    uint16_t id2;
    uint32_t mdio_err;  /* MDIO calls that did not return SPL_OK */
    uint32_t mask;      /* bit n set: address n answered */
} Phy_Scan;

/* Provided by the application: free-running millisecond counter (32 bit, may wrap), for example the one behind the lwIP
 * sys_now(). Used by Phy_Reset only. It must be running: Phy_Reset cannot end when the counter stands still. */
uint32_t Phy_GetMs(void);

/* Reads PHYIDR1 / PHYIDR2 at every address 0..31. An address answers when both reads succeed and ID1 is neither 0x0000
 * nor 0xFFFF (an MDIO line without PHY reads all ones through the pull-up). */
void Phy_ScanBus(const ETH_Handle *h, Phy_Scan *res);
/* 1 when id1 / id2 are a DP83848 (revision ignored) */
uint32_t Phy_IsDp83848(uint16_t id1, uint16_t id2);
/* BMCR reset, then poll the self-clearing reset bit every ms until it reads 0, at most timeout_ms (below 2^31). Blocking.
 * SPL_OK and *took_ms, SPL_ERR_TIMEOUT (bit still set or never readable), or the MDIO status of the write. */
SPL_Status Phy_Reset(const ETH_Handle *h, uint32_t phy, uint32_t timeout_ms, uint32_t *took_ms);
/* BMCR = auto-negotiation enable + restart */
SPL_Status Phy_AnRestart(const ETH_Handle *h, uint32_t phy);
/* PHYSTS: 1 link up (speed / duplex written), 0 link down, -1 MDIO error (outputs untouched) */
int32_t Phy_Link(const ETH_Handle *h, uint32_t phy, uint32_t *speed_mbps, uint32_t *full_duplex, uint16_t *physts);

#endif /* ETH_PHY_DP83848_H */
