/* DP83848 PHY helper (see eth_phy_dp83848.h for the register facts and their source). */
#include "eth_phy_dp83848.h"

/* at least 1 ms: waits for two counter steps */
static void Phy_Delay1Ms(void)
{
    uint32_t t0 = Phy_GetMs();

    while ((uint32_t)(Phy_GetMs() - t0) < 2U)
    {
    }
}

void Phy_ScanBus(const ETH_Handle *h, Phy_Scan *res)
{
    uint32_t a;

    res->found = 0U;
    res->first = PHY_NONE;
    res->id1 = 0U;
    res->id2 = 0U;
    res->mdio_err = 0U;
    res->mask = 0U;
    for (a = 0U; a < 32U; a++)
    {
        uint16_t id1 = 0U;
        uint16_t id2 = 0U;

        if ((ETH_MdioRead(h, a, PHY_REG_ID1, &id1) != SPL_OK) || (ETH_MdioRead(h, a, PHY_REG_ID2, &id2) != SPL_OK))
        {
            res->mdio_err++;
            continue;
        }
        if ((id1 == 0x0000U) || (id1 == 0xFFFFU))
        {
            continue;
        }
        res->found++;
        res->mask |= (1UL << a);
        if (res->first == PHY_NONE)
        {
            res->first = a;
            res->id1 = id1;
            res->id2 = id2;
        }
    }
}

uint32_t Phy_IsDp83848(uint16_t id1, uint16_t id2)
{
    return ((id1 == DP83848_ID1) && ((id2 & DP83848_ID2_MASK) == DP83848_ID2)) ? 1U : 0U;
}

SPL_Status Phy_Reset(const ETH_Handle *h, uint32_t phy, uint32_t timeout_ms, uint32_t *took_ms)
{
    uint32_t t0 = Phy_GetMs();
    uint16_t v = PHY_BMCR_RESET;
    SPL_Status st = ETH_MdioWrite(h, phy, PHY_REG_BMCR, PHY_BMCR_RESET);

    if (st != SPL_OK)
    {
        return st;
    }
    /* the bit is read, not assumed (bounded by timeout_ms) */
    while ((uint32_t)(Phy_GetMs() - t0) < timeout_ms)
    {
        Phy_Delay1Ms();
        if ((ETH_MdioRead(h, phy, PHY_REG_BMCR, &v) == SPL_OK) && ((v & PHY_BMCR_RESET) == 0U))
        {
            *took_ms = Phy_GetMs() - t0;
            return SPL_OK;
        }
    }
    *took_ms = Phy_GetMs() - t0;
    return SPL_ERR_TIMEOUT;
}

SPL_Status Phy_AnRestart(const ETH_Handle *h, uint32_t phy)
{
    return ETH_MdioWrite(h, phy, PHY_REG_BMCR, (uint16_t)(PHY_BMCR_ANEN | PHY_BMCR_ANRESTART));
}

int32_t Phy_Link(const ETH_Handle *h, uint32_t phy, uint32_t *speed_mbps, uint32_t *full_duplex, uint16_t *physts)
{
    uint16_t v = 0U;

    if (ETH_MdioRead(h, phy, PHY_REG_PHYSTS, &v) != SPL_OK)
    {
        return -1;
    }
    if (v == 0xFFFFU)
    {
        return -1; /* no PHY answer */
    }
    *physts = v;
    if ((v & PHY_PHYSTS_LINK) == 0U)
    {
        return 0;
    }
    *speed_mbps = ((v & PHY_PHYSTS_SPEED10) != 0U) ? 10U : 100U;
    *full_duplex = ((v & PHY_PHYSTS_FULL) != 0U) ? 1U : 0U;
    return 1;
}
