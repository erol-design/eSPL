/**************************************************************************//**
 * @file     wwdt.c
 * @version  V3.00
 * @brief    Window Watchdog Timer(WWDT) driver source file
 *
 * @copyright SPDX-License-Identifier: Apache-2.0
 * @copyright Copyright (C) 2021 Nuvoton Technology Corp. All rights reserved.
 *****************************************************************************/
#include "NuMicro.h"


/** @addtogroup Standard_Driver Standard Driver
  @{
*/

/** @addtogroup WWDT_Driver WWDT Driver
  @{
*/

/** @addtogroup WWDT_EXPORTED_FUNCTIONS WWDT Exported Functions
  @{
*/

/**
  * @brief      Open WWDT and start counting
  *
  * @param[in]  u32PreScale     Pre-scale setting of WWDT counter. Valid values are:
  *                             - \ref WWDT_PRESCALER_1
  *                             - \ref WWDT_PRESCALER_2
  *                             - \ref WWDT_PRESCALER_4
  *                             - \ref WWDT_PRESCALER_8
  *                             - \ref WWDT_PRESCALER_16
  *                             - \ref WWDT_PRESCALER_32
  *                             - \ref WWDT_PRESCALER_64
  *                             - \ref WWDT_PRESCALER_128
  *                             - \ref WWDT_PRESCALER_192
  *                             - \ref WWDT_PRESCALER_256
  *                             - \ref WWDT_PRESCALER_384
  *                             - \ref WWDT_PRESCALER_512
  *                             - \ref WWDT_PRESCALER_768
  *                             - \ref WWDT_PRESCALER_1024
  *                             - \ref WWDT_PRESCALER_1536
  *                             - \ref WWDT_PRESCALER_2048
  * @param[in]  u32CmpValue     Setting the window compared value. Valid values are between 0x0 to 0x3F.
  * @param[in]  u32EnableInt    Enable WWDT time-out interrupt function. Valid values are TRUE and FALSE.
  *
  * @retval     WWDT_OK         WWDT_CTL reads back the requested setting (eSPL patch 0020)
  * @retval     WWDT_FAIL       WWDT_CTL differs: it was already written since reset (write once),
  *                             the requested setting is not active (eSPL patch 0020)
  * @retval     WWDT_ERR_ARG    u32PreScale not a WWDT_PRESCALER_* value or u32CmpValue > 0x3F;
  *                             nothing written (eSPL patch 0020)
  *
  * @details    This function makes WWDT module start counting with different counter period by pre-scale setting and compared window value.
  * @note       Application can call this function only once after boot up.
  * @note       eSPL patch 0020 (ERR_CL_M46X_038): WWDT_CTL can be written only once after reset; the
  *             vendor function returned void and shifted u32CmpValue unmasked (bits above 0x3F reached
  *             reserved bits and ICEDEBUG). The boot stage that writes WWDT_CTL owns the window.
  *             u32EnableInt: any non-zero value enables the interrupt (vendor: only TRUE).
  */
int32_t WWDT_Open(uint32_t u32PreScale,
                  uint32_t u32CmpValue,
                  uint32_t u32EnableInt)   /* eSPL patch 0020 */
{
    uint32_t u32Ctl;   /* eSPL patch 0020 */

    if(((u32PreScale & ~WWDT_CTL_PSCSEL_Msk) != 0UL) ||
       ((u32CmpValue & ~(WWDT_CTL_CMPDAT_Msk >> WWDT_CTL_CMPDAT_Pos)) != 0UL))   /* eSPL patch 0020 */
    {
        return WWDT_ERR_ARG;   /* eSPL patch 0020 */
    }
    u32Ctl = u32PreScale |
             (u32CmpValue << WWDT_CTL_CMPDAT_Pos) |
             ((u32EnableInt != 0UL) ? WWDT_CTL_INTEN_Msk : 0UL) |
             WWDT_CTL_WWDTEN_Msk;   /* eSPL patch 0020 */
    WWDT->CTL = u32Ctl;   /* eSPL patch 0020 */

    /* eSPL patch 0020: read back; a second write after reset is ignored by the hardware */
    return ((WWDT->CTL & (WWDT_CTL_PSCSEL_Msk | WWDT_CTL_CMPDAT_Msk | WWDT_CTL_INTEN_Msk | WWDT_CTL_WWDTEN_Msk)) ==
            u32Ctl) ? WWDT_OK : WWDT_FAIL;   /* eSPL patch 0020 */
}

/**@}*/ /* end of group WWDT_EXPORTED_FUNCTIONS */

/**@}*/ /* end of group WWDT_Driver */

/**@}*/ /* end of group Standard_Driver */
