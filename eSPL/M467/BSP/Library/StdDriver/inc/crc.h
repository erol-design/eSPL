/**************************************************************************//**
 * @file     crc.h
 * @version  V3.00
 * @brief    Cyclic Redundancy Check(CRC) driver header file
 *
 * @copyright SPDX-License-Identifier: Apache-2.0
 * @copyright Copyright (C) 2021 Nuvoton Technology Corp. All rights reserved.
 *****************************************************************************/
#ifndef __CRC_H__
#define __CRC_H__

#ifdef __cplusplus
extern "C"
{
#endif


/** @addtogroup Standard_Driver Standard Driver
  @{
*/

/** @addtogroup CRC_Driver CRC Driver
  @{
*/

/** @addtogroup CRC_EXPORTED_CONSTANTS CRC Exported Constants
  @{
*/
/*---------------------------------------------------------------------------------------------------------*/
/*  CRC Polynomial Mode Constant Definitions                                                               */
/*---------------------------------------------------------------------------------------------------------*/
#define CRC_CCITT           (0UL << CRC_CTL_CRCMODE_Pos) /*!<CRC Polynomial Mode - CCITT \hideinitializer */
#define CRC_8               (1UL << CRC_CTL_CRCMODE_Pos) /*!<CRC Polynomial Mode - CRC8 \hideinitializer */
#define CRC_16              (2UL << CRC_CTL_CRCMODE_Pos) /*!<CRC Polynomial Mode - CRC16 \hideinitializer */
#define CRC_32              (3UL << CRC_CTL_CRCMODE_Pos) /*!<CRC Polynomial Mode - CRC32 \hideinitializer */

/*---------------------------------------------------------------------------------------------------------*/
/*  Checksum, Write data Constant Definitions                                                              */
/*---------------------------------------------------------------------------------------------------------*/
#define CRC_CHECKSUM_COM    (CRC_CTL_CHKSFMT_Msk)       /*!<CRC Checksum Complement \hideinitializer */
#define CRC_CHECKSUM_RVS    (CRC_CTL_CHKSREV_Msk)       /*!<CRC Checksum Reverse \hideinitializer */
#define CRC_WDATA_COM       (CRC_CTL_DATFMT_Msk)        /*!<CRC Write Data Complement \hideinitializer */
#define CRC_WDATA_RVS       (CRC_CTL_DATREV_Msk)        /*!<CRC Write Data Reverse \hideinitializer */

/*---------------------------------------------------------------------------------------------------------*/
/*  CPU Write Data Length Constant Definitions                                                             */
/*---------------------------------------------------------------------------------------------------------*/
#define CRC_CPU_WDATA_8     (0UL << CRC_CTL_DATLEN_Pos) /*!<CRC CPU Write Data length is 8-bit \hideinitializer */
#define CRC_CPU_WDATA_16    (1UL << CRC_CTL_DATLEN_Pos) /*!<CRC CPU Write Data length is 16-bit \hideinitializer */
#define CRC_CPU_WDATA_32    (2UL << CRC_CTL_DATLEN_Pos) /*!<CRC CPU Write Data length is 32-bit \hideinitializer */

/* eSPL patch 0040 (ERR_CL_M46X_054): CRC_Open result */
#define CRC_OK              ( 0L)   /*!< CRC_Open: configured (eSPL patch 0040) */
#define CRC_ERR_ARG         (-1L)   /*!< CRC_Open: mode / attribute / data length outside its field or reserved, nothing written (eSPL patch 0040) */
#define CRC_ATTR_MSK        (CRC_CHECKSUM_COM | CRC_CHECKSUM_RVS | CRC_WDATA_COM | CRC_WDATA_RVS)   /*!< attribute bits (eSPL patch 0040) */

/* eSPL patch 0040 (ERR_CL_M46X_157): catalogue settings, host test Tests/test_crc.c checks the
   check value of "123456789" against a model of the CTL fields (board confirmation open):
     CRC-32 (IEEE)        CRC_32, CRC_WDATA_RVS | CRC_CHECKSUM_RVS | CRC_CHECKSUM_COM, seed 0xFFFFFFFF -> 0xCBF43926
     CRC-16/MODBUS        CRC_16, CRC_WDATA_RVS | CRC_CHECKSUM_RVS, seed 0xFFFF                     -> 0x4B37
     CRC-16/CCITT-FALSE   CRC_CCITT, 0, seed 0xFFFF                                                 -> 0x29B1
     CRC-8 (SMBus)        CRC_8, 0, seed 0                                                          -> 0xF4 */

/**@}*/ /* end of group CRC_EXPORTED_CONSTANTS */


/** @addtogroup CRC_EXPORTED_FUNCTIONS CRC Exported Functions
  @{
*/

/**
  * @brief      Set CRC Seed Value
  *
  * @param[in]  u32Seed     Seed value
  *
  * @return     None
  *
  * @details    This macro is used to set CRC seed value.
  *
  * @note       The macro sets CHKSINIT (CRC_CTL[1]) itself, so the new seed is loaded at once; any running
  *             checksum is restarted (eSPL patch 0064, ERR_CL_M46X_245: the vendor note asked the caller to do it).
  * \hideinitializer
  */
#define CRC_SET_SEED(u32Seed)   do{ CRC->SEED = (u32Seed); CRC->CTL |= CRC_CTL_CHKSINIT_Msk; }while(0)

/**
 * @brief       Get CRC Seed Value
 *
  * @param      None
 *
 * @return      CRC seed value
 *
 * @details     This macro gets the current CRC seed value.
 * \hideinitializer
 */
#define CRC_GET_SEED()          (CRC->SEED)

/**
 * @brief       CRC Write Data
 *
 * @param[in]   u32Data     Write data
 *
 * @return      None
 *
 * @details    User can write data directly to CRC Write Data Register(CRC_DAT) by this macro to perform CRC operation.
 * \hideinitializer
 */
#define CRC_WRITE_DATA(u32Data)   (CRC->DAT = (u32Data))


int32_t CRC_Open(uint32_t u32Mode, uint32_t u32Attribute, uint32_t u32Seed, uint32_t u32DataLen);   /* eSPL patch 0040: was void */
extern int32_t g_CRC_i32ErrCode;   /* eSPL patch 0040 */
uint32_t CRC_GetChecksum(void);

/* eSPL patch 0023 Contract (ERR_CL_M46X_053, ACCEPTED): there is one CRC unit; the running checksum,
   POLYNOMIAL and CTL are one global state between CRC_Open / CRC_SET_SEED, CRC_WRITE_DATA and
   CRC_GetChecksum. One context owns the CRC unit (main loop or one task) for the whole calculation;
   an interrupt handler or a second task never calls CRC_Open, CRC_SET_SEED or CRC_WRITE_DATA while
   another calculation can be in progress. Interrupt-level users (e.g. a Modbus RTU frame check in a
   UART handler) use a software CRC. Reason: a save / restore of CTL, POLYNOMIAL and CHECKSUM around a
   nested use depends on the checksum reflection / complement attributes and needs interrupt masking
   the BSP does not own; the CRC unit is a shared resource of the product, like the FMC. */

/**@}*/ /* end of group CRC_EXPORTED_FUNCTIONS */

/**@}*/ /* end of group CRC_Driver */

/**@}*/ /* end of group Standard_Driver */

#ifdef __cplusplus
}
#endif

#endif /* __CRC_H__ */
