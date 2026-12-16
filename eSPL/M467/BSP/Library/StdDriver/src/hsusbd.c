/**************************************************************************//**
 * @file     hsusbd.c
 * @version  V3.00
 * @brief    M460 series HSUSBD driver source file
 *
 * @copyright SPDX-License-Identifier: Apache-2.0
 * @copyright Copyright (C) 2021 Nuvoton Technology Corp. All rights reserved.
*****************************************************************************/
#include <stddef.h>   /* eSPL patch 0066 (ERR_CL_M46X_264): NULL only; vendor <stdio.h> was not used */
#include "NuMicro.h"

/** @addtogroup Standard_Driver Standard Driver
  @{
*/

/** @addtogroup HSUSBD_Driver HSUSBD Driver
  @{
*/

/** @addtogroup HSUSBD_EXPORTED_FUNCTIONS HSUSBD Exported Functions
  @{
*/
/*--------------------------------------------------------------------------*/
/** @cond HIDDEN_SYMBOLS */
/* Global variables for Control Pipe */
S_HSUSBD_CMD_T gUsbCmd;
S_HSUSBD_INFO_T *g_hsusbd_sInfo;

HSUSBD_VENDOR_REQ g_hsusbd_pfnVendorRequest = NULL;
HSUSBD_CLASS_REQ g_hsusbd_pfnClassRequest = NULL;
HSUSBD_SET_INTERFACE_REQ g_hsusbd_pfnSetInterface = NULL;
uint32_t g_u32HsEpStallLock = 0ul;       /* Bit map flag to lock specified EP when SET_FEATURE */

static uint8_t *g_hsusbd_CtrlInPointer = 0;
static uint32_t g_hsusbd_CtrlMaxPktSize = 64ul;
static uint8_t g_hsusbd_UsbConfig = 0ul;
static uint8_t g_hsusbd_UsbAltInterface[HSUSBD_MAX_IF];   /* eSPL patch 0066 (ERR_CL_M46X_261): per interface */
static uint8_t g_hsusbd_NvicOff = 0ul;   /* eSPL patch 0066 (ERR_CL_M46X_255): SwDisconnect masked USBD20_IRQn */
static uint8_t g_hsusbd_EnableTestMode = 0ul;
static uint8_t g_hsusbd_TestSelector = 0ul;

volatile uint8_t g_hsusbd_RemoteWakeupEn = 0ul;

static uint8_t g_hsusbd_buf[12];

uint8_t volatile g_hsusbd_Configured = 0ul;
uint8_t g_hsusbd_CtrlZero = 0ul;
uint8_t g_hsusbd_UsbAddr = 0ul;
uint8_t g_hsusbd_ShortPacket = 0ul;
uint32_t volatile g_hsusbd_DmaDone = 0ul;
uint32_t g_hsusbd_CtrlInSize = 0ul;

/* eSPL patch 0061 (ERR_CL_M46X_187): protocol state of the Default state (USB 2.0 9.1.1.5). Vendor HSUSBD_SwReset
   kept configuration, alternate setting, remote wake-up, the ZLP flag, a pending test mode and the control IN data. */
static void hsusbd_state_reset(void)                                    /* eSPL patch 0061 */
{
    uint32_t i;                                                         /* eSPL patch 0066 */

    g_hsusbd_UsbAddr = (uint8_t)0ul;                                    /* eSPL patch 0061 */
    g_hsusbd_UsbConfig = (uint8_t)0ul;                                  /* eSPL patch 0061 */
    for(i = 0ul; i < HSUSBD_MAX_IF; i++)                                /* eSPL patch 0066 (ERR_CL_M46X_261) */
    {
        g_hsusbd_UsbAltInterface[i] = (uint8_t)0ul;                     /* eSPL patch 0061, 0065 */
    }
    /* eSPL patch 0066 (ERR_CL_M46X_259): HSUSBD_Open also clears the stall lock and the DMA / short packet flags
       (vendor and 0061: only HSUSBD_SwReset) */
    g_u32HsEpStallLock = 0ul;                                           /* eSPL patch 0066 */
    g_hsusbd_DmaDone = 0ul;                                             /* eSPL patch 0066 */
    g_hsusbd_ShortPacket = (uint8_t)0ul;                                /* eSPL patch 0066 */
    g_hsusbd_Configured = (uint8_t)0ul;                                 /* eSPL patch 0061 */
    g_hsusbd_RemoteWakeupEn = (uint8_t)0ul;                             /* eSPL patch 0061 */
    g_hsusbd_CtrlZero = (uint8_t)0ul;                                   /* eSPL patch 0061 */
    g_hsusbd_EnableTestMode = (uint8_t)0ul;                             /* eSPL patch 0061 */
    g_hsusbd_TestSelector = (uint8_t)0ul;                               /* eSPL patch 0061 */
    g_hsusbd_CtrlInPointer = 0;                                         /* eSPL patch 0061 */
    g_hsusbd_CtrlInSize = 0ul;                                          /* eSPL patch 0061 */
}
/** @endcond HIDDEN_SYMBOLS */

/**
 * @brief       HSUSBD Initial
 *
 * @param[in]   param               Descriptor
 * @param[in]   pfnClassReq         Class Request Callback Function
 * @param[in]   pfnSetInterface     SetInterface Request Callback Function
 *
 * @retval      HSUSBD_OK           HSUSBD operation OK.
 * @retval      HSUSBD_ERR_TIMEOUT  HSUSBD operation abort due to timeout error.
 * @retval      HSUSBD_ERR_FAIL     bMaxPacketSize0 not 8, 16, 32 or 64, nothing written (eSPL patch 0049).
 *
 * @details     This function is used to initial HSUSBD.
 */
int32_t HSUSBD_Open(S_HSUSBD_INFO_T *param, HSUSBD_CLASS_REQ pfnClassReq, HSUSBD_SET_INTERFACE_REQ pfnSetInterface)
{
    uint32_t u32TimeOutCnt;
    uint32_t u32Mps0;                                                                           /* eSPL patch 0049 */

    /* eSPL patch 0061 (ERR_CL_M46X_187, Contract): no information structure, device or configuration descriptor:
       HSUSBD_ERR_FAIL, nothing written (vendor: NULL dereference) */
    if ((param == NULL) || (param->gu8DevDesc == NULL) || (param->gu8ConfigDesc == NULL))      /* eSPL patch 0061 */
    {
        return HSUSBD_ERR_FAIL;                                                                 /* eSPL patch 0061 */
    }
    u32Mps0 = param->gu8DevDesc[7];                                                             /* eSPL patch 0049 */

    /* eSPL patch 0049 (ERR_CL_M46X_115, Contract): bMaxPacketSize0 must be 8, 16, 32 or 64; otherwise
       HSUSBD_ERR_FAIL and nothing is written (vendor: 0 gave a division by zero at GET_DESCRIPTOR) */
    if ((u32Mps0 != 8ul) && (u32Mps0 != 16ul) && (u32Mps0 != 32ul) && (u32Mps0 != 64ul))       /* eSPL patch 0049 */
    {
        return HSUSBD_ERR_FAIL;                                                                 /* eSPL patch 0049 */
    }
    g_hsusbd_sInfo = param;
    g_hsusbd_pfnClassRequest = pfnClassReq;
    g_hsusbd_pfnSetInterface = pfnSetInterface;

    /* get EP0 maximum packet size */
    g_hsusbd_CtrlMaxPktSize = g_hsusbd_sInfo->gu8DevDesc[7];
    hsusbd_state_reset();                      /* eSPL patch 0061 (ERR_CL_M46X_187): reopen starts unconfigured */

    /* Initial USB engine */
    HSUSBD_ENABLE_PHY();

    /* wait PHY clock ready */
    u32TimeOutCnt = HSUSBD_TIMEOUT;
    while(!(HSUSBD->PHYCTL & HSUSBD_PHYCTL_PHYCLKSTB_Msk))
    {
        if(--u32TimeOutCnt == 0) return HSUSBD_ERR_TIMEOUT;
    }
    HSUSBD->OPER &= ~HSUSBD_OPER_HISPDEN_Msk;   /* full-speed */

    return HSUSBD_OK;
}

/**
 * @brief       HSUSBD Start
 *
 * @param[in]   None
 *
 * @return      None
 *
 * @details     This function is used to start transfer
 */
void HSUSBD_Start(void)
{
    HSUSBD->OPER = HSUSBD_OPER_HISPDEN_Msk;   /* high-speed */
    HSUSBD_CLR_SE0();
}

/**
 * @brief       Disconnect from the USB host using software settings
 *
 * @param[in]   None
 *
 * @return      None
 *
 * @details     This function is used to disable the High-Speed USB PHY to disconnect HSUSBD from the USB host.
 *              The register write-protection function should be disabled before using this function.
 */
void HSUSBD_SwDisconnect(void)
{
    uint32_t u32RegLockLevel;                                           /* eSPL patch 0034 */

    /* eSPL patch 0034: save / restore pair of patch 0018; a failed unlock skips the write that
       the hardware would ignore */
    if(SYS_UnlockRegSave(&u32RegLockLevel) != SYS_UNLOCK_OK)            /* eSPL patch 0034 */
    {
        return;                                                         /* eSPL patch 0034 */
    }

    /* eSPL patch 0066 (ERR_CL_M46X_255, Contract): with HSUSBEN 0 any HSUSBD register access stalls the bus until a
       hardware reset (board 2026-12-07, eSPL TinyUSB port U-08). USBD20_IRQn is masked and its pending bit cleared
       before the PHY goes off, so no handler runs against the unclocked controller; HSUSBD_SwReconnect unmasks it
       again when it was enabled here. Vendor: PHY off with the interrupt live. The caller must not access HSUSBD
       registers between the two calls (also not from the rest of a USB handler that called this function). */
    if(NVIC_GetEnableIRQ(USBD20_IRQn) != 0ul)                           /* eSPL patch 0066 */
    {
        NVIC_DisableIRQ(USBD20_IRQn);                                   /* eSPL patch 0066 */
        g_hsusbd_NvicOff = (uint8_t)1ul;                                /* eSPL patch 0066 */
    }
    __DSB();                                                            /* eSPL patch 0066: mask in effect */
    __ISB();                                                            /* eSPL patch 0066 */

    /* Disable HSUSB PHY */
    SYS->USBPHY &= ~(SYS_USBPHY_HSUSBEN_Msk | SYS_USBPHY_HSUSBACT_Msk);
    NVIC_ClearPendingIRQ(USBD20_IRQn);                                  /* eSPL patch 0066 */

    SYS_RestoreRegLock(u32RegLockLevel);                                /* eSPL patch 0034 */
}

/**
 * @brief       Reconnect to the USB host using software settings
 *
 * @param[in]   None
 *
 * @retval      HSUSBD_OK           PHY on and its clock stable (eSPL patch 0066).
 * @retval      HSUSBD_ERR_FAIL     Register unlock failed, nothing written (eSPL patch 0066; vendor: void).
 * @retval      HSUSBD_ERR_TIMEOUT  PHYCLKSTB not set within HSUSBD_TIMEOUT polls; USBD20_IRQn stays masked
 *                                  (eSPL patch 0066).
 *
 * @details     This function is used to enable the High-Speed USB PHY to reconnect HSUSBD to the USB host.
 *              The register write-protection function should be disabled before using this function.
 */
int32_t HSUSBD_SwReconnect(void)
{
    uint32_t u32RegLockLevel;                                           /* eSPL patch 0034 */
    uint32_t volatile i;
    uint32_t u32TimeOutCnt = HSUSBD_TIMEOUT;                            /* eSPL patch 0066 */

    if(SYS_UnlockRegSave(&u32RegLockLevel) != SYS_UNLOCK_OK)            /* eSPL patch 0034: save / restore pair */
    {
        return HSUSBD_ERR_FAIL;                                         /* eSPL patch 0034, 0066 */
    }

    /* Enable HSUSB PHY */
    SYS->USBPHY = (SYS->USBPHY & ~(SYS_USBPHY_HSUSBROLE_Msk | SYS_USBPHY_HSUSBACT_Msk)) | SYS_USBPHY_HSUSBEN_Msk;
    for(i = 0; i < 0x1000; i++);   // delay > 10 us
    SYS->USBPHY |= SYS_USBPHY_HSUSBACT_Msk;

    SYS_RestoreRegLock(u32RegLockLevel);                                /* eSPL patch 0034 */

    /* eSPL patch 0066 (ERR_CL_M46X_255): wait for the PHY clock as HSUSBD_Open does (vendor: fixed loop only, the
       caller's next HSUSBD access could meet an unstable PHY clock); then the interrupt masked by SwDisconnect */
    while((HSUSBD->PHYCTL & HSUSBD_PHYCTL_PHYCLKSTB_Msk) == 0ul)       /* eSPL patch 0066 */
    {
        if(--u32TimeOutCnt == 0ul)                                      /* eSPL patch 0066 */
        {
            return HSUSBD_ERR_TIMEOUT;                                  /* eSPL patch 0066 */
        }
    }
    if(g_hsusbd_NvicOff != 0u)                                          /* eSPL patch 0066 */
    {
        g_hsusbd_NvicOff = (uint8_t)0ul;                                /* eSPL patch 0066 */
        NVIC_EnableIRQ(USBD20_IRQn);                                    /* eSPL patch 0066 */
    }
    return HSUSBD_OK;                                                   /* eSPL patch 0066 */
}

/**
 * @brief       Process Setup Packet
 *
 * @param[in]   None
 *
 * @return      None
 *
 * @details     This function is used to process Setup packet.
 */
void HSUSBD_ProcessSetupPacket(void)
{
    /* Setup packet process */
    gUsbCmd.bmRequestType = (uint8_t)(HSUSBD->SETUP1_0 & 0xfful);
    gUsbCmd.bRequest = (uint8_t)((HSUSBD->SETUP1_0 >> 8) & 0xfful);
    gUsbCmd.wValue = (uint16_t)HSUSBD->SETUP3_2;
    gUsbCmd.wIndex = (uint16_t)HSUSBD->SETUP5_4;
    gUsbCmd.wLength = (uint16_t)HSUSBD->SETUP7_6;

    /* eSPL patch 0061 (ERR_CL_M46X_186): a SETUP ends the previous control transfer. Vendor: g_hsusbd_CtrlZero was
       cleared only by the next GET_DESCRIPTOR, so after one descriptor of a length multiple of the packet size every
       later IN request (GET_STATUS, GET_CONFIGURATION, class requests) got an extra ZEROLEN from the interrupt
       handler; the IN data of a cut transfer stayed pending. */
    g_hsusbd_CtrlZero = (uint8_t)0ul;                                   /* eSPL patch 0061 */
    g_hsusbd_CtrlInPointer = 0;                                         /* eSPL patch 0061 */
    g_hsusbd_CtrlInSize = 0ul;                                          /* eSPL patch 0061 */

    /* eSPL patch 0072 (ERR_CL_M46X_287): the control endpoint takes the first data packet of a control OUT before the
       SETUP is handled (no NAK after SETUP, see U-28). When that request is STALLed the packet stays in the CEP buffer;
       the next transfers then ran with a wrong buffer count (board: CEPRXCNT 1, CEPDATCNT 0xFFFC) and every later
       control transfer failed until a hardware reset. A request without an OUT data stage finds no data of its own in
       the buffer: anything there is left over and is flushed here.
       eSPL patch 0073 (ERR_CL_M46X_287): written with data[1:0] = 01. NAKCLR and STALLEN change only on a write with
       data[1:0] 00 or 10 (eSPL TinyUSB port U-03, board-verified); 0072 wrote FLUSH alone (data[1:0] 00), which also
       cleared NAKCLR and so answered the status / data stage before the request was decoded. */
    if((((gUsbCmd.bmRequestType & 0x80ul) != 0ul) || (gUsbCmd.wLength == 0u)) &&
       ((HSUSBD->CEPDATCNT & 0xfffful) != 0ul))                          /* eSPL patch 0072 */
    {
        HSUSBD->CEPCTL = HSUSBD_CEPCTL_FLUSH | 0x1ul;                   /* eSPL patch 0072, 0073: NAK and stall kept */
    }

    /* USB device request in setup packet: offset 0, D[6..5]: 0=Standard, 1=Class, 2=Vendor, 3=Reserved */
    switch(gUsbCmd.bmRequestType & 0x60ul)
    {
        case REQ_STANDARD:
        {
            HSUSBD_StandardRequest();
            break;
        }
        case REQ_CLASS:
        {
            if(g_hsusbd_pfnClassRequest != NULL)
            {
                g_hsusbd_pfnClassRequest();
            }
            else
            {
                /* eSPL patch 0061 (ERR_CL_M46X_188): no handler -> STALL (vendor: NAK until the host time-out) */
                HSUSBD_SET_CEP_STATE(HSUSBD_CEPCTL_STALLEN_Msk);       /* eSPL patch 0061 */
            }
            break;
        }
        case REQ_VENDOR:
        {
            if(g_hsusbd_pfnVendorRequest != NULL)
            {
                g_hsusbd_pfnVendorRequest();
            }
            else
            {
                HSUSBD_SET_CEP_STATE(HSUSBD_CEPCTL_STALLEN_Msk);       /* eSPL patch 0061 (ERR_CL_M46X_188) */
            }
            break;
        }
        default:
        {
            /* Setup error, stall the device */
            HSUSBD_SET_CEP_STATE(HSUSBD_CEPCTL_STALLEN_Msk);
            break;
        }
    }
    /* eSPL patch 0072 (ERR_CL_M46X_287): a control OUT with data stage STALLed by the driver or by the class / vendor
       handler: its first data packet may already be in the CEP buffer, flushed with the STALL kept (later packets get
       the STALL handshake and are not stored) */
    if(((gUsbCmd.bmRequestType & 0x80ul) == 0ul) && (gUsbCmd.wLength != 0u) &&
       ((HSUSBD->CEPCTL & HSUSBD_CEPCTL_STALLEN_Msk) != 0ul))           /* eSPL patch 0072 */
    {
        HSUSBD->CEPCTL = HSUSBD_CEPCTL_STALLEN_Msk | HSUSBD_CEPCTL_FLUSH;   /* eSPL patch 0072 */
    }
}

/**
 * @brief       Get Descriptor request
 *
 * @param[in]   None
 *
 * @return      None
 *
 * @details     This function is used to process GetDescriptor request.
 */
/* eSPL patch 0061 (ERR_CL_M46X_186): length of a descriptor IN transfer; wLength above the descriptor length ends
   with a short packet, or with a ZLP (g_hsusbd_CtrlZero) when the length is a non-zero multiple of the EP0 packet
   size. Vendor: the flag was also set for length 0 (two ZLPs). */
static uint32_t hsusbd_in_len(uint32_t u32Req, uint32_t u32Avail)      /* eSPL patch 0061 */
{
    if(u32Req <= u32Avail)                                              /* eSPL patch 0061 */
    {
        return u32Req;                                                  /* eSPL patch 0061 */
    }
    if((u32Avail != 0ul) && ((u32Avail % g_hsusbd_CtrlMaxPktSize) == 0ul))   /* eSPL patch 0061 */
    {
        g_hsusbd_CtrlZero = (uint8_t)1ul;                               /* eSPL patch 0061 */
    }
    return u32Avail;                                                    /* eSPL patch 0061 */
}

/* eSPL patch 0061 (ERR_CL_M46X_190): wTotalLength of a configuration / other-speed / BOS descriptor */
static uint32_t hsusbd_total_len(const uint8_t *pu8Desc)                /* eSPL patch 0061 */
{
    return (uint32_t)pu8Desc[2] | ((uint32_t)pu8Desc[3] << 8);          /* eSPL patch 0061 */
}

/* eSPL patch 0061 (ERR_CL_M46X_190): configuration descriptor of the current speed (OPER.CURSPD), may be NULL */
static const uint8_t *hsusbd_cur_config(void)                           /* eSPL patch 0061 */
{
    return ((HSUSBD->OPER & 0x04ul) == 0x04ul) ? g_hsusbd_sInfo->gu8ConfigDesc : g_hsusbd_sInfo->gu8FullConfigDesc;   /* eSPL patch 0061 */
}

/* eSPL patch 0066 (ERR_CL_M46X_257): byte u32Off of the configuration descriptor of the current speed, 0 when it is not
   given (then SET_CONFIGURATION accepts 0 only, there are no interfaces). Vendor and 0061: bNumInterfaces,
   bConfigurationValue and bmAttributes were read from the high-speed gu8ConfigDesc also at full speed. */
static uint32_t hsusbd_cfg_byte(uint32_t u32Off)                        /* eSPL patch 0066 */
{
    const uint8_t *pu8Cfg = hsusbd_cur_config();                        /* eSPL patch 0066 */

    return (pu8Cfg != NULL) ? (uint32_t)pu8Cfg[u32Off] : 0ul;           /* eSPL patch 0066 */
}

/* eSPL patch 0079 (ERR_CL_M46X_347): 1 when the configuration descriptor of the current speed has an interface
   descriptor with bInterfaceNumber u32If and bAlternateSetting u32Alt (USB 2.0 9.4.10: an alternate setting that does
   not exist is a Request Error). Vendor and 0066: every alternate setting 0..255 was ACKed, stored and passed to
   g_hsusbd_pfnSetInterface. Same walk as usbd_find_alt (0065); bLength 0 / 1 ends the walk. */
static uint32_t hsusbd_alt_exists(uint32_t u32If, uint32_t u32Alt)      /* eSPL patch 0079 */
{
    const uint8_t *pu8Cfg = hsusbd_cur_config();                        /* eSPL patch 0079 */
    uint32_t u32Total;                                                  /* eSPL patch 0079 */
    uint32_t u32Pos = 0ul;                                              /* eSPL patch 0079 */

    if(pu8Cfg == NULL)                                                  /* eSPL patch 0079 */
    {
        return 0ul;                                                     /* eSPL patch 0079 */
    }
    u32Total = hsusbd_total_len(pu8Cfg);                                /* eSPL patch 0079 */
    while((u32Pos + 4ul) <= u32Total)                                   /* eSPL patch 0079 */
    {
        if(pu8Cfg[u32Pos] < 2u)                                         /* eSPL patch 0079 */
        {
            return 0ul;                                                 /* eSPL patch 0079 */
        }
        if((pu8Cfg[u32Pos + 1ul] == DESC_INTERFACE) && (pu8Cfg[u32Pos + 2ul] == u32If) &&
           (pu8Cfg[u32Pos + 3ul] == u32Alt))                            /* eSPL patch 0079 */
        {
            return 1ul;                                                 /* eSPL patch 0079 */
        }
        u32Pos += pu8Cfg[u32Pos];                                       /* eSPL patch 0079 */
    }
    return 0ul;                                                         /* eSPL patch 0079 */
}

/* eSPL patch 0066 (ERR_CL_M46X_260): data stage length min(u32Size, wLength) of a request answered by the driver
   (vendor: GET_STATUS 2 / GET_CONFIGURATION 1 / GET_INTERFACE 1 byte also for a smaller wLength, babble) */
static uint32_t hsusbd_req_len(uint32_t u32Size)                        /* eSPL patch 0066 */
{
    return (gUsbCmd.wLength < u32Size) ? (uint32_t)gUsbCmd.wLength : u32Size;   /* eSPL patch 0066 */
}

/* eSPL patch 0069 (ERR_CL_M46X_266): start of a device-to-host request answered by the driver. wLength 0 means no data
   stage: the status stage (IN ZLP) is answered as for a host-to-device request (NAKCLR, STSDONE). 0061 / 0066 armed a
   0-byte data stage (INTKIEN, CtrlIn wrote CEPTXCNT 0 into the status IN): the control endpoint stayed out of step and
   STALLed the following requests (board 2026-12-09, GET_CONFIGURATION wLength 0; GET_DESCRIPTOR wLength 0 since 0061,
   GET_STATUS / GET_INTERFACE since 0066 / 260, the vendor code sent its 1 or 2 bytes into the status stage) */
static void hsusbd_in_start(void)                                       /* eSPL patch 0069 */
{
    if((g_hsusbd_CtrlInSize == 0ul) && (gUsbCmd.wLength == 0u))         /* eSPL patch 0069 */
    {
        HSUSBD_CLR_CEP_INT_FLAG(HSUSBD_CEPINTSTS_STSDONEIF_Msk);       /* eSPL patch 0069 */
        HSUSBD_SET_CEP_STATE(HSUSBD_CEPCTL_NAKCLR);                     /* eSPL patch 0069 */
        HSUSBD_ENABLE_CEP_INT(HSUSBD_CEPINTEN_STSDONEIEN_Msk);          /* eSPL patch 0069 */
    }
    else
    {
        HSUSBD_CLR_CEP_INT_FLAG(HSUSBD_CEPINTSTS_INTKIF_Msk);           /* eSPL patch 0069: vendor data stage start */
        HSUSBD_ENABLE_CEP_INT(HSUSBD_CEPINTEN_INTKIEN_Msk);             /* eSPL patch 0069 */
    }
}

int HSUSBD_GetDescriptor(void)
{
    uint32_t u32Len;
    const uint8_t *pu8Desc = NULL;                                      /* eSPL patch 0061 */
    uint32_t u32Idx = gUsbCmd.wValue & 0xfful;                          /* eSPL patch 0061 */

    u32Len = gUsbCmd.wLength;
    g_hsusbd_CtrlZero = (uint8_t)0ul;

    /* eSPL patch 0066 (ERR_CL_M46X_261): recipient device (0x80) for the standard descriptors, interface (0x81) for
       the HID class descriptors (HID 1.11 7.1); any other bmRequestType STALLs (vendor: not checked) */
    if(gUsbCmd.bmRequestType != (((((gUsbCmd.wValue >> 8) == DESC_HID) || ((gUsbCmd.wValue >> 8) == DESC_HID_RPT))) ?
                                 0x81u : 0x80u))                        /* eSPL patch 0066 */
    {
        HSUSBD_SET_CEP_STATE(HSUSBD_CEPCTL_STALLEN_Msk);                /* eSPL patch 0066 */
        return 1;                                                       /* eSPL patch 0066 */
    }

    /* eSPL patch 0061 (ERR_CL_M46X_190, 191, 192): every case selects a descriptor and its length; a descriptor that
       the information structure does not give (NULL: qualifier, other speed, full-speed configuration, BOS), a
       configuration index above 0 and an interface number above 255 STALL. Vendor: NULL tables were read (fault
       triggered by a host request), the index and the wIndex upper byte were ignored, BOS was never served. */
    switch((gUsbCmd.wValue & 0xff00ul) >> 8)
    {
        /* Get Device Descriptor */
        case DESC_DEVICE:
        {
            pu8Desc = g_hsusbd_sInfo->gu8DevDesc;
            u32Len = hsusbd_in_len(u32Len, LEN_DEVICE);                 /* eSPL patch 0061 */
            break;
        }
        /* Get Configuration Descriptor / Other Speed Descriptor */
        case DESC_CONFIG:
        case DESC_OTHERSPEED:
        {
            if(u32Idx == 0ul)                                           /* eSPL patch 0061: one configuration */
            {
                if(((gUsbCmd.wValue & 0xff00ul) >> 8) == DESC_CONFIG)   /* eSPL patch 0061 */
                {
                    pu8Desc = hsusbd_cur_config();                      /* eSPL patch 0061 */
                }
                else                                                    /* eSPL patch 0061 */
                {
                    pu8Desc = ((HSUSBD->OPER & 0x04ul) == 0x04ul) ? g_hsusbd_sInfo->gu8HSOtherConfigDesc :
                              g_hsusbd_sInfo->gu8FSOtherConfigDesc;     /* eSPL patch 0061 */
                }
            }
            if(pu8Desc != NULL)                                         /* eSPL patch 0061 */
            {
                u32Len = hsusbd_in_len(u32Len, hsusbd_total_len(pu8Desc));   /* eSPL patch 0061 */
            }
            break;
        }
        /* Get Qualifier Descriptor */
        case DESC_QUALIFIER:
        {
            pu8Desc = g_hsusbd_sInfo->gu8QualDesc;                      /* eSPL patch 0061: NULL -> STALL */
            u32Len = hsusbd_in_len(u32Len, LEN_QUALIFIER);              /* eSPL patch 0061 */
            break;
        }
        /* Get BOS Descriptor */
        case DESC_BOS:
        {
            /* eSPL patch 0061 (ERR_CL_M46X_192): gu8BosDesc served with its wTotalLength (vendor: no case, STALL) */
            pu8Desc = g_hsusbd_sInfo->gu8BosDesc;                       /* eSPL patch 0061 */
            if(pu8Desc != NULL)                                         /* eSPL patch 0061 */
            {
                u32Len = hsusbd_in_len(u32Len, hsusbd_total_len(pu8Desc));   /* eSPL patch 0061 */
            }
            break;
        }
        /* Get HID Descriptor */
        case DESC_HID:
        {
            /* eSPL patch 0013 (ERR_CL_M46X_111): wIndex from the host bounded by the table length */
            /* eSPL patch 0066 (ERR_CL_M46X_257, Contract): the HID descriptor is taken from the configuration of the
               current speed (gu32ConfigHidDescIdx applies to the high- and the full-speed configuration) and must lie
               inside its wTotalLength (vendor: always the high-speed gu8ConfigDesc, offset not bounded) */
            const uint8_t *pu8Cfg = hsusbd_cur_config();                /* eSPL patch 0066 */

            if(((gUsbCmd.wIndex & 0xfful) < g_hsusbd_sInfo->gu32HidCount) && (g_hsusbd_sInfo->gu32ConfigHidDescIdx != NULL) &&
               (gUsbCmd.wIndex <= 0xfful) && (pu8Cfg != NULL) &&       /* eSPL patch 0013, 0061: upper byte 0; 0066 */
               ((g_hsusbd_sInfo->gu32ConfigHidDescIdx[gUsbCmd.wIndex & 0xfful] + LEN_HID) <= hsusbd_total_len(pu8Cfg)))   /* eSPL patch 0066 */
            {
                /* CV3.0 HID Class Descriptor Test: HID descriptor start index within the configuration descriptor */
                pu8Desc = &pu8Cfg[g_hsusbd_sInfo->gu32ConfigHidDescIdx[gUsbCmd.wIndex & 0xfful]];   /* eSPL patch 0066 */
                u32Len = hsusbd_in_len(u32Len, LEN_HID);                /* eSPL patch 0061 */
            }
            break;
        }
        /* Get Report Descriptor */
        case DESC_HID_RPT:
        {
            /* eSPL patch 0013 (ERR_CL_M46X_111): wIndex bounded, NULL tables STALL */
            if(((gUsbCmd.wIndex & 0xfful) < g_hsusbd_sInfo->gu32HidCount) && (g_hsusbd_sInfo->gu32HidReportSize != NULL) &&
               (g_hsusbd_sInfo->gu8HidReportDesc != NULL) && (g_hsusbd_sInfo->gu8HidReportDesc[gUsbCmd.wIndex & 0xfful] != NULL) &&
               (gUsbCmd.wIndex <= 0xfful))                              /* eSPL patch 0013, 0061: upper byte 0 */
            {
                pu8Desc = g_hsusbd_sInfo->gu8HidReportDesc[gUsbCmd.wIndex & 0xfful];
                u32Len = hsusbd_in_len(u32Len, g_hsusbd_sInfo->gu32HidReportSize[gUsbCmd.wIndex & 0xfful]);   /* eSPL patch 0061 */
            }
            break;
        }
        /* Get String Descriptor */
        case DESC_STRING:
        {
            /* eSPL patch 0013 (ERR_CL_M46X_111): index bounded by gu32StringCount (0: vendor limit 8), NULL entries STALL */
            if((g_hsusbd_sInfo->gu8StringDesc != NULL) &&
               (u32Idx < ((g_hsusbd_sInfo->gu32StringCount != 0ul) ? g_hsusbd_sInfo->gu32StringCount : 8ul)) &&
               (g_hsusbd_sInfo->gu8StringDesc[u32Idx] != NULL))
            {
                pu8Desc = g_hsusbd_sInfo->gu8StringDesc[u32Idx];
                u32Len = hsusbd_in_len(u32Len, pu8Desc[0]);             /* eSPL patch 0061 */
            }
            break;
        }
        default:
            break;
    }
    if(pu8Desc == NULL)                                                 /* eSPL patch 0061 */
    {
        /* Not support. Reply STALL. */
        g_hsusbd_CtrlZero = (uint8_t)0ul;                               /* eSPL patch 0061 */
        HSUSBD_SET_CEP_STATE(HSUSBD_CEPCTL_STALLEN_Msk);
        return 1;
    }
    HSUSBD_PrepareCtrlIn((uint8_t *)pu8Desc, u32Len);
    return 0;
}


/**
 * @brief       Process USB standard request
 *
 * @param[in]   None
 *
 * @return      None
 *
 * @details     This function is used to process USB Standard Request.
 */
/* eSPL patch 0034 (ERR_CL_M46X_113): Chapter 9 checks of CLEAR_FEATURE / SET_FEATURE. Accepted:
   ENDPOINT_HALT (0) to an endpoint, DEVICE_REMOTE_WAKEUP (1) to the device, and for SET_FEATURE
   TEST_MODE (2) and the OTG selectors 3..5 to the device. The selector is compared as a whole
   (vendor: "wValue & 3" / "wValue & 1", selector 3 also set remote wake-up). */
/* eSPL patch 0061 (ERR_CL_M46X_190): 1 when the configuration of the current speed holds an OTG descriptor */
static int32_t hsusbd_has_otg_desc(void)                                /* eSPL patch 0061 */
{
    const uint8_t *pu8Cfg = hsusbd_cur_config();                        /* eSPL patch 0061 */
    uint32_t u32Total;                                                  /* eSPL patch 0061 */
    uint32_t u32Pos = 0ul;                                              /* eSPL patch 0061 */

    if(pu8Cfg == NULL)                                                  /* eSPL patch 0061 */
    {
        return 0;                                                       /* eSPL patch 0061 */
    }
    u32Total = hsusbd_total_len(pu8Cfg);                                /* eSPL patch 0061 */
    while((u32Pos + 2ul) <= u32Total)                                   /* eSPL patch 0061 */
    {
        if(pu8Cfg[u32Pos] < 2u)                                         /* eSPL patch 0061: bLength 0 / 1 ends */
        {
            return 0;                                                   /* eSPL patch 0061 */
        }
        if(pu8Cfg[u32Pos + 1ul] == DESC_OTG)                            /* eSPL patch 0061 */
        {
            return 1;                                                   /* eSPL patch 0061 */
        }
        u32Pos += pu8Cfg[u32Pos];                                       /* eSPL patch 0061 */
    }
    return 0;                                                           /* eSPL patch 0061 */
}

static int32_t hsusbd_feature_ok(void)                                  /* eSPL patch 0034 */
{
    uint32_t u32Rcpt = (uint32_t)gUsbCmd.bmRequestType & 0x1Ful;        /* eSPL patch 0034 */
    uint32_t u32Sel = (uint32_t)gUsbCmd.wValue;                         /* eSPL patch 0034 */

    if((u32Sel == FEATURE_ENDPOINT_HALT) && (u32Rcpt == 2ul))           /* eSPL patch 0034 */
    {
        return 1;                                                       /* eSPL patch 0034 */
    }
    if((u32Sel == FEATURE_DEVICE_REMOTE_WAKEUP) && (u32Rcpt == 0ul))    /* eSPL patch 0034 */
    {
        /* eSPL patch 0070 (ERR_CL_M46X_272): wIndex 0 for a device feature (USB 2.0 9.4.1, 9.4.9; usbd 0065) */
        if(gUsbCmd.wIndex != 0u)                                        /* eSPL patch 0070 */
        {
            return 0;                                                   /* eSPL patch 0070 */
        }
        /* eSPL patch 0061 (ERR_CL_M46X_190): SET only when bmAttributes D5 (remote wake-up) is set */
        if((gUsbCmd.bRequest == SET_FEATURE) && ((hsusbd_cfg_byte(7ul) & 0x20ul) == 0ul))   /* eSPL patch 0061, 0066 (257) */
        {
            return 0;                                                   /* eSPL patch 0061 */
        }
        return 1;                                                       /* eSPL patch 0034 */
    }
    /* eSPL patch 0061 (ERR_CL_M46X_190): TEST_MODE (2) with wIndex low byte 0 and test selector 1..5 (USB 2.0 9.4.9,
       Table 9-7); vendor / 0034: any wIndex ACKed, an unknown selector did nothing */
    /* eSPL patch 0071 (ERR_CL_M46X_284): only at high speed (USB 2.0 7.1.20, 9.4.9: the test modes are high-speed
       signalling; HSUSBD->TEST drives the high-speed transceiver) */
    if((gUsbCmd.bRequest == SET_FEATURE) && (u32Rcpt == 0ul) && (u32Sel == 2ul))   /* eSPL patch 0061 */
    {
        return (((gUsbCmd.wIndex & 0xfful) == 0ul) && ((gUsbCmd.wIndex >> 8) >= 1ul) && ((gUsbCmd.wIndex >> 8) <= 5ul) &&
                ((HSUSBD->OPER & HSUSBD_OPER_CURSPD_Msk) != 0ul)) ? 1 : 0;   /* eSPL patch 0061, 0071 */
    }
    /* eSPL patch 0061 (ERR_CL_M46X_190): OTG selectors 3..5 only with an OTG descriptor (3 wrote HSOTG->CTL) */
    if((gUsbCmd.bRequest == SET_FEATURE) && (u32Rcpt == 0ul) && (u32Sel >= 3ul) && (u32Sel <= 5ul) &&
       (hsusbd_has_otg_desc() != 0) && (gUsbCmd.wIndex == 0u))          /* eSPL patch 0034, 0061, 0070 (ERR_CL_M46X_272) */
    {
        return 1;                                                       /* eSPL patch 0034 */
    }
    return 0;                                                           /* eSPL patch 0034 */
}

/* eSPL patch 0057 (ERR_CL_M46X_174): 1 when endpoint i (EPA..) is the endpoint address u32EpAddr of a request
   (wIndex: number 3:0, direction 7): enabled, EPNUM and EPDIR equal. The vendor code compared EPNUM only, so a
   halt request for OUT1 also halted / cleared IN1. */
static int32_t hsusbd_ep_match(uint32_t i, uint32_t u32EpAddr)          /* eSPL patch 0057 */
{
    uint32_t u32Cfg = HSUSBD->EP[i].EPCFG;                              /* eSPL patch 0057 */
    uint32_t u32Dir = ((u32EpAddr & 0x80ul) != 0ul) ? HSUSBD_EPCFG_EPDIR_Msk : 0ul;   /* eSPL patch 0057 */

    return (((u32Cfg & HSUSBD_EPCFG_EPEN_Msk) != 0ul) &&                /* eSPL patch 0057 */
            (((u32Cfg & HSUSBD_EPCFG_EPNUM_Msk) >> HSUSBD_EPCFG_EPNUM_Pos) == (u32EpAddr & 0xFul)) &&   /* eSPL patch 0057 */
            ((u32Cfg & HSUSBD_EPCFG_EPDIR_Msk) == u32Dir)) ? 1 : 0;     /* eSPL patch 0057 */
}

/* eSPL patch 0061 (ERR_CL_M46X_190): 1 when wIndex names an endpoint of the current state (USB 2.0 9.4.1, 9.4.5,
   9.4.9): reserved bits 6:4 and the upper byte 0; endpoint 0 (control) always; endpoints 1..15 only in the
   Configured state and only when they exist. Vendor: wIndex 0x0131 acted on OUT1, a missing endpoint gave
   status 0 / a silent ACK. */
static int32_t hsusbd_ep_ok(void)                                       /* eSPL patch 0061 */
{
    uint32_t i;                                                         /* eSPL patch 0061 */

    if((gUsbCmd.wIndex & 0xFF70ul) != 0ul)                              /* eSPL patch 0061 */
    {
        return 0;                                                       /* eSPL patch 0061 */
    }
    if((gUsbCmd.wIndex & 0xFul) == 0ul)                                 /* eSPL patch 0061: control endpoint */
    {
        return 1;                                                       /* eSPL patch 0061 */
    }
    if(g_hsusbd_UsbConfig == 0u)                                        /* eSPL patch 0061: Address state */
    {
        return 0;                                                       /* eSPL patch 0061 */
    }
    for(i = 0ul; i < HSUSBD_MAX_EP; i++)                                /* eSPL patch 0061 */
    {
        if(hsusbd_ep_match(i, gUsbCmd.wIndex) != 0)                     /* eSPL patch 0061 */
        {
            return 1;                                                   /* eSPL patch 0061 */
        }
    }
    return 0;                                                           /* eSPL patch 0061 */
}

/* eSPL patch 0061 (ERR_CL_M46X_190): 1 when wIndex names an interface of the current configuration (9.4.4, 9.4.5) */
static int32_t hsusbd_if_ok(void)                                       /* eSPL patch 0061 */
{
    return ((g_hsusbd_UsbConfig != 0u) && (gUsbCmd.wIndex < hsusbd_cfg_byte(4ul))) ? 1 : 0;   /* eSPL patch 0061, 0066 (257) */
}

void HSUSBD_StandardRequest(void)
{
    /* clear global variables for new request */
    g_hsusbd_CtrlInPointer = 0;
    g_hsusbd_CtrlInSize = 0ul;

    if((gUsbCmd.bmRequestType & 0x80ul) == 0x80ul)    /* request data transfer direction */
    {
        /* Device to host */
        switch(gUsbCmd.bRequest)
        {
            case GET_CONFIGURATION:
            {
                /* eSPL patch 0071 (ERR_CL_M46X_284): wValue 0, wIndex 0 (USB 2.0 Table 9-3) */
                if((gUsbCmd.bmRequestType != 0x80u) || (gUsbCmd.wValue != 0u) || (gUsbCmd.wIndex != 0u))   /* eSPL patch 0066 (ERR_CL_M46X_261): device; 0071 */
                {
                    HSUSBD_SET_CEP_STATE(HSUSBD_CEPCTL_STALLEN_Msk);   /* eSPL patch 0066 */
                    break;                                              /* eSPL patch 0066 */
                }
                /* Return current configuration setting */
                HSUSBD_PrepareCtrlIn((uint8_t *)&g_hsusbd_UsbConfig, hsusbd_req_len(1ul));   /* eSPL patch 0066 (260) */

                hsusbd_in_start();                                  /* eSPL patch 0069 (ERR_CL_M46X_266) */
                break;
            }
            case GET_DESCRIPTOR:
            {
                if(!HSUSBD_GetDescriptor())
                {
                    hsusbd_in_start();                              /* eSPL patch 0069 (ERR_CL_M46X_266) */
                }
                break;
            }
            case GET_INTERFACE:
            {
                if((hsusbd_if_ok() == 0) || (gUsbCmd.bmRequestType != 0x81u) ||
                   (gUsbCmd.wValue != 0u))                              /* eSPL patch 0061 (ERR_CL_M46X_190), 0066 (261), 0071 (284) */
                {
                    HSUSBD_SET_CEP_STATE(HSUSBD_CEPCTL_STALLEN_Msk);   /* eSPL patch 0061 */
                    break;                                              /* eSPL patch 0061 */
                }
                /* Return current interface setting */
                /* eSPL patch 0066 (ERR_CL_M46X_261): alternate setting of interface wIndex (vendor: one byte shared by all
                   interfaces); an interface from HSUSBD_MAX_IF on has only alternate setting 0 */
                g_hsusbd_buf[0] = (gUsbCmd.wIndex < HSUSBD_MAX_IF) ? g_hsusbd_UsbAltInterface[gUsbCmd.wIndex] : (uint8_t)0u;   /* eSPL patch 0066 */
                HSUSBD_PrepareCtrlIn(g_hsusbd_buf, hsusbd_req_len(1ul));   /* eSPL patch 0066 (260) */

                hsusbd_in_start();                                  /* eSPL patch 0069 (ERR_CL_M46X_266) */
                break;
            }
            case GET_STATUS:
            {
                /* eSPL patch 0034 (ERR_CL_M46X_113): unknown recipient -> STALL (vendor: stale byte sent) */
                /* eSPL patch 0070 (ERR_CL_M46X_272): wValue 0, wIndex 0 for the device recipient (table 9-3; usbd
                   0065 / 0070) */
                if((gUsbCmd.bmRequestType < 0x80ul) || (gUsbCmd.bmRequestType > 0x82ul) || (gUsbCmd.wValue != 0u) ||
                   ((gUsbCmd.bmRequestType == 0x80ul) && (gUsbCmd.wIndex != 0u)))   /* eSPL patch 0034, 0070 */
                {
                    HSUSBD_SET_CEP_STATE(HSUSBD_CEPCTL_STALLEN_Msk);   /* eSPL patch 0034 */
                    break;                                              /* eSPL patch 0034 */
                }
                /* eSPL patch 0061 (ERR_CL_M46X_190): interface / endpoint of the current state only */
                if(((gUsbCmd.bmRequestType == 0x81ul) && (hsusbd_if_ok() == 0)) ||
                   ((gUsbCmd.bmRequestType == 0x82ul) && (hsusbd_ep_ok() == 0)))   /* eSPL patch 0061 */
                {
                    HSUSBD_SET_CEP_STATE(HSUSBD_CEPCTL_STALLEN_Msk);   /* eSPL patch 0061 */
                    break;                                              /* eSPL patch 0061 */
                }
                /* Device */
                if(gUsbCmd.bmRequestType == 0x80ul)
                {
                    uint8_t u8Tmp;

                    u8Tmp = (uint8_t)0ul;
                    if((hsusbd_cfg_byte(7ul) & 0x40ul) == 0x40ul)      /* eSPL patch 0066 (ERR_CL_M46X_257) */
                    {
                        u8Tmp |= (uint8_t)1ul; /* Self-Powered/Bus-Powered */
                    }
                    if((hsusbd_cfg_byte(7ul) & 0x20ul) == 0x20ul)      /* eSPL patch 0066 (ERR_CL_M46X_257) */
                    {
                        u8Tmp |= (uint8_t)(g_hsusbd_RemoteWakeupEn << 1ul); /* Remote wake up */
                    }
                    g_hsusbd_buf[0] = u8Tmp;
                }
                /* Interface */
                else if(gUsbCmd.bmRequestType == 0x81ul)
                {
                    g_hsusbd_buf[0] = (uint8_t)0ul;
                }
                /* Endpoint */
                else if(gUsbCmd.bmRequestType == 0x82ul)
                {
                    uint32_t i, u32Halt = 0ul;                          /* eSPL patch 0057 (ERR_CL_M46X_174) */

                    if((gUsbCmd.wIndex & 0xful) == 0ul)                 /* eSPL patch 0057: control endpoint */
                    {
                        u32Halt = HSUSBD->CEPCTL & HSUSBD_CEPCTL_STALLEN_Msk;   /* eSPL patch 0057 */
                    }
                    for(i = 0ul; i < HSUSBD_MAX_EP; i++)                /* eSPL patch 0057: number and direction */
                    {
                        if(hsusbd_ep_match(i, gUsbCmd.wIndex) != 0)     /* eSPL patch 0057 */
                        {
                            u32Halt |= HSUSBD->EP[i].EPRSPCTL & HSUSBD_EP_RSPCTL_HALT;   /* eSPL patch 0057 */
                        }
                    }
                    g_hsusbd_buf[0] = (u32Halt != 0ul) ? (uint8_t)1 : (uint8_t)0;   /* eSPL patch 0057 */
                }
                g_hsusbd_buf[1] = (uint8_t)0ul;
                HSUSBD_PrepareCtrlIn(g_hsusbd_buf, hsusbd_req_len(2ul));   /* eSPL patch 0066 (ERR_CL_M46X_260) */
                hsusbd_in_start();                                  /* eSPL patch 0069 (ERR_CL_M46X_266) */
                break;
            }
            default:
            {
                /* Setup error, stall the device */
                HSUSBD_SET_CEP_STATE(HSUSBD_CEPCTL_STALLEN_Msk);
                break;
            }
        }
    }
    else
    {
        /* Host to device */
        /* eSPL patch 0071 (ERR_CL_M46X_284): every standard host-to-device request the driver answers has no data stage
           (SET_DESCRIPTOR is not supported); wLength != 0 is STALLed (USB 2.0 Table 9-3). Vendor: the status stage was
           opened while the host sent a data stage. */
        if(gUsbCmd.wLength != 0u)                                       /* eSPL patch 0071 */
        {
            HSUSBD_SET_CEP_STATE(HSUSBD_CEPCTL_STALLEN_Msk);           /* eSPL patch 0071 */
            return;                                                     /* eSPL patch 0071 */
        }
        switch(gUsbCmd.bRequest)
        {
            case CLEAR_FEATURE:
            {
                if((hsusbd_feature_ok() == 0) ||
                   ((gUsbCmd.wValue == FEATURE_ENDPOINT_HALT) && (hsusbd_ep_ok() == 0)))   /* eSPL patch 0034, 0061 */
                {
                    HSUSBD_SET_CEP_STATE(HSUSBD_CEPCTL_STALLEN_Msk);   /* eSPL patch 0034 */
                    break;                                              /* eSPL patch 0034 */
                }
                /* eSPL patch 0066 (ERR_CL_M46X_262): the endpoint halt is cleared once, after the status stage, in
                   HSUSBD_UpdateDeviceState (MODE kept, lock honored). Vendor: also here before the status stage with a
                   different mask (0xEF wrote ZEROLEN / SHORTTXEN / DISBUF back).
                   eSPL patch 0071 (ERR_CL_M46X_286): remote wake-up is cleared there too (vendor: here as well). */
                /* Status stage */
                HSUSBD_CLR_CEP_INT_FLAG(HSUSBD_CEPINTSTS_STSDONEIF_Msk);
                HSUSBD_SET_CEP_STATE(HSUSBD_CEPCTL_NAKCLR);
                HSUSBD_ENABLE_CEP_INT(HSUSBD_CEPINTEN_STSDONEIEN_Msk);
                break;
            }
            case SET_ADDRESS:
            {
                /* eSPL patch 0079 (ERR_CL_M46X_347): wIndex 0 (USB 2.0 Table 9-3) */
                if((gUsbCmd.wValue > 127u) || (gUsbCmd.bmRequestType != 0x00u) ||
                   (gUsbCmd.wIndex != 0u))                              /* eSPL patch 0034 (ERR_CL_M46X_113): address 0..127; 0066 (261): device; 0079 */
                {
                    HSUSBD_SET_CEP_STATE(HSUSBD_CEPCTL_STALLEN_Msk);   /* eSPL patch 0034 */
                    break;                                              /* eSPL patch 0034 */
                }
                g_hsusbd_UsbAddr = (uint8_t)gUsbCmd.wValue;
                /* Status Stage */
                HSUSBD_CLR_CEP_INT_FLAG(HSUSBD_CEPINTSTS_STSDONEIF_Msk);
                HSUSBD_SET_CEP_STATE(HSUSBD_CEPCTL_NAKCLR);
                HSUSBD_ENABLE_CEP_INT(HSUSBD_CEPINTEN_STSDONEIEN_Msk);
                break;
            }
            case SET_CONFIGURATION:
            {
                /* eSPL patch 0034 (ERR_CL_M46X_113): 0 or bConfigurationValue only */
                /* eSPL patch 0066 (ERR_CL_M46X_257, 261): value of the current speed's configuration, device recipient */
                /* eSPL patch 0079 (ERR_CL_M46X_347): wIndex 0 (USB 2.0 Table 9-3) */
                if((gUsbCmd.wValue > 0xFFu) || (gUsbCmd.bmRequestType != 0x00u) || (gUsbCmd.wIndex != 0u) ||
                   ((gUsbCmd.wValue != 0u) && (gUsbCmd.wValue != hsusbd_cfg_byte(5ul))))   /* eSPL patch 0034, 0066, 0079 */
                {
                    HSUSBD_SET_CEP_STATE(HSUSBD_CEPCTL_STALLEN_Msk);   /* eSPL patch 0034 */
                    break;                                              /* eSPL patch 0034 */
                }
                g_hsusbd_UsbConfig = (uint8_t)gUsbCmd.wValue;
                /* eSPL patch 0061 (ERR_CL_M46X_187): configured only for a non-zero value (vendor: 1 also after
                   SET_CONFIGURATION(0)); alternate setting 0 (USB 2.0 9.4.7) */
                g_hsusbd_Configured = (gUsbCmd.wValue != 0u) ? (uint8_t)1ul : (uint8_t)0ul;   /* eSPL patch 0061 */
                {
                    uint32_t i;                                         /* eSPL patch 0066 (ERR_CL_M46X_261) */

                    for(i = 0ul; i < HSUSBD_MAX_IF; i++)                /* eSPL patch 0066: every interface */
                    {
                        g_hsusbd_UsbAltInterface[i] = (uint8_t)0ul;     /* eSPL patch 0061, 0066 */
                    }
                }
                /* Status stage */
                HSUSBD_CLR_CEP_INT_FLAG(HSUSBD_CEPINTSTS_STSDONEIF_Msk);
                HSUSBD_SET_CEP_STATE(HSUSBD_CEPCTL_NAKCLR);
                HSUSBD_ENABLE_CEP_INT(HSUSBD_CEPINTEN_STSDONEIEN_Msk);
                break;
            }
            case SET_FEATURE:
            {
                if((hsusbd_feature_ok() == 0) ||
                   ((gUsbCmd.wValue == FEATURE_ENDPOINT_HALT) && (hsusbd_ep_ok() == 0)))   /* eSPL patch 0034, 0061 */
                {
                    HSUSBD_SET_CEP_STATE(HSUSBD_CEPCTL_STALLEN_Msk);   /* eSPL patch 0034 */
                    break;                                              /* eSPL patch 0034 */
                }
                if(gUsbCmd.wValue == 2ul)               /* TEST_MODE */  /* eSPL patch 0034: whole selector */
                {
                    g_hsusbd_EnableTestMode = (uint8_t)1ul;
                    g_hsusbd_TestSelector = (uint8_t)(gUsbCmd.wIndex >> 8);
                }
                if(gUsbCmd.wValue == 3ul)               /* HNP ebable */ /* eSPL patch 0034 */
                {
                    HSOTG->CTL |= (HSOTG_CTL_HNPREQEN_Msk | HSOTG_CTL_BUSREQ_Msk);
                }
                /* eSPL patch 0071 (ERR_CL_M46X_286): remote wake-up is set in HSUSBD_UpdateDeviceState after the status
                   stage (vendor: here as well) */
                /* Status stage */
                HSUSBD_CLR_CEP_INT_FLAG(HSUSBD_CEPINTSTS_STSDONEIF_Msk);
                HSUSBD_SET_CEP_STATE(HSUSBD_CEPCTL_NAKCLR);
                HSUSBD_ENABLE_CEP_INT(HSUSBD_CEPINTEN_STSDONEIEN_Msk);
                break;
            }
            case SET_INTERFACE:
            {
                /* eSPL patch 0034 (ERR_CL_M46X_113): configured state and wIndex < bNumInterfaces */
                /* eSPL patch 0066 (ERR_CL_M46X_257, 261): bNumInterfaces of the current speed, interface recipient,
                   wValue 0..255 (vendor: upper byte cut off), alternate setting stored per interface; an interface from
                   HSUSBD_MAX_IF on accepts alternate setting 0 only. The data toggle of the interface's endpoints
                   (USB 2.0 9.1.1.5) is left to g_hsusbd_pfnSetInterface: the driver does not know the endpoints of an
                   interface. */
                if((g_hsusbd_UsbConfig == 0u) || (gUsbCmd.wIndex >= hsusbd_cfg_byte(4ul)) ||
                   (gUsbCmd.bmRequestType != 0x01u) || (gUsbCmd.wValue > 0xFFu) ||
                   ((gUsbCmd.wIndex >= HSUSBD_MAX_IF) && (gUsbCmd.wValue != 0u)) ||
                   (hsusbd_alt_exists(gUsbCmd.wIndex, gUsbCmd.wValue) == 0ul))   /* eSPL patch 0034, 0066, 0079 (ERR_CL_M46X_347) */
                {
                    HSUSBD_SET_CEP_STATE(HSUSBD_CEPCTL_STALLEN_Msk);   /* eSPL patch 0034 */
                    break;                                              /* eSPL patch 0034 */
                }
                if(gUsbCmd.wIndex < HSUSBD_MAX_IF)                      /* eSPL patch 0066 */
                {
                    g_hsusbd_UsbAltInterface[gUsbCmd.wIndex] = (uint8_t)gUsbCmd.wValue;   /* eSPL patch 0066 */
                }
                if(g_hsusbd_pfnSetInterface != NULL)
                {
                    g_hsusbd_pfnSetInterface((uint32_t)gUsbCmd.wValue);   /* eSPL patch 0066: same value, now 0..255 */
                }
                /* Status stage */
                HSUSBD_CLR_CEP_INT_FLAG(HSUSBD_CEPINTSTS_STSDONEIF_Msk);
                HSUSBD_SET_CEP_STATE(HSUSBD_CEPCTL_NAKCLR);
                HSUSBD_ENABLE_CEP_INT(HSUSBD_CEPINTEN_STSDONEIEN_Msk);
                break;
            }
            default:
            {
                /* Setup error, stall the device */
                HSUSBD_SET_CEP_STATE(HSUSBD_CEPCTL_STALLEN_Msk);
                break;
            }
        }
    }
}

/**
 * @brief       Update Device State
 *
 * @param[in]   None
 *
 * @return      None
 *
 * @details     This function is used to update Device state when Setup packet complete
 */
/** @cond HIDDEN_SYMBOLS */
#define TEST_J                  0x01ul
#define TEST_K                  0x02ul
#define TEST_SE0_NAK            0x03ul
#define TEST_PACKET             0x04ul
#define TEST_FORCE_ENABLE       0x05ul
/** @endcond HIDDEN_SYMBOLS */

void HSUSBD_UpdateDeviceState(void)
{
    /* eSPL patch 0066 (ERR_CL_M46X_254): only a standard host-to-device request changes the device state. Vendor: the
       request code alone was compared, so the status stage of a class / vendor request with code 1, 3, 5 or 9 (HID
       GET_REPORT 0x01, SET_REPORT 0x09, vendor codes) cleared / set an endpoint halt (wValue 0: the endpoint named by
       the interface number in wIndex), changed remote wake-up or rewrote FADDR. */
    if((gUsbCmd.bmRequestType & 0xE0ul) != REQ_STANDARD)                /* eSPL patch 0066: direction 0, type 0 */
    {
        return;                                                         /* eSPL patch 0066 */
    }
    switch(gUsbCmd.bRequest)
    {
        case SET_ADDRESS:
        {
            HSUSBD_SET_ADDR(g_hsusbd_UsbAddr);
            break;
        }
        case SET_CONFIGURATION:
        {
            /* eSPL patch 0066 (ERR_CL_M46X_259): every SET_CONFIGURATION puts the endpoints to their default state
               (USB 2.0 9.1.1.5): data toggle DATA0 and halt cleared, MODE kept, stall lock ended. Vendor and 0061: only
               for configuration 0, so a halted endpoint or a toggle of the previous configuration survived
               SET_CONFIGURATION(1).
               eSPL patch 0071 (ERR_CL_M46X_285): an IN endpoint is also flushed, so a packet of the previous
               configuration left in its buffer is not sent with DATA0 of the new one. */
            uint32_t i;                                                 /* eSPL patch 0066 */

            for(i = 0ul; i < HSUSBD_MAX_EP; i++)
            {
                if((HSUSBD->EP[i].EPCFG & 0x1ul) == 0x1ul)
                {
                    uint32_t u32Flush = ((HSUSBD->EP[i].EPCFG & HSUSBD_EPCFG_EPDIR_Msk) != 0ul) ?
                                        HSUSBD_EP_RSPCTL_FLUSH : 0ul;   /* eSPL patch 0071: IN only */
                    /* eSPL patch 0061 (ERR_CL_M46X_133): MODE kept (vendor: TOGGLE alone set auto-validate) */
                    HSUSBD->EP[i].EPRSPCTL = (HSUSBD->EP[i].EPRSPCTL & HSUSBD_EPRSPCTL_MODE_Msk) | u32Flush |
                                             HSUSBD_EP_RSPCTL_TOGGLE;   /* eSPL patch 0061, 0071 */
                }
            }
            g_u32HsEpStallLock = 0ul;                                   /* eSPL patch 0066 */
            break;
        }
        case SET_FEATURE:
        {
            if(gUsbCmd.wValue == FEATURE_ENDPOINT_HALT)
            {
                uint32_t i;                                             /* eSPL patch 0057 (ERR_CL_M46X_174) */

                if((gUsbCmd.wIndex & 0xful) == 0ul)                     /* eSPL patch 0057: control endpoint */
                {
                    HSUSBD_SetStall(0ul);
                }
                for(i = 0ul; i < HSUSBD_MAX_EP; i++)                    /* eSPL patch 0057: vendor HSUSBD_SetStall(number) */
                {
                    if(hsusbd_ep_match(i, gUsbCmd.wIndex) != 0)         /* eSPL patch 0057 */
                    {
                        HSUSBD_HaltEp(i);                               /* eSPL patch 0057, 0066 (ERR_CL_M46X_258): IN flushed */
                    }
                }
            }
            else if(g_hsusbd_EnableTestMode)
            {
                g_hsusbd_EnableTestMode = (uint8_t)0ul;
                if(g_hsusbd_TestSelector == TEST_J)
                {
                    HSUSBD->TEST = TEST_J;
                }
                else if(g_hsusbd_TestSelector == TEST_K)
                {
                    HSUSBD->TEST = TEST_K;
                }
                else if(g_hsusbd_TestSelector == TEST_SE0_NAK)
                {
                    HSUSBD->TEST = TEST_SE0_NAK;
                }
                else if(g_hsusbd_TestSelector == TEST_PACKET)
                {
                    HSUSBD->TEST = TEST_PACKET;
                }
                else if(g_hsusbd_TestSelector == TEST_FORCE_ENABLE)
                {
                    HSUSBD->TEST = TEST_FORCE_ENABLE;
                }
            }
            if(gUsbCmd.wValue == FEATURE_DEVICE_REMOTE_WAKEUP)     /* eSPL patch 0034: whole selector */
            {
                g_hsusbd_RemoteWakeupEn = (uint8_t)1ul;
            }
            break;
        }
        case CLEAR_FEATURE:
        {
            if(gUsbCmd.wValue == FEATURE_ENDPOINT_HALT)
            {
                uint32_t i;                                             /* eSPL patch 0057 (ERR_CL_M46X_174) */

                /* eSPL patch 0034 (ERR_CL_M46X_114): a locked endpoint keeps its halt (vendor
                   honored the lock only for the toggle reset and cleared the stall here).
                   eSPL patch 0057 (ERR_CL_M46X_174): only the addressed endpoint (number and direction);
                   the vendor HSUSBD_ClearStall(number) cleared every endpoint of that number. */
                for(i = 0ul; i < HSUSBD_MAX_EP; i++)                    /* eSPL patch 0057 */
                {
                    if((hsusbd_ep_match(i, gUsbCmd.wIndex) != 0) && ((g_u32HsEpStallLock & (1ul << i)) == 0ul))   /* eSPL patch 0057 */
                    {
                        HSUSBD->EP[i].EPRSPCTL = (HSUSBD->EP[i].EPRSPCTL & HSUSBD_EPRSPCTL_MODE_Msk) | HSUSBD_EP_RSPCTL_TOGGLE;   /* eSPL patch 0057: MODE kept (record 133) */
                    }
                }
            }
            else if(gUsbCmd.wValue == FEATURE_DEVICE_REMOTE_WAKEUP)
            {
                g_hsusbd_RemoteWakeupEn = (uint8_t)0ul;
            }
            break;
        }
        default:
            break;
    }
}


/**
 * @brief       Prepare Control IN transaction
 *
 * @param[in]   pu8Buf      Control IN data pointer
 * @param[in]   u32Size     IN transfer size
 *
 * @return      None
 *
 * @details     This function is used to prepare Control IN transfer
 */
void HSUSBD_PrepareCtrlIn(uint8_t pu8Buf[], uint32_t u32Size)
{
    g_hsusbd_CtrlInPointer = pu8Buf;
    g_hsusbd_CtrlInSize = u32Size;
}



/**
 * @brief       Start Control IN transfer
 *
 * @param[in]   None
 *
 * @return      None
 *
 * @details     This function is used to start Control IN
 */
void HSUSBD_CtrlIn(void)
{
    uint32_t volatile i, cnt;
    uint8_t u8Value;
    if(g_hsusbd_CtrlInSize >= g_hsusbd_CtrlMaxPktSize)
    {
        /* Data size > MXPLD */
        cnt = g_hsusbd_CtrlMaxPktSize >> 2;
        for(i = 0ul; i < cnt; i++)
        {
            /* eSPL patch 0049 (ERR_CL_M46X_115): byte loads, the descriptor may be unaligned (vendor 32-bit
               load faulted with UNALIGN_TRP); little-endian word as before */
            HSUSBD->CEPDAT = (uint32_t)g_hsusbd_CtrlInPointer[0] | ((uint32_t)g_hsusbd_CtrlInPointer[1] << 8) |
                             ((uint32_t)g_hsusbd_CtrlInPointer[2] << 16) | ((uint32_t)g_hsusbd_CtrlInPointer[3] << 24);   /* eSPL patch 0049 */
            g_hsusbd_CtrlInPointer = (uint8_t *)(g_hsusbd_CtrlInPointer + 4ul);
        }
        HSUSBD_START_CEP_IN(g_hsusbd_CtrlMaxPktSize);
        g_hsusbd_CtrlInSize -= g_hsusbd_CtrlMaxPktSize;
    }
    else
    {
        /* Data size <= MXPLD */
        cnt = g_hsusbd_CtrlInSize;
        for(i = 0ul; i < cnt; i++)
        {
            u8Value = *(uint8_t *)(g_hsusbd_CtrlInPointer + i);
            outpb(&HSUSBD->CEPDAT, u8Value);
        }

        HSUSBD_START_CEP_IN(g_hsusbd_CtrlInSize);
        g_hsusbd_CtrlInPointer = 0;
        g_hsusbd_CtrlInSize = 0ul;
    }
}

/**
 * @brief       Start Control OUT transaction
 *
 * @param[in]   pu8Buf      Control OUT data pointer
 * @param[in]   u32Size     OUT transfer size
 *
 * @retval      HSUSBD_OK           HSUSBD operation OK.
 * @retval      HSUSBD_ERR_TIMEOUT  HSUSBD operation abort due to timeout error.
 * @retval      HSUSBD_ERR_FAIL     Received byte count differs from u32Size (eSPL patch 0013):
 *                                  at most u32Size bytes are stored, extra bytes are drained.
 *                                  Also (eSPL patch 0066): new SETUP, bus reset or VBUS lost during the data stage;
 *                                  pu8Buf NULL with u32Size > 0. u32Size 0 returns HSUSBD_OK, nothing read.
 *
 * @details     This function is used to start Control OUT transfer
 */
int32_t HSUSBD_CtrlOut(uint8_t pu8Buf[], uint32_t u32Size)
{
    uint32_t volatile i;
    uint32_t u32TimeOutCnt = HSUSBD_TIMEOUT;
    uint32_t u32RxCnt;   /* eSPL patch 0013 */
    uint32_t u32Done = 0ul;                                            /* eSPL patch 0061 */

    /* eSPL patch 0061 (ERR_CL_M46X_193, Contract): the data stage may have several packets; packets are read until
       u32Size bytes or a short packet arrived (USB 2.0 5.5.3). The controller accepts the next OUT packet when the
       buffer has room (eSPL TinyUSB port, board: OUT data stages up to 512 bytes), no CEPCTL write is needed. RXPK
       is cleared before the buffer is read: the next packet can only arrive after the read, its flag is kept.
       Vendor: one packet; wLength above the EP0 packet size always returned HSUSBD_ERR_FAIL. */
    /* eSPL patch 0066 (ERR_CL_M46X_256, Contract): no data stage (u32Size 0): HSUSBD_OK at once, nothing read (vendor:
       waited HSUSBD_TIMEOUT for a packet that never comes); a NULL buffer with u32Size > 0: HSUSBD_ERR_FAIL */
    if(u32Size == 0ul)                                                 /* eSPL patch 0066 */
    {
        return HSUSBD_OK;                                              /* eSPL patch 0066 */
    }
    if(pu8Buf == NULL)                                                 /* eSPL patch 0066 */
    {
        return HSUSBD_ERR_FAIL;                                        /* eSPL patch 0066 */
    }
    while(1)
    {
        uint32_t u32Sts = HSUSBD->CEPINTSTS;                           /* eSPL patch 0066 */
        uint32_t u32Lost = 0ul;                                        /* eSPL patch 0066 */

        if((u32Sts & HSUSBD_CEPINTSTS_RXPKIF_Msk) == 0ul)              /* eSPL patch 0066 */
        {
            /* eSPL patch 0066 (ERR_CL_M46X_256, Contract): the data stage ends with HSUSBD_ERR_FAIL at once when the
               host sends a new SETUP, resets the bus or VBUS goes away (vendor: the loop, called from the USB
               interrupt, waited HSUSBD_TIMEOUT = SystemCoreClock polls, seconds, and the new SETUP was answered late).
               The buffer is not read: the SETUP data belongs to the next request. */
            if(((u32Sts & HSUSBD_CEPINTSTS_SETUPPKIF_Msk) != 0ul) ||
               ((HSUSBD->BUSINTSTS & HSUSBD_BUSINTSTS_RSTIF_Msk) != 0ul) ||
               ((HSUSBD->PHYCTL & HSUSBD_PHYCTL_VBUSDET_Msk) == 0ul))  /* eSPL patch 0066 */
            {
                return HSUSBD_ERR_FAIL;                                /* eSPL patch 0066 */
            }
            /* eSPL patch 0066 (ERR_CL_M46X_256): a data packet whose reception started while SETUPPK was still set
               (late interrupt at the SETUP) is stored without RXPK (ERR_CL_M46X_211, eSPL TinyUSB port U-28, board
               2026-12-08). Data in the buffer without RXPK is that packet; order RXPK, count, RXPK | SETUPPK again: a
               packet completing between the reads raises its flag and takes the normal path on the next loop. */
            u32RxCnt = HSUSBD->CEPDATCNT & HSUSBD_CEPDATCNT_DATCNT_Msk;  /* eSPL patch 0066 */
            if((u32RxCnt == 0ul) ||
               ((HSUSBD->CEPINTSTS & (HSUSBD_CEPINTSTS_RXPKIF_Msk | HSUSBD_CEPINTSTS_SETUPPKIF_Msk)) != 0ul))   /* eSPL patch 0066 */
            {
                if(--u32TimeOutCnt == 0) return HSUSBD_ERR_TIMEOUT;
                continue;                                              /* eSPL patch 0066 */
            }
            u32Lost = 1ul;                                             /* eSPL patch 0066 */
        }
        {
            /* eSPL patch 0013 (ERR_CL_M46X_112): read only the received bytes (CEPRXCNT), store at
               most u32Size of them and drain the rest, so no FIFO underflow and no leftover data */
            if(u32Lost == 0ul)                                         /* eSPL patch 0066: flag set, normal path */
            {
                u32RxCnt = HSUSBD->CEPRXCNT & HSUSBD_CEPRXCNT_RXCNT_Msk;   /* eSPL patch 0013 */
                HSUSBD->CEPINTSTS = HSUSBD_CEPINTSTS_RXPKIF_Msk;       /* eSPL patch 0061: before the read */
            }
            for(i = 0ul; i < u32RxCnt; i++)                            /* eSPL patch 0013 */
            {
                uint8_t u8Data = inpb(&HSUSBD->CEPDAT);                /* eSPL patch 0013 */
                if((u32Done + i) < u32Size)                            /* eSPL patch 0013, 0061 */
                {
                    pu8Buf[u32Done + i] = u8Data;                      /* eSPL patch 0013, 0061 */
                }
            }
            if((u32Done + u32RxCnt) > u32Size)                         /* eSPL patch 0061: more than wLength */
            {
                return HSUSBD_ERR_FAIL;                                /* eSPL patch 0013 */
            }
            u32Done += u32RxCnt;                                       /* eSPL patch 0061 */
            if(u32Done == u32Size)                                     /* eSPL patch 0061 */
            {
                break;
            }
            if(u32RxCnt < g_hsusbd_CtrlMaxPktSize)                     /* eSPL patch 0061: short packet, data ends */
            {
                return HSUSBD_ERR_FAIL;                                /* eSPL patch 0061: fewer than u32Size */
            }
            u32TimeOutCnt = HSUSBD_TIMEOUT;                            /* eSPL patch 0061: next packet */
            continue;                                                  /* eSPL patch 0061 */
        }
    }

    return HSUSBD_OK;
}

/**
 * @brief       Clear all software flags
 *
 * @param[in]   None
 *
 * @return      None
 *
 * @details     This function is used to clear all software control flag
 * @note        eSPL patch 0066 (ERR_CL_M46X_259, Contract): software state and FADDR only. The endpoint hardware (HALT,
 *              TOGGLE, buffers) and the DMA are the bus reset handler's: HSUSBD_ResetDMA() and HSUSBD_ConfigEp() (writes
 *              FLUSH | MODE, halt cleared) for every endpoint, as the vendor samples do after RSTIF.
 */
void HSUSBD_SwReset(void)
{
    /* Reset all variables for protocol */
    g_hsusbd_UsbAddr = (uint8_t)0ul;
    g_hsusbd_DmaDone = 0ul;
    g_hsusbd_ShortPacket = (uint8_t)0ul;
    g_hsusbd_Configured = (uint8_t)0ul;
    hsusbd_state_reset();                      /* eSPL patch 0061 (ERR_CL_M46X_187): Default state after bus reset */
    g_u32HsEpStallLock = 0ul;                  /* eSPL patch 0061: lock ends at reset (USBD_SwReset does the same) */

    /* Reset USB device address */
    HSUSBD_SET_ADDR(0ul);
}

/**
 * @brief       HSUSBD Set Vendor Request
 *
 * @param[in]   pfnVendorReq         Vendor Request Callback Function
 *
 * @return      None
 *
 * @details     This function is used to set HSUSBD vendor request callback function
 */
void HSUSBD_SetVendorRequest(HSUSBD_VENDOR_REQ pfnVendorReq)
{
    g_hsusbd_pfnVendorRequest = pfnVendorReq;
}


/*@}*/ /* end of group HSUSBD_EXPORTED_FUNCTIONS */

/*@}*/ /* end of group HSUSBD_Driver */

/*@}*/ /* end of group Standard_Driver */
