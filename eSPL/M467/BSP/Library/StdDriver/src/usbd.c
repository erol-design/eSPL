/**************************************************************************//**
 * @file     usbd.c
 * @version  V3.00
 * @brief    M460 series USBD driver source file
 *
 * @copyright SPDX-License-Identifier: Apache-2.0
 * @copyright Copyright (C) 2021 Nuvoton Technology Corp. All rights reserved.
*****************************************************************************/

#include <string.h>
#include "NuMicro.h"

#ifdef __cplusplus
extern "C"
{
#endif

/** @addtogroup Standard_Driver Standard Driver
  @{
*/

/** @addtogroup USBD_Driver USBD Driver
  @{
*/


/** @addtogroup USBD_EXPORTED_FUNCTIONS USBD Exported Functions
  @{
*/

/* Global variables for Control Pipe */
uint8_t g_usbd_SetupPacket[8] = {0ul};        /*!< Setup packet buffer */
volatile uint8_t g_usbd_RemoteWakeupEn = 0ul; /*!< Remote wake up function enable flag */

/**
 * @cond HIDDEN_SYMBOLS
 */
static uint8_t *g_usbd_CtrlInPointer = 0;
static uint8_t *g_usbd_CtrlOutPointer = 0;
static volatile uint32_t g_usbd_CtrlInSize = 0ul;
static volatile uint32_t g_usbd_CtrlOutSize = 0ul;
static volatile uint32_t g_usbd_CtrlOutSizeLimit = 0ul;
static volatile uint32_t g_usbd_UsbAddr = 0ul;
static volatile uint32_t g_usbd_UsbConfig = 0ul;
static volatile uint32_t g_usbd_CtrlMaxPktSize = 8ul;
/* eSPL patch 0065 (ERR_CL_M46X_249): alternate setting per interface, interfaces 0..USBD_ALT_IF_MAX-1 (vendor: one
   g_usbd_UsbAltInterface for all interfaces, GET_INTERFACE(1) returned the setting of interface 0). The
   SET_INTERFACE callback still gets the alternate setting only; the interface is g_usbd_SetupPacket[4]. */
#define USBD_ALT_IF_MAX 32ul                                            /* eSPL patch 0065 */
static volatile uint8_t g_usbd_UsbAltIf[USBD_ALT_IF_MAX];               /* eSPL patch 0065 */
static volatile uint8_t g_usbd_CtrlInZeroFlag = 0ul;
/**
 * @endcond
 */

/* eSPL patch 0060 (ERR_CL_M46X_180): protocol state of the Default state (USB 2.0 9.1.1.5): address 0, not
   configured, alternate setting 0, remote wake-up disabled, no control transfer pending. Vendor: USBD_SwReset kept
   configuration, address, alternate setting, remote wake-up and the ZLP flag of the last transfer. */
static void usbd_alt_reset(void)                                        /* eSPL patch 0065 */
{
    uint32_t i;                                                         /* eSPL patch 0065 */

    for(i = 0ul; i < USBD_ALT_IF_MAX; i++)                              /* eSPL patch 0065 */
    {
        g_usbd_UsbAltIf[i] = (uint8_t)0ul;                              /* eSPL patch 0065 */
    }
}

static void usbd_state_reset(void)                                      /* eSPL patch 0060 */
{
    g_usbd_UsbAddr = 0ul;                                               /* eSPL patch 0060 */
    g_usbd_UsbConfig = 0ul;                                             /* eSPL patch 0060 */
    usbd_alt_reset();                                                   /* eSPL patch 0060, 0065 */
    g_usbd_RemoteWakeupEn = (uint8_t)0ul;                               /* eSPL patch 0060 */
    g_usbd_CtrlInZeroFlag = (uint8_t)0ul;                               /* eSPL patch 0060 */
    /* eSPL patch 0070 (ERR_CL_M46X_270): no control transfer left from before (Open, bus reset), as hsusbd_state_reset */
    g_usbd_CtrlInPointer = 0;                                           /* eSPL patch 0070 */
    g_usbd_CtrlInSize = 0ul;                                            /* eSPL patch 0070 */
    g_usbd_CtrlOutPointer = 0;                                          /* eSPL patch 0070 */
    g_usbd_CtrlOutSize = 0ul;                                           /* eSPL patch 0070 */
    g_usbd_CtrlOutSizeLimit = 0ul;                                      /* eSPL patch 0070 */
}

const S_USBD_INFO_T *g_usbd_sInfo;                  /*!< A pointer for USB information structure */

VENDOR_REQ g_usbd_pfnVendorRequest       = NULL;    /*!< USB Vendor Request Functional Pointer */
CLASS_REQ g_usbd_pfnClassRequest         = NULL;    /*!< USB Class Request Functional Pointer */
SET_INTERFACE_REQ g_usbd_pfnSetInterface = NULL;    /*!< USB Set Interface Functional Pointer */
SET_CONFIG_CB g_usbd_pfnSetConfigCallback = NULL;   /*!< USB Set configuration callback function pointer */
uint32_t g_u32EpStallLock                = 0ul;     /*!< Bit map flag to lock specified EP when SET_FEATURE */
volatile uint32_t g_usbd_u32OpenError    = USBD_OPEN_OK;  /*!< eSPL patch 0076: why the last USBD_Open opened nothing */

/* eSPL patch 0076 (ERR_CL_M46X_143, CCL-2 CLK-11b): USB full speed needs 48 MHz within 0.25 % (USB 2.0
   7.1.11, 2500 ppm). USBD_Open checks the clock the application set up before it and opens nothing
   (no ATTR write, the device never connects) when the clock is clearly unusable:
   - USB device clock (APBCLK0.USBDCKEN) disabled;
   - USBSEL = PLL/2: PLL powered down, output disabled, in bypass, fed from HIRC (12 MHz RC, 1 %) instead of
     HXT, HXT or PLL not stable, or PLL / 2 / (USBDIV + 1) not 48 MHz within 0.25 % (PLL from __HXT);
   - USBSEL = HIRC48M: HIRC48M not enabled and stable.
   Contract (not checkable at open): with HIRC48M the RC must be trimmed by the HIRC auto trim
   (SYS_HIRCTCTL, reference LXT or USB SOF); the SOF reference works only after the host sends SOF, so the
   application enables it after the first SOF and handles TFAILIF / CLKERRIF (the trim stops by itself
   then). An untrimmed HIRC48M can enumerate on the bench and fail over temperature. */
static uint32_t usbd_clock_check(void)                                  /* eSPL patch 0076 */
{
    uint32_t u32Pll, u32NF, u32NR, u32NO, u32Freq;                      /* eSPL patch 0076 */
    static const uint8_t au8No[4] = {1u, 2u, 2u, 4u};                   /* eSPL patch 0076: CLK_GetPLLClockFreq */

    if((CLK->APBCLK0 & CLK_APBCLK0_USBDCKEN_Msk) == 0ul)                /* eSPL patch 0076 */
    {
        return USBD_OPEN_ERR_CLOCK;                                     /* eSPL patch 0076 */
    }
    if((CLK->CLKSEL0 & CLK_CLKSEL0_USBSEL_Msk) == CLK_CLKSEL0_USBSEL_HIRC48M)   /* eSPL patch 0076 */
    {
        return ((CLK->STATUS & CLK_STATUS_HIRC48MSTB_Msk) != 0ul) ? USBD_OPEN_OK : USBD_OPEN_ERR_CLOCK;  /* eSPL patch 0076 */
    }
    u32Pll = CLK->PLLCTL;                                               /* eSPL patch 0076 */
    if(((u32Pll & (CLK_PLLCTL_PD_Msk | CLK_PLLCTL_OE_Msk | CLK_PLLCTL_BP_Msk | CLK_PLLCTL_PLLSRC_Msk)) != 0ul) ||
       ((CLK->STATUS & (CLK_STATUS_HXTSTB_Msk | CLK_STATUS_PLLSTB_Msk)) !=
        (CLK_STATUS_HXTSTB_Msk | CLK_STATUS_PLLSTB_Msk)))               /* eSPL patch 0076 */
    {
        return USBD_OPEN_ERR_CLOCK;                                     /* eSPL patch 0076 */
    }
    u32NO = au8No[(u32Pll & CLK_PLLCTL_OUTDIV_Msk) >> CLK_PLLCTL_OUTDIV_Pos];   /* eSPL patch 0076 */
    u32NF = ((u32Pll & CLK_PLLCTL_FBDIV_Msk) >> CLK_PLLCTL_FBDIV_Pos) + 2ul;     /* eSPL patch 0076 */
    u32NR = ((u32Pll & CLK_PLLCTL_INDIV_Msk) >> CLK_PLLCTL_INDIV_Pos) + 1ul;     /* eSPL patch 0076 */
    u32Freq = (uint32_t)(((uint64_t)__HXT * (uint64_t)u32NF * 2ull) / ((uint64_t)u32NR * (uint64_t)u32NO));   /* eSPL patch 0076: PLL in Hz */
    u32Freq = (u32Freq / 2ul) / (((CLK->CLKDIV0 & CLK_CLKDIV0_USBDIV_Msk) >> CLK_CLKDIV0_USBDIV_Pos) + 1ul);  /* eSPL patch 0076 */
    if((u32Freq < (48000000ul - 120000ul)) || (u32Freq > (48000000ul + 120000ul)))   /* eSPL patch 0076: 0.25 % */
    {
        return USBD_OPEN_ERR_CLOCK;                                     /* eSPL patch 0076 */
    }
    return USBD_OPEN_OK;                                                /* eSPL patch 0076 */
}

/**
  * @brief      This function makes USBD module to be ready to use
  *
  * @param[in]  param           The structure of USBD information.
  * @param[in]  pfnClassReq     USB Class request callback function.
  * @param[in]  pfnSetInterface USB Set Interface request callback function.
  *
  * @return     None
  *
  * @details    This function will enable USB controller, USB PHY transceiver and pull-up resistor of USB_D+ pin. USB PHY will drive SE0 to bus.
  */
void USBD_Open(const S_USBD_INFO_T *param, CLASS_REQ pfnClassReq, SET_INTERFACE_REQ pfnSetInterface)
{
    uint32_t u32Mps0;                          /* eSPL patch 0049 */

    /* eSPL patch 0060 (ERR_CL_M46X_180, Contract): no information structure, device or configuration descriptor:
       nothing is opened, as for a wrong bMaxPacketSize0 (vendor: NULL dereference) */
    if ((param == NULL) || (param->gu8DevDesc == NULL) || (param->gu8ConfigDesc == NULL))   /* eSPL patch 0060 */
    {
        g_usbd_u32OpenError = USBD_OPEN_ERR_PARAM;                                           /* eSPL patch 0076 */
        return;                                                                               /* eSPL patch 0060 */
    }
    u32Mps0 = param->gu8DevDesc[7];            /* eSPL patch 0049 */

    /* eSPL patch 0049 (ERR_CL_M46X_115, Contract): bMaxPacketSize0 must be 8, 16, 32 or 64 (USB 2.0
       9.6.1); otherwise nothing is opened (no ATTR write, the device never connects). Vendor: 0 gave a
       division by zero at the first GET_DESCRIPTOR. */
    if ((u32Mps0 != 8ul) && (u32Mps0 != 16ul) && (u32Mps0 != 32ul) && (u32Mps0 != 64ul))   /* eSPL patch 0049 */
    {
        g_usbd_u32OpenError = USBD_OPEN_ERR_PARAM;                                           /* eSPL patch 0076 */
        return;                                                                               /* eSPL patch 0049 */
    }
    g_usbd_u32OpenError = usbd_clock_check();                                                 /* eSPL patch 0076 */
    if (g_usbd_u32OpenError != USBD_OPEN_OK)                                                  /* eSPL patch 0076 */
    {
        return;                                                                               /* eSPL patch 0076 */
    }
    g_usbd_sInfo = param;
    g_usbd_pfnClassRequest = pfnClassReq;
    g_usbd_pfnSetInterface = pfnSetInterface;

    /* get EP0 maximum packet size */
    g_usbd_CtrlMaxPktSize = g_usbd_sInfo->gu8DevDesc[7];
    usbd_state_reset();                        /* eSPL patch 0060 (ERR_CL_M46X_180): reopen starts unconfigured */
    g_u32EpStallLock = 0ul;                    /* eSPL patch 0065 (ERR_CL_M46X_250): vendor kept the lock */

    /* Initial USB engine */
    USBD->ATTR = 0x7D0ul;

    /* Force SE0 */
    USBD_SET_SE0();
}

/**
  * @brief    This function makes USB host to recognize the device
  *
  * @param    None
  *
  * @return   None
  *
  * @details  Clear and enable WAKEUP, FLDET, USB and BUS interrupts, then disable the software-disconnect function (no delay; eSPL patch 0065, ERR_CL_M46X_252).
  */
void USBD_Start(void)
{
    /* eSPL patch 0060 (ERR_CL_M46X_185): flags cleared with the INTSTS masks, interrupts enabled, then the device
       connects. Vendor: SE0 released first, then INTSTS written with the INTEN masks (WKEN bit 8 into a reserved
       INTSTS bit): an event between the connect and the clear (VBUS detect) was cleared unseen. */
    /* Clear USB-related interrupts before enable interrupt */
    USBD_CLR_INT_FLAG(USBD_INTSTS_BUS | USBD_INTSTS_USB | USBD_INTSTS_FLDET | USBD_INTSTS_WAKEUP);   /* eSPL patch 0060 */

    /* Enable USB-related interrupts. */
    USBD_ENABLE_INT(USBD_INT_BUS | USBD_INT_USB | USBD_INT_FLDET | USBD_INT_WAKEUP);

    /* Disable software-disconnect function */
    USBD_CLR_SE0();                            /* eSPL patch 0060: last */
}

/**
  * @brief      Get the received SETUP packet
  *
  * @param[in]  buf A buffer pointer used to store 8-byte SETUP packet.
  *
  * @return     None
  *
  * @details    Store SETUP packet to a user-specified buffer.
  *
  */
void USBD_GetSetupPacket(uint8_t *buf)
{
    USBD_MemCopy(buf, g_usbd_SetupPacket, 8ul);
}

/**
  * @brief    Process SETUP packet
  *
  * @param    None
  *
  * @return   None
  *
  * @details  Parse SETUP packet and perform the corresponding action.
  *
  */
void USBD_ProcessSetupPacket(void)
{
    /* Get SETUP packet from USB buffer */
    USBD_MemCopy(g_usbd_SetupPacket, (uint8_t *)USBD_BUF_BASE, 8ul);

    /* eSPL patch 0060 (ERR_CL_M46X_179): a SETUP ends the previous control transfer. Vendor: the ZLP flag and the
       rest of an IN transfer cut by this SETUP stayed set; the next IN ACK (status stage of SET_ADDRESS, of a class
       request) loaded an extra ZLP or old descriptor bytes into EP0. */
    g_usbd_CtrlInPointer = 0;                                           /* eSPL patch 0060 */
    g_usbd_CtrlInSize = 0ul;                                            /* eSPL patch 0060 */
    g_usbd_CtrlInZeroFlag = (uint8_t)0ul;                               /* eSPL patch 0060 */
    g_usbd_CtrlOutPointer = 0;                                          /* eSPL patch 0060 */
    g_usbd_CtrlOutSize = 0ul;                                           /* eSPL patch 0060 */
    g_usbd_CtrlOutSizeLimit = 0ul;                                      /* eSPL patch 0060 */

    /* Check the request type */
    switch(g_usbd_SetupPacket[0] & 0x60ul)
    {
        case REQ_STANDARD:
        {
            USBD_StandardRequest();
            break;
        }
        case REQ_CLASS:
        {
            if(g_usbd_pfnClassRequest != NULL)
            {
                g_usbd_pfnClassRequest();
            }
            else
            {
                /* eSPL patch 0060 (ERR_CL_M46X_181): no class handler -> Request Error (vendor: no answer, EP0
                   NAKed until the host time-out) */
                USBD_SET_EP_STALL(EP0);                                 /* eSPL patch 0060 */
                USBD_SET_EP_STALL(EP1);                                 /* eSPL patch 0060 */
            }
            break;
        }
        case REQ_VENDOR:
        {
            if(g_usbd_pfnVendorRequest != NULL)
            {
                g_usbd_pfnVendorRequest();
            }
            else
            {
                USBD_SET_EP_STALL(EP0);                                 /* eSPL patch 0060 (ERR_CL_M46X_181) */
                USBD_SET_EP_STALL(EP1);                                 /* eSPL patch 0060 */
            }
            break;
        }
        default:
        {
            /* Setup error, stall the device */
            USBD_SET_EP_STALL(EP0);
            USBD_SET_EP_STALL(EP1);
            break;
        }
    }
}

/**
  * @brief    Process GetDescriptor request
  *
  * @param    None
  *
  * @return   None
  *
  * @details  Parse GetDescriptor request and perform the corresponding action.
  *
  */
/* eSPL patch 0060 (ERR_CL_M46X_179): length of a descriptor IN transfer; wLength (u32Req) above the descriptor
   length (u32Avail) ends the transfer with a short packet, or with a ZLP when the length is a non-zero multiple of
   the EP0 packet size (USB 2.0 5.5.3). Vendor: ZLP only for CONFIG / HID report / STRING (not BOS) and also for
   length 0 (two ZLPs). */
/* eSPL patch 0070 (ERR_CL_M46X_271): the ZLP flag is set by USBD_PrepareCtrlIn (0065) for every caller; the same
   test here was a second copy of the rule */
static uint32_t usbd_in_len(uint32_t u32Req, uint32_t u32Avail)        /* eSPL patch 0060 */
{
    return (u32Req <= u32Avail) ? u32Req : u32Avail;                    /* eSPL patch 0060, 0070 */
}

void USBD_GetDescriptor(void)
{
    uint32_t u32Len;

    g_usbd_CtrlInZeroFlag = (uint8_t)0ul;
    u32Len = 0ul;
    u32Len = g_usbd_SetupPacket[7];
    u32Len <<= 8ul;
    u32Len += g_usbd_SetupPacket[6];

    switch(g_usbd_SetupPacket[3])
    {
        /* Get Device Descriptor */
        case DESC_DEVICE:
        {
            u32Len = usbd_in_len(u32Len, (uint32_t)LEN_DEVICE);     /* eSPL patch 0060 */
            USBD_PrepareCtrlIn((uint8_t *)g_usbd_sInfo->gu8DevDesc, u32Len);
            break;
        }
        /* Get Configuration Descriptor */
        case DESC_CONFIG:
        {
            uint32_t u32TotalLen;

            /* eSPL patch 0060 (ERR_CL_M46X_183): one configuration only (S_USBD_INFO_T); index above 0 -> STALL
               (vendor: configuration 0 sent for every index) */
            if(g_usbd_SetupPacket[2] != 0u)                             /* eSPL patch 0060 */
            {
                USBD_SET_EP_STALL(EP0);                                 /* eSPL patch 0060 */
                USBD_SET_EP_STALL(EP1);                                 /* eSPL patch 0060 */
                break;                                                  /* eSPL patch 0060 */
            }
            u32TotalLen = g_usbd_sInfo->gu8ConfigDesc[3];
            u32TotalLen = g_usbd_sInfo->gu8ConfigDesc[2] + (u32TotalLen << 8);

            u32Len = usbd_in_len(u32Len, u32TotalLen);                  /* eSPL patch 0060 */
            USBD_PrepareCtrlIn((uint8_t *)g_usbd_sInfo->gu8ConfigDesc, u32Len);
            break;
        }
        /* Get BOS Descriptor */
        case DESC_BOS:
        {
            if(g_usbd_sInfo->gu8BosDesc == 0)
            {
                USBD_SET_EP_STALL(EP0);
                USBD_SET_EP_STALL(EP1);
            }
            else
            {
                /* eSPL patch 0049 (ERR_CL_M46X_115): wTotalLength of the BOS descriptor (vendor: fixed
                   LEN_BOS + LEN_BOSCAP, a BOS with more capabilities was cut) */
                u32Len = usbd_in_len(u32Len, (uint32_t)g_usbd_sInfo->gu8BosDesc[2] | ((uint32_t)g_usbd_sInfo->gu8BosDesc[3] << 8));   /* eSPL patch 0049, 0060: ZLP */
                USBD_PrepareCtrlIn((uint8_t *)g_usbd_sInfo->gu8BosDesc, u32Len);
            }
            break;
        }
        /* Get HID Descriptor */
        case DESC_HID:
        {
            /* CV3.0 HID Class Descriptor Test,
               Need to indicate index of the HID Descriptor within gu8ConfigDescriptor, specifically HID Composite device. */
            uint32_t u32ConfigDescOffset;   /* u32ConfigDescOffset is configuration descriptor offset (HID descriptor start index) */

            /* eSPL patch 0013 (ERR_CL_M46X_111): wIndex from the host bounded by the table length */
            if((g_usbd_SetupPacket[4] >= g_usbd_sInfo->gu32HidCount) || (g_usbd_sInfo->gu32ConfigHidDescIdx == NULL) ||
               (g_usbd_SetupPacket[5] != 0u))   /* eSPL patch 0060 (ERR_CL_M46X_183): interface number above 255 */
            {
                USBD_SET_EP_STALL(EP0);   /* eSPL patch 0013 */
                USBD_SET_EP_STALL(EP1);   /* eSPL patch 0013 */
                break;                    /* eSPL patch 0013 */
            }
            u32ConfigDescOffset = g_usbd_sInfo->gu32ConfigHidDescIdx[g_usbd_SetupPacket[4]];
            /* eSPL patch 0070 (ERR_CL_M46X_269): the 9 bytes from the table offset inside wTotalLength (as hsusbd 0066);
               vendor: read past the configuration descriptor for a wrong offset */
            if((u32ConfigDescOffset + (uint32_t)LEN_HID) >
               ((uint32_t)g_usbd_sInfo->gu8ConfigDesc[2] | ((uint32_t)g_usbd_sInfo->gu8ConfigDesc[3] << 8)))   /* eSPL patch 0070 */
            {
                USBD_SET_EP_STALL(EP0);                                 /* eSPL patch 0070 */
                USBD_SET_EP_STALL(EP1);                                 /* eSPL patch 0070 */
                break;                                                  /* eSPL patch 0070 */
            }
            u32Len = usbd_in_len(u32Len, LEN_HID);                      /* eSPL patch 0060 */
            USBD_PrepareCtrlIn((uint8_t *)&g_usbd_sInfo->gu8ConfigDesc[u32ConfigDescOffset], u32Len);
            break;
        }
        /* Get Report Descriptor */
        case DESC_HID_RPT:
        {
            /* eSPL patch 0013 (ERR_CL_M46X_111): wIndex bounded, NULL tables STALL */
            if((g_usbd_SetupPacket[4] >= g_usbd_sInfo->gu32HidCount) || (g_usbd_sInfo->gu32HidReportSize == NULL) ||
               (g_usbd_sInfo->gu8HidReportDesc == NULL) || (g_usbd_sInfo->gu8HidReportDesc[g_usbd_SetupPacket[4]] == NULL) ||
               (g_usbd_SetupPacket[5] != 0u))   /* eSPL patch 0060 (ERR_CL_M46X_183) */
            {
                USBD_SET_EP_STALL(EP0);   /* eSPL patch 0013 */
                USBD_SET_EP_STALL(EP1);   /* eSPL patch 0013 */
                break;                    /* eSPL patch 0013 */
            }
            u32Len = usbd_in_len(u32Len, g_usbd_sInfo->gu32HidReportSize[g_usbd_SetupPacket[4]]);   /* eSPL patch 0060 */
            USBD_PrepareCtrlIn((uint8_t *)g_usbd_sInfo->gu8HidReportDesc[g_usbd_SetupPacket[4]], u32Len);
            break;
        }
        /* Get String Descriptor */
        case DESC_STRING:
        {
            /* Get String Descriptor */
            /* eSPL patch 0013 (ERR_CL_M46X_111): index bounded by gu32StringCount (0: vendor limit 4), NULL entries STALL */
            if((g_usbd_sInfo->gu8StringDesc != NULL) &&
               (g_usbd_SetupPacket[2] < ((g_usbd_sInfo->gu32StringCount != 0ul) ? g_usbd_sInfo->gu32StringCount : 4ul)) &&
               (g_usbd_sInfo->gu8StringDesc[g_usbd_SetupPacket[2]] != NULL))
            {
                u32Len = usbd_in_len(u32Len, g_usbd_sInfo->gu8StringDesc[g_usbd_SetupPacket[2]][0]);   /* eSPL patch 0060 */
                USBD_PrepareCtrlIn((uint8_t *)g_usbd_sInfo->gu8StringDesc[g_usbd_SetupPacket[2]], u32Len);
                break;
            }
            else
            {
                /* Not support. Reply STALL. */
                USBD_SET_EP_STALL(EP0);
                USBD_SET_EP_STALL(EP1);
                break;
            }
        }
        default:
            /* Not support. Reply STALL. */
            USBD_SET_EP_STALL(EP0);
            USBD_SET_EP_STALL(EP1);
            break;
    }
}

/**
  * @brief    Process standard request
  *
  * @param    None
  *
  * @return   None
  *
  * @details  Parse standard request and perform the corresponding action.
  *
  */
/* eSPL patch 0057 (ERR_CL_M46X_174): 1 when hardware endpoint i is the endpoint address u32EpAddr of a
   request (wIndex: number 3:0, direction 7). The vendor code compared the number only, so with IN1 and OUT1
   configured a halt request for OUT1 acted on IN1 (first match) or on both (clear loop). A disabled endpoint
   (STATE 00) never matches; for number 0 (the control pair EP0 IN / EP1 OUT) the direction is not compared. */
static int32_t usbd_ep_match(uint32_t i, uint32_t u32EpAddr)            /* eSPL patch 0057 */
{
    uint32_t u32Cfg = USBD->EP[i].CFG;                                  /* eSPL patch 0057 */
    uint32_t u32State = u32Cfg & USBD_CFG_STATE_Msk;                    /* eSPL patch 0057 */

    if((u32State == USBD_CFG_EPMODE_DISABLE) || ((u32Cfg & USBD_CFG_EPNUM_Msk) != (u32EpAddr & 0xFul)))   /* eSPL patch 0057 */
    {
        return 0;                                                       /* eSPL patch 0057 */
    }
    if((u32EpAddr & 0xFul) == 0ul)                                      /* eSPL patch 0057 */
    {
        return 1;                                                       /* eSPL patch 0057 */
    }
    return (u32State == (((u32EpAddr & 0x80ul) != 0ul) ? USBD_CFG_EPMODE_IN : USBD_CFG_EPMODE_OUT)) ? 1 : 0;   /* eSPL patch 0057 */
}

/* eSPL patch 0034 (ERR_CL_M46X_113): Chapter 9 checks of CLEAR_FEATURE / SET_FEATURE. Accepted:
   ENDPOINT_HALT (0) to an endpoint, DEVICE_REMOTE_WAKEUP (1) to the device, and for SET_FEATURE the
   OTG selectors 3..5 to the device (vendor ACKed every selector and recipient). */
/* eSPL patch 0060 (ERR_CL_M46X_183): 1 when the configuration (wTotalLength) holds an OTG descriptor */
static int32_t usbd_has_otg_desc(void)                                  /* eSPL patch 0060 */
{
    const uint8_t *pu8Cfg = g_usbd_sInfo->gu8ConfigDesc;                /* eSPL patch 0060 */
    uint32_t u32Total = (uint32_t)pu8Cfg[2] | ((uint32_t)pu8Cfg[3] << 8);   /* eSPL patch 0060 */
    uint32_t u32Pos = 0ul;                                              /* eSPL patch 0060 */

    while((u32Pos + 2ul) <= u32Total)                                   /* eSPL patch 0060 */
    {
        if(pu8Cfg[u32Pos] < 2u)                                         /* eSPL patch 0060: bLength 0 / 1 ends */
        {
            return 0;                                                   /* eSPL patch 0060 */
        }
        if(pu8Cfg[u32Pos + 1ul] == DESC_OTG)                            /* eSPL patch 0060 */
        {
            return 1;                                                   /* eSPL patch 0060 */
        }
        u32Pos += pu8Cfg[u32Pos];                                       /* eSPL patch 0060 */
    }
    return 0;                                                           /* eSPL patch 0060 */
}

static int32_t usbd_feature_ok(void)                                    /* eSPL patch 0034 */
{
    uint32_t u32Rcpt = (uint32_t)g_usbd_SetupPacket[0] & 0x1Ful;        /* eSPL patch 0034 */
    uint32_t u32Sel = (uint32_t)g_usbd_SetupPacket[2] | ((uint32_t)g_usbd_SetupPacket[3] << 8); /* eSPL patch 0034 */

    if((u32Sel == FEATURE_ENDPOINT_HALT) && (u32Rcpt == 2ul))           /* eSPL patch 0034 */
    {
        return 1;                                                       /* eSPL patch 0034 */
    }
    if((u32Sel == FEATURE_DEVICE_REMOTE_WAKEUP) && (u32Rcpt == 0ul))    /* eSPL patch 0034 */
    {
        /* eSPL patch 0065 (ERR_CL_M46X_249): wIndex 0 for a device feature (USB 2.0 9.4.1, 9.4.9) */
        if((g_usbd_SetupPacket[4] != 0u) || (g_usbd_SetupPacket[5] != 0u))   /* eSPL patch 0065 */
        {
            return 0;                                                   /* eSPL patch 0065 */
        }
        /* eSPL patch 0060 (ERR_CL_M46X_183): SET only when bmAttributes D5 (remote wake-up) is set; vendor: enabled
           on a device that does not support it, GET_STATUS then hid it */
        if((g_usbd_SetupPacket[1] == SET_FEATURE) && ((g_usbd_sInfo->gu8ConfigDesc[7] & 0x20ul) == 0ul))  /* eSPL patch 0060 */
        {
            return 0;                                                   /* eSPL patch 0060 */
        }
        return 1;                                                       /* eSPL patch 0034 */
    }
    /* eSPL patch 0060 (ERR_CL_M46X_183): OTG selectors 3..5 only for an OTG device (OTG descriptor in the
       configuration); vendor / patch 0034: accepted on every device, 3 wrote OTG->CTL */
    if((g_usbd_SetupPacket[1] == SET_FEATURE) && (u32Rcpt == 0ul) && (u32Sel >= 3ul) && (u32Sel <= 5ul) &&
       (usbd_has_otg_desc() != 0) &&
       (g_usbd_SetupPacket[4] == 0u) && (g_usbd_SetupPacket[5] == 0u))  /* eSPL patch 0034, 0060, 0070 (ERR_CL_M46X_268): wIndex 0 */
    {
        return 1;                                                       /* eSPL patch 0034 */
    }
    return 0;                                                           /* eSPL patch 0034 */
}

/* eSPL patch 0060 (ERR_CL_M46X_183): 1 when wIndex names an endpoint of the current state (USB 2.0 9.4.1, 9.4.5,
   9.4.9): reserved bits 6:4 and the upper byte 0; in the Address state endpoint 0 only; the endpoint exists
   (number and direction, usbd_ep_match). Vendor: wIndex 0x0131 acted on OUT1, an endpoint that does not exist
   gave status 0 / a silent ACK. */
static int32_t usbd_ep_ok(void)                                         /* eSPL patch 0060 */
{
    uint32_t i;                                                         /* eSPL patch 0060 */
    uint32_t u32Ep = g_usbd_SetupPacket[4];                             /* eSPL patch 0060 */

    if(((u32Ep & 0x70ul) != 0ul) || (g_usbd_SetupPacket[5] != 0u))     /* eSPL patch 0060 */
    {
        return 0;                                                       /* eSPL patch 0060 */
    }
    if(((u32Ep & 0xFul) != 0ul) && (g_usbd_UsbConfig == 0ul))          /* eSPL patch 0060 */
    {
        return 0;                                                       /* eSPL patch 0060 */
    }
    for(i = 0ul; i < USBD_MAX_EP; i++)                                  /* eSPL patch 0060 */
    {
        if(usbd_ep_match(i, u32Ep) != 0)                                /* eSPL patch 0060 */
        {
            return 1;                                                   /* eSPL patch 0060 */
        }
    }
    return 0;                                                           /* eSPL patch 0060 */
}

/* eSPL patch 0060 (ERR_CL_M46X_183): 1 when wIndex names an interface of the current configuration (USB 2.0
   9.4.4, 9.4.5: Request Error in the Address state and for an interface that does not exist) */
static int32_t usbd_if_ok(void)                                         /* eSPL patch 0060 */
{
    return ((g_usbd_UsbConfig != 0ul) && (g_usbd_SetupPacket[5] == 0u) &&
            (g_usbd_SetupPacket[4] < g_usbd_sInfo->gu8ConfigDesc[4])) ? 1 : 0;   /* eSPL patch 0060 */
}

/* eSPL patch 0065 (ERR_CL_M46X_249): bmRequestType, wValue, wIndex and wLength of the standard requests as USB 2.0
   table 9-3 defines them; anything else is a Request Error (9.2.7: STALL). Recipient-dependent checks (endpoint,
   interface, feature selector) stay in usbd_ep_ok / usbd_if_ok / usbd_feature_ok. Vendor: not checked; SET_ADDRESS
   with recipient interface was ACKed and stored but never applied (USBD_CtrlIn checks bmRequestType 0), a request
   without data stage but with wLength > 0 armed the status IN while the host sent OUT data (NAK until its time-out),
   GET_STATUS / GET_CONFIGURATION / GET_INTERFACE loaded their bytes for any wLength. GET_DESCRIPTOR: device recipient,
   interface recipient for the HID class descriptors; any wLength (the transfer is cut to it). */
static int32_t usbd_std_ok(void)                                        /* eSPL patch 0065 */
{
    uint32_t u32Type = g_usbd_SetupPacket[0];                           /* eSPL patch 0065 */
    uint32_t u32Value = (uint32_t)g_usbd_SetupPacket[2] | ((uint32_t)g_usbd_SetupPacket[3] << 8);   /* eSPL patch 0065 */
    uint32_t u32Index = (uint32_t)g_usbd_SetupPacket[4] | ((uint32_t)g_usbd_SetupPacket[5] << 8);   /* eSPL patch 0065 */
    uint32_t u32Len = (uint32_t)g_usbd_SetupPacket[6] | ((uint32_t)g_usbd_SetupPacket[7] << 8);     /* eSPL patch 0065 */

    switch(g_usbd_SetupPacket[1])                                       /* eSPL patch 0065 */
    {
        case GET_STATUS:                                                /* eSPL patch 0065 */
            /* eSPL patch 0070 (ERR_CL_M46X_268): wIndex 0 for the device recipient (table 9-3) */
            return ((u32Value == 0ul) && (u32Len == 2ul) &&
                    ((u32Type != 0x80ul) || (u32Index == 0ul))) ? 1 : 0;   /* eSPL patch 0065, 0070 */
        case CLEAR_FEATURE:                                             /* eSPL patch 0065 */
        case SET_FEATURE:                                               /* eSPL patch 0065 */
            return (u32Len == 0ul) ? 1 : 0;                             /* eSPL patch 0065 */
        case SET_ADDRESS:                                               /* eSPL patch 0065 */
            return ((u32Type == 0x00ul) && (u32Index == 0ul) && (u32Len == 0ul)) ? 1 : 0;   /* eSPL patch 0065 */
        case GET_DESCRIPTOR:                                            /* eSPL patch 0065 */
            if((g_usbd_SetupPacket[3] == DESC_HID) || (g_usbd_SetupPacket[3] == DESC_HID_RPT))   /* eSPL patch 0065 */
            {
                return (u32Type == 0x81ul) ? 1 : 0;                     /* eSPL patch 0065 */
            }
            return (u32Type == 0x80ul) ? 1 : 0;                         /* eSPL patch 0065 */
        case GET_CONFIGURATION:                                         /* eSPL patch 0065 */
            return ((u32Type == 0x80ul) && (u32Value == 0ul) && (u32Index == 0ul) && (u32Len == 1ul)) ? 1 : 0;   /* eSPL patch 0065 */
        case SET_CONFIGURATION:                                         /* eSPL patch 0065 */
            return ((u32Type == 0x00ul) && (u32Index == 0ul) && (u32Len == 0ul)) ? 1 : 0;   /* eSPL patch 0065 */
        case GET_INTERFACE:                                             /* eSPL patch 0065 */
            return ((u32Type == 0x81ul) && (u32Value == 0ul) && (u32Len == 1ul) &&
                    (u32Index < USBD_ALT_IF_MAX)) ? 1 : 0;              /* eSPL patch 0065 */
        case SET_INTERFACE:                                             /* eSPL patch 0065 */
            return ((u32Type == 0x01ul) && (u32Value <= 0xFFul) && (u32Len == 0ul) &&
                    (u32Index < USBD_ALT_IF_MAX)) ? 1 : 0;              /* eSPL patch 0065 */
        default:                                                        /* eSPL patch 0065 */
            return 1;                                                   /* eSPL patch 0065: STALL in the switch below */
    }
}

/* eSPL patch 0065 (ERR_CL_M46X_249): position of the interface descriptor (interface u32If, alternate setting u32Alt)
   in the configuration descriptor, 0 when there is none (position 0 is the configuration descriptor itself) */
static uint32_t usbd_find_alt(uint32_t u32If, uint32_t u32Alt)          /* eSPL patch 0065 */
{
    const uint8_t *pu8Cfg = g_usbd_sInfo->gu8ConfigDesc;                /* eSPL patch 0065 */
    uint32_t u32Total = (uint32_t)pu8Cfg[2] | ((uint32_t)pu8Cfg[3] << 8);   /* eSPL patch 0065 */
    uint32_t u32Pos = 0ul;                                              /* eSPL patch 0065 */

    while((u32Pos + 4ul) <= u32Total)                                   /* eSPL patch 0065 */
    {
        if(pu8Cfg[u32Pos] < 2u)                                         /* eSPL patch 0065: bLength 0 / 1 ends */
        {
            return 0ul;                                                 /* eSPL patch 0065 */
        }
        if((pu8Cfg[u32Pos + 1ul] == DESC_INTERFACE) && (pu8Cfg[u32Pos + 2ul] == u32If) &&
           (pu8Cfg[u32Pos + 3ul] == u32Alt))                            /* eSPL patch 0065 */
        {
            return u32Pos;                                              /* eSPL patch 0065 */
        }
        u32Pos += pu8Cfg[u32Pos];                                       /* eSPL patch 0065 */
    }
    return 0ul;                                                         /* eSPL patch 0065 */
}

/* eSPL patch 0067 (ERR_CL_M46X_251): data toggle of slot i back to DATA0 for the next transaction. Single buffer:
   DSQSYNC 0. Double buffer (DBEN): the hardware does not toggle DSQSYNC, it switches DBTGACTIVE between the two slots
   of the pair after each transaction (TRM 6.33.5, figure 6.33-7); the active slot (next transaction) gets DSQSYNC 0,
   the other one DSQSYNC 1, so the pair goes on DATA0 / DATA1 / ... and armed packets keep their order. Vendor and
   0065: DSQSYNC 0 on both slots (CLEAR_FEATURE) or left as it was (bus reset): every other packet went with the
   wrong PID and the receiver dropped it (board 2026-12-09, M467_UsbdTest: after CLEAR_FEATURE(HALT) IN 0x83 sent
   one packet, OUT 0x04 got only every second one) */
static void usbd_seq_reset(uint32_t i)                                  /* eSPL patch 0067 */
{
    uint32_t u32Cfg = USBD->EP[i].CFG & ~USBD_CFG_DSQSYNC_Msk;          /* eSPL patch 0067 */

    if(((u32Cfg & USBD_CFG_DBEN_Msk) != 0ul) && ((u32Cfg & USBD_CFG_DBTGACTIVE_Msk) == 0ul))   /* eSPL patch 0067 */
    {
        u32Cfg |= USBD_CFG_DSQSYNC_Msk;                                 /* eSPL patch 0067 */
    }
    USBD->EP[i].CFG = u32Cfg;                                           /* eSPL patch 0067 */
}

/* eSPL patch 0065 (ERR_CL_M46X_250): halt feature cleared and data toggle back to DATA0 (USB 2.0 9.1.1.5, 9.4.5) for
   slot i unless it is locked in u32Lock (USBD_LockEpStall: MSC reset recovery); double buffer: usbd_seq_reset
   (eSPL patch 0067) */
static void usbd_ep_reset(uint32_t i, uint32_t u32Lock)                 /* eSPL patch 0065 */
{
    if((u32Lock & (1ul << i)) != 0ul)                                   /* eSPL patch 0065 */
    {
        return;                                                         /* eSPL patch 0065 */
    }
    USBD->EP[i].CFGP &= ~USBD_CFGP_SSTALL_Msk;                          /* eSPL patch 0065 */
    usbd_seq_reset(i);                                                  /* eSPL patch 0067 */
}

/* eSPL patch 0065 (ERR_CL_M46X_250): SET_INTERFACE resets the endpoints of the selected alternate setting (the
   endpoint descriptors after its interface descriptor, up to the next interface descriptor) */
static void usbd_alt_ep_reset(uint32_t u32Pos)                          /* eSPL patch 0065 */
{
    const uint8_t *pu8Cfg = g_usbd_sInfo->gu8ConfigDesc;                /* eSPL patch 0065 */
    uint32_t u32Total = (uint32_t)pu8Cfg[2] | ((uint32_t)pu8Cfg[3] << 8);   /* eSPL patch 0065 */
    uint32_t i;                                                         /* eSPL patch 0065 */

    u32Pos += pu8Cfg[u32Pos];                                           /* eSPL patch 0065 */
    while(((u32Pos + 3ul) <= u32Total) && (pu8Cfg[u32Pos] >= 2u) &&
          (pu8Cfg[u32Pos + 1ul] != DESC_INTERFACE))                     /* eSPL patch 0065 */
    {
        if(pu8Cfg[u32Pos + 1ul] == DESC_ENDPOINT)                       /* eSPL patch 0065 */
        {
            for(i = 0ul; i < USBD_MAX_EP; i++)                          /* eSPL patch 0065 */
            {
                if(usbd_ep_match(i, pu8Cfg[u32Pos + 2ul]) != 0)          /* eSPL patch 0065 */
                {
                    usbd_ep_reset(i, g_u32EpStallLock);                 /* eSPL patch 0065 */
                }
            }
        }
        u32Pos += pu8Cfg[u32Pos];                                       /* eSPL patch 0065 */
    }
}

void USBD_StandardRequest(void)
{
    uintptr_t addr;                                                     /* eSPL patch 0065 (ERR_CL_M46X_253) */

    /* clear global variables for new request */
    g_usbd_CtrlInPointer = 0;
    g_usbd_CtrlInSize = 0ul;

    if(usbd_std_ok() == 0)                                              /* eSPL patch 0065 (ERR_CL_M46X_249) */
    {
        USBD_SET_EP_STALL(EP0);                                         /* eSPL patch 0065 */
        USBD_SET_EP_STALL(EP1);                                         /* eSPL patch 0065 */
        return;                                                         /* eSPL patch 0065 */
    }

    if((g_usbd_SetupPacket[0] & 0x80ul) == 0x80ul)    /* request data transfer direction */
    {
        /* Device to host */
        switch(g_usbd_SetupPacket[1])
        {
            case GET_CONFIGURATION:
            {
                /* Return current configuration setting */
                /* Data stage */
                addr = USBD_BUF_BASE + USBD_GET_EP_BUF_ADDR(EP0);
                M8(addr) = (uint8_t)g_usbd_UsbConfig;
                USBD_SET_DATA1(EP0);
                USBD_SET_PAYLOAD_LEN(EP0, 1ul);
                /* Status stage */
                USBD_PrepareCtrlOut(0, 0ul);
                break;
            }
            case GET_DESCRIPTOR:
            {
                USBD_GetDescriptor();
                /* eSPL patch 0065 (ERR_CL_M46X_252): no status stage for a refused descriptor (vendor: EP1 armed after
                   the STALL). EP0 starts every SETUP unstalled (CFG.CSTALL of the control endpoints). */
                if(((USBD->EP[EP0].CFGP & USBD_CFGP_SSTALL_Msk) == 0ul) &&
                   ((g_usbd_SetupPacket[6] != 0u) || (g_usbd_SetupPacket[7] != 0u)))   /* eSPL patch 0065, 0070 (ERR_CL_M46X_271) */
                {
                    USBD_PrepareCtrlOut(0, 0ul); /* For status stage; eSPL patch 0065: inside the check; 0070: wLength 0 has
                                                    no data stage, its status stage is the IN ZLP on EP0 */
                }
                break;
            }
            case GET_INTERFACE:
            {
                if(usbd_if_ok() == 0)                                   /* eSPL patch 0060 (ERR_CL_M46X_183) */
                {
                    USBD_SET_EP_STALL(EP0);                             /* eSPL patch 0060 */
                    USBD_SET_EP_STALL(EP1);                             /* eSPL patch 0060 */
                    break;                                              /* eSPL patch 0060 */
                }
                /* Return current interface setting */
                /* Data stage */
                addr = USBD_BUF_BASE + USBD_GET_EP_BUF_ADDR(EP0);
                M8(addr) = g_usbd_UsbAltIf[g_usbd_SetupPacket[4]];     /* eSPL patch 0065 (ERR_CL_M46X_249) */
                USBD_SET_DATA1(EP0);
                USBD_SET_PAYLOAD_LEN(EP0, 1ul);
                /* Status stage */
                USBD_PrepareCtrlOut(0, 0ul);
                break;
            }
            case GET_STATUS:
            {
                /* eSPL patch 0034 (ERR_CL_M46X_113): unknown recipient -> STALL (vendor: stale byte sent) */
                if((g_usbd_SetupPacket[0] < 0x80ul) || (g_usbd_SetupPacket[0] > 0x82ul))   /* eSPL patch 0034 */
                {
                    USBD_SET_EP_STALL(EP0);                             /* eSPL patch 0034 */
                    USBD_SET_EP_STALL(EP1);                             /* eSPL patch 0034 */
                    break;                                              /* eSPL patch 0034 */
                }
                /* eSPL patch 0060 (ERR_CL_M46X_183): interface / endpoint of the current state only */
                if(((g_usbd_SetupPacket[0] == 0x81ul) && (usbd_if_ok() == 0)) ||
                   ((g_usbd_SetupPacket[0] == 0x82ul) && (usbd_ep_ok() == 0)))   /* eSPL patch 0060 */
                {
                    USBD_SET_EP_STALL(EP0);                             /* eSPL patch 0060 */
                    USBD_SET_EP_STALL(EP1);                             /* eSPL patch 0060 */
                    break;                                              /* eSPL patch 0060 */
                }
                /* Device */
                if(g_usbd_SetupPacket[0] == 0x80ul)
                {
                    uint8_t u8Tmp = 0;

                    u8Tmp = (uint8_t)0ul;
                    if((g_usbd_sInfo->gu8ConfigDesc[7] & 0x40ul) == 0x40ul)
                    {
                        u8Tmp |= (uint8_t)1ul; /* Self-Powered/Bus-Powered.*/
                    }
                    if((g_usbd_sInfo->gu8ConfigDesc[7] & 0x20ul) == 0x20ul)
                    {
                        u8Tmp |= (uint8_t)(g_usbd_RemoteWakeupEn << 1ul); /* Remote wake up */
                    }

                    addr = USBD_BUF_BASE + USBD_GET_EP_BUF_ADDR(EP0);
                    M8(addr) = u8Tmp;
                }
                /* Interface */
                else if(g_usbd_SetupPacket[0] == 0x81ul)
                {
                    addr = USBD_BUF_BASE + USBD_GET_EP_BUF_ADDR(EP0);
                    M8(addr) = (uint8_t)0ul;
                }
                /* Endpoint */
                else if(g_usbd_SetupPacket[0] == 0x82ul)
                {
                    uint32_t i, u32Halt = 0ul;                          /* eSPL patch 0057 (ERR_CL_M46X_174) */

                    for(i = 0ul; i < USBD_MAX_EP; i++)                  /* eSPL patch 0057: number and direction */
                    {
                        if(usbd_ep_match(i, g_usbd_SetupPacket[4]) != 0) /* eSPL patch 0057 */
                        {
                            u32Halt |= USBD->EP[i].CFGP & USBD_CFGP_SSTALL_Msk;   /* eSPL patch 0057 */
                        }
                    }
                    addr = USBD_BUF_BASE + USBD_GET_EP_BUF_ADDR(EP0);
                    M8(addr) = (uint8_t)((u32Halt != 0ul) ? 1ul : 0ul); /* eSPL patch 0057 */
                }

                addr = USBD_BUF_BASE + USBD_GET_EP_BUF_ADDR(EP0) + 1ul;
                M8(addr) = (uint8_t)0ul;
                /* Data stage */
                USBD_SET_DATA1(EP0);
                USBD_SET_PAYLOAD_LEN(EP0, 2ul);
                /* Status stage */
                USBD_PrepareCtrlOut(0, 0ul);
                break;
            }
            default:
            {
                /* Setup error, stall the device */
                USBD_SET_EP_STALL(EP0);
                USBD_SET_EP_STALL(EP1);
                break;
            }
        }
    }
    else
    {
        /* Host to device */
        switch(g_usbd_SetupPacket[1])
        {
            case CLEAR_FEATURE:
            {
                if((usbd_feature_ok() == 0) ||
                   ((g_usbd_SetupPacket[2] == FEATURE_ENDPOINT_HALT) && (usbd_ep_ok() == 0)))   /* eSPL patch 0034, 0060 */
                {
                    USBD_SET_EP_STALL(EP0);                             /* eSPL patch 0034 */
                    USBD_SET_EP_STALL(EP1);                             /* eSPL patch 0034 */
                    break;                                              /* eSPL patch 0034 */
                }
                if(g_usbd_SetupPacket[2] == FEATURE_ENDPOINT_HALT)
                {
                    uint32_t i;

                    /* EP number stall is not allow to be clear in MSC class "Error Recovery Test".
                       a flag: g_u32EpStallLock is added to support it */
                    for(i = 0ul; i < USBD_MAX_EP; i++)
                    {
                        /* eSPL patch 0057 (ERR_CL_M46X_174): number and direction (vendor: number only) */
                        if((usbd_ep_match(i, g_usbd_SetupPacket[4]) != 0) && ((g_u32EpStallLock & (1ul << i)) == 0ul))
                        {
                            USBD->EP[i].CFGP &= ~USBD_CFGP_SSTALL_Msk;
                            usbd_seq_reset(i);                          /* eSPL patch 0067: double buffer pair */
                        }
                    }
                }
                else if(g_usbd_SetupPacket[2] == FEATURE_DEVICE_REMOTE_WAKEUP)
                {
                    g_usbd_RemoteWakeupEn = (uint8_t)0;
                }

                /* Status stage */
                USBD_SET_DATA1(EP0);
                USBD_SET_PAYLOAD_LEN(EP0, 0ul);
                break;
            }
            case SET_ADDRESS:
            {
                /* eSPL patch 0034 (ERR_CL_M46X_113): address 0..127 only */
                if((g_usbd_SetupPacket[2] > 127u) || (g_usbd_SetupPacket[3] != 0u))  /* eSPL patch 0034 */
                {
                    USBD_SET_EP_STALL(EP0);                             /* eSPL patch 0034 */
                    USBD_SET_EP_STALL(EP1);                             /* eSPL patch 0034 */
                    break;                                              /* eSPL patch 0034 */
                }
                g_usbd_UsbAddr = g_usbd_SetupPacket[2];
                /* Status Stage */
                USBD_SET_DATA1(EP0);
                USBD_SET_PAYLOAD_LEN(EP0, 0ul);
                break;
            }
            case SET_CONFIGURATION:
            {
                /* eSPL patch 0034 (ERR_CL_M46X_113): 0 or bConfigurationValue of the configuration
                   descriptor only; anything else STALLs and the callback is not called */
                if((g_usbd_SetupPacket[3] != 0u) || ((g_usbd_SetupPacket[2] != 0u) &&
                   (g_usbd_SetupPacket[2] != g_usbd_sInfo->gu8ConfigDesc[5])))    /* eSPL patch 0034 */
                {
                    USBD_SET_EP_STALL(EP0);                             /* eSPL patch 0034 */
                    USBD_SET_EP_STALL(EP1);                             /* eSPL patch 0034 */
                    break;                                              /* eSPL patch 0034 */
                }
                g_usbd_UsbConfig = g_usbd_SetupPacket[2];
                usbd_alt_reset();               /* eSPL patch 0060 (ERR_CL_M46X_180), 0065: alternate setting 0 (USB 2.0 9.4.7) */
                /* eSPL patch 0065 (ERR_CL_M46X_250): every data endpoint leaves the halt state and starts at DATA0, the
                   stall lock ends (USB 2.0 9.1.1.5, 9.4.5; vendor: halt, toggle and lock kept). The callback below
                   configures the endpoints after this. */
                g_u32EpStallLock = 0ul;                                 /* eSPL patch 0065 */
                {
                    uint32_t i;                                         /* eSPL patch 0065 */

                    for(i = 0ul; i < USBD_MAX_EP; i++)                  /* eSPL patch 0065 */
                    {
                        if(((USBD->EP[i].CFG & USBD_CFG_STATE_Msk) != USBD_CFG_EPMODE_DISABLE) &&
                           ((USBD->EP[i].CFG & USBD_CFG_EPNUM_Msk) != 0ul))   /* eSPL patch 0065: not the control pair */
                        {
                            usbd_ep_reset(i, 0ul);                      /* eSPL patch 0065 */
                        }
                    }
                }

                if(g_usbd_pfnSetConfigCallback)
                {
                    g_usbd_pfnSetConfigCallback();
                }

                /* Status stage */
                USBD_SET_DATA1(EP0);
                USBD_SET_PAYLOAD_LEN(EP0, 0ul);
                break;
            }
            case SET_FEATURE:
            {
                if((usbd_feature_ok() == 0) ||
                   ((g_usbd_SetupPacket[2] == FEATURE_ENDPOINT_HALT) && (usbd_ep_ok() == 0)))   /* eSPL patch 0034, 0060 */
                {
                    USBD_SET_EP_STALL(EP0);                             /* eSPL patch 0034 */
                    USBD_SET_EP_STALL(EP1);                             /* eSPL patch 0034 */
                    break;                                              /* eSPL patch 0034 */
                }
                if((g_usbd_SetupPacket[0] & 0xFul) == 0ul)     /* 0: device */
                {
                    if((g_usbd_SetupPacket[2] == 3ul) && (g_usbd_SetupPacket[3] == 0ul))   /* 3: HNP enable */
                    {
                        OTG->CTL |= (OTG_CTL_HNPREQEN_Msk | OTG_CTL_BUSREQ_Msk);
                    }
                }
                if(g_usbd_SetupPacket[2] == FEATURE_ENDPOINT_HALT)
                {
                    uint32_t i;                                         /* eSPL patch 0057 (ERR_CL_M46X_174) */

                    for(i = 0ul; i < USBD_MAX_EP; i++)                  /* eSPL patch 0057: vendor USBD_SetStall(number) */
                    {
                        if(usbd_ep_match(i, g_usbd_SetupPacket[4]) != 0) /* eSPL patch 0057 */
                        {
                            USBD->EP[i].CFGP |= USBD_CFGP_SSTALL_Msk;   /* eSPL patch 0057 */
                        }
                    }
                }
                else if(g_usbd_SetupPacket[2] == FEATURE_DEVICE_REMOTE_WAKEUP)
                {
                    g_usbd_RemoteWakeupEn = (uint8_t)1ul;
                }

                /* Status stage */
                USBD_SET_DATA1(EP0);
                USBD_SET_PAYLOAD_LEN(EP0, 0ul);
                break;
            }
            case SET_INTERFACE:
            {
                /* eSPL patch 0034 (ERR_CL_M46X_113): only in the configured state and for an
                   interface of the configuration (wIndex < bNumInterfaces) */
                if((g_usbd_UsbConfig == 0u) || (g_usbd_SetupPacket[4] >= g_usbd_sInfo->gu8ConfigDesc[4]) ||
                   (g_usbd_SetupPacket[5] != 0u))                       /* eSPL patch 0034 */
                {
                    USBD_SET_EP_STALL(EP0);                             /* eSPL patch 0034 */
                    USBD_SET_EP_STALL(EP1);                             /* eSPL patch 0034 */
                    break;                                              /* eSPL patch 0034 */
                }
                /* eSPL patch 0065 (ERR_CL_M46X_249): only an alternate setting of that interface that exists (vendor:
                   any value stored) */
                {
                    uint32_t u32Pos = usbd_find_alt(g_usbd_SetupPacket[4], g_usbd_SetupPacket[2]);   /* eSPL patch 0065 */

                    if(u32Pos == 0ul)                                   /* eSPL patch 0065 */
                    {
                        USBD_SET_EP_STALL(EP0);                         /* eSPL patch 0065 */
                        USBD_SET_EP_STALL(EP1);                         /* eSPL patch 0065 */
                        break;                                          /* eSPL patch 0065 */
                    }
                    g_usbd_UsbAltIf[g_usbd_SetupPacket[4]] = g_usbd_SetupPacket[2];   /* eSPL patch 0065 */
                    usbd_alt_ep_reset(u32Pos);                          /* eSPL patch 0065 (ERR_CL_M46X_250) */
                }
                if(g_usbd_pfnSetInterface != NULL)
                {
                    g_usbd_pfnSetInterface(g_usbd_SetupPacket[2]);      /* eSPL patch 0065: interface in SetupPacket[4] */
                }

                /* Status stage */
                USBD_SET_DATA1(EP0);
                USBD_SET_PAYLOAD_LEN(EP0, 0ul);
                break;
            }
            default:
            {
                /* Setup error, stall the device */
                USBD_SET_EP_STALL(EP0);
                USBD_SET_EP_STALL(EP1);
                break;
            }
        }
    }
}

/**
  * @brief      Prepare the first Control IN pipe
  *
  * @param[in]  pu8Buf  The pointer of data sent to USB host.
  * @param[in]  u32Size The IN transfer size.
  *
  * @return     None
  *
  * @details    Prepare data for Control IN transfer.
  *
  */
void USBD_PrepareCtrlIn(uint8_t pu8Buf[], uint32_t u32Size)
{
    uintptr_t addr;                                                     /* eSPL patch 0065 (ERR_CL_M46X_253) */
    uint32_t u32Req = (uint32_t)g_usbd_SetupPacket[6] | ((uint32_t)g_usbd_SetupPacket[7] << 8);   /* eSPL patch 0065 */

    /* eSPL patch 0065 (ERR_CL_M46X_252, Contract): the transfer is cut to wLength of the request, and a transfer that
       ends short of wLength on a whole EP0 packet ends with a ZLP (USB 2.0 5.5.3) for every caller, class and vendor
       handlers too (vendor: ZLP flag static, set only for descriptors; more than wLength sent whole). */
    if(u32Size > u32Req)                                                /* eSPL patch 0065 */
    {
        u32Size = u32Req;                                               /* eSPL patch 0065 */
    }
    if((u32Size < u32Req) && (u32Size != 0ul) && ((u32Size % g_usbd_CtrlMaxPktSize) == 0ul))   /* eSPL patch 0065 */
    {
        g_usbd_CtrlInZeroFlag = (uint8_t)1ul;                           /* eSPL patch 0065 */
    }

    if(u32Size > g_usbd_CtrlMaxPktSize)
    {
        /* Data size > MXPLD */
        g_usbd_CtrlInPointer = pu8Buf + g_usbd_CtrlMaxPktSize;
        g_usbd_CtrlInSize = u32Size - g_usbd_CtrlMaxPktSize;
        USBD_SET_DATA1(EP0);
        addr = USBD_BUF_BASE + USBD_GET_EP_BUF_ADDR(EP0);
        USBD_MemCopy((uint8_t *)addr, pu8Buf, g_usbd_CtrlMaxPktSize);
        USBD_SET_PAYLOAD_LEN(EP0, g_usbd_CtrlMaxPktSize);
    }
    else
    {
        /* Data size <= MXPLD */
        g_usbd_CtrlInPointer = 0;
        g_usbd_CtrlInSize = 0ul;
        USBD_SET_DATA1(EP0);
        addr = USBD_BUF_BASE + USBD_GET_EP_BUF_ADDR(EP0);
        USBD_MemCopy((uint8_t *)addr, pu8Buf, u32Size);
        USBD_SET_PAYLOAD_LEN(EP0, u32Size);
    }
}

/**
  * @brief    Repeat Control IN pipe
  *
  * @param    None
  *
  * @return   None
  *
  * @details  This function processes the remained data of Control IN transfer.
  *
  */
void USBD_CtrlIn(void)
{
    uintptr_t addr;                                                     /* eSPL patch 0065 (ERR_CL_M46X_253) */

    if(g_usbd_CtrlInSize)
    {
        /* Process remained data */
        if(g_usbd_CtrlInSize > g_usbd_CtrlMaxPktSize)
        {
            /* Data size > MXPLD */
            addr = USBD_BUF_BASE + USBD_GET_EP_BUF_ADDR(EP0);
            USBD_MemCopy((uint8_t *)addr, (uint8_t *)g_usbd_CtrlInPointer, g_usbd_CtrlMaxPktSize);
            USBD_SET_PAYLOAD_LEN(EP0, g_usbd_CtrlMaxPktSize);
            g_usbd_CtrlInPointer += g_usbd_CtrlMaxPktSize;
            g_usbd_CtrlInSize -= g_usbd_CtrlMaxPktSize;
        }
        else
        {
            /* Data size <= MXPLD */
            addr = USBD_BUF_BASE + USBD_GET_EP_BUF_ADDR(EP0);
            USBD_MemCopy((uint8_t *)addr, (uint8_t *)g_usbd_CtrlInPointer, g_usbd_CtrlInSize);
            USBD_SET_PAYLOAD_LEN(EP0, g_usbd_CtrlInSize);
            g_usbd_CtrlInPointer = 0;
            g_usbd_CtrlInSize = 0ul;
        }
    }
    else
    {
        /* In ACK for Set address */
        if((g_usbd_SetupPacket[0] == REQ_STANDARD) && (g_usbd_SetupPacket[1] == SET_ADDRESS))
        {
            addr = USBD_GET_ADDR();
            /* eSPL patch 0060 (ERR_CL_M46X_183): a new address also in the Address state, address 0 back to the
               Default state (USB 2.0 9.4.6); vendor: applied only while the address was 0 (ACK, FADDR unchanged) */
            if(addr != g_usbd_UsbAddr)                                  /* eSPL patch 0060 */
            {
                USBD_SET_ADDR(g_usbd_UsbAddr);
            }
        }

        /* For the case of data size is integral times maximum packet size */
        if(g_usbd_CtrlInZeroFlag)
        {
            USBD_SET_PAYLOAD_LEN(EP0, 0ul);
            g_usbd_CtrlInZeroFlag = (uint8_t)0ul;
        }
    }
}

/**
  * @brief      Prepare the first Control OUT pipe
  *
  * @param[in]  pu8Buf  The pointer of data received from USB host.
  * @param[in]  u32Size The OUT transfer size.
  *
  * @return     None
  *
  * @details    This function is used to prepare the first Control OUT transfer.
  *
  */
void USBD_PrepareCtrlOut(uint8_t *pu8Buf, uint32_t u32Size)
{
    g_usbd_CtrlOutPointer = pu8Buf;
    g_usbd_CtrlOutSize = 0ul;
    g_usbd_CtrlOutSizeLimit = u32Size;
    USBD_SET_PAYLOAD_LEN(EP1, g_usbd_CtrlMaxPktSize);
}

/**
  * @brief    Repeat Control OUT pipe
  *
  * @param    None
  *
  * @return   None
  *
  * @details  This function processes the successive Control OUT transfer.
  *
  */
void USBD_CtrlOut(void)
{
    uint32_t u32Size;
    uintptr_t addr;                                                     /* eSPL patch 0065 (ERR_CL_M46X_253) */

    if(g_usbd_CtrlOutSize < g_usbd_CtrlOutSizeLimit)
    {
        u32Size = USBD_GET_PAYLOAD_LEN(EP1);
        addr = USBD_BUF_BASE + USBD_GET_EP_BUF_ADDR(EP1);
        /* eSPL patch 0013 (ERR_CL_M46X_112): never copy more than the remaining wLength; a host
           that sends more data than announced gets a STALL and the extra bytes are dropped. */
        if(u32Size > (g_usbd_CtrlOutSizeLimit - g_usbd_CtrlOutSize))
        {
            /* eSPL patch 0060 (ERR_CL_M46X_184, Contract): nothing of the packet is copied (patch 0013 stored the
               bytes up to wLength first: the target held part of a refused request) and the transfer ends */
            g_usbd_CtrlOutSizeLimit = g_usbd_CtrlOutSize;   /* eSPL patch 0060 */
            USBD_SET_EP_STALL(EP0);             /* eSPL patch 0013 */
            USBD_SET_EP_STALL(EP1);             /* eSPL patch 0013 */
            return;                             /* eSPL patch 0013 */
        }
        USBD_MemCopy((uint8_t *)g_usbd_CtrlOutPointer, (uint8_t *)addr, u32Size);
        g_usbd_CtrlOutPointer += u32Size;
        g_usbd_CtrlOutSize += u32Size;

        /* eSPL patch 0060 (ERR_CL_M46X_184): a short packet ends the data stage (USB 2.0 5.5.3); EP1 is not armed
           again (vendor: armed until wLength, the next packet of the host was the status stage) */
        if((g_usbd_CtrlOutSize < g_usbd_CtrlOutSizeLimit) && (u32Size == g_usbd_CtrlMaxPktSize))   /* eSPL patch 0060 */
        {
            USBD_SET_PAYLOAD_LEN(EP1, g_usbd_CtrlMaxPktSize);
        }
    }
}

/**
  * @brief    Reset software flags
  *
  * @param    None
  *
  * @return   None
  *
  * @details  This function resets all variables for protocol and resets USB device address to 0.
  *
  */
void USBD_SwReset(void)
{
    uint32_t i;                                /* eSPL patch 0067: u32CFG no longer used */

    /* Reset all variables for protocol */
    g_usbd_CtrlInPointer = 0;
    g_usbd_CtrlInSize = 0ul;
    g_usbd_CtrlOutPointer = 0;
    g_usbd_CtrlOutSize = 0ul;
    g_usbd_CtrlOutSizeLimit = 0ul;
    g_u32EpStallLock = 0ul;
    memset(g_usbd_SetupPacket, 0, 8ul);
    usbd_state_reset();                        /* eSPL patch 0060 (ERR_CL_M46X_180): Default state after bus reset */

    for(i = 0ul; i < USBD_MAX_EP; i++)
    {
        /* eSPL patch 0065 (ERR_CL_M46X_250): halt and armed transaction end with the bus reset (CLRRDY, SSTALL 0);
           vendor: a halted endpoint still STALLed and an armed packet went out after the new enumeration */
        USBD->EP[i].CFGP = USBD_CFGP_CLRRDY_Msk;                       /* eSPL patch 0065 */
        usbd_seq_reset(i);                     /* eSPL patch 0067 (ERR_CL_M46X_251): DATA0, double buffer pair too */
    }

    /* Reset USB device address */
    USBD_SET_ADDR(0ul);
}

/**
 * @brief       USBD Set Vendor Request
 *
 * @param[in]   pfnVendorReq    Vendor Request Callback Function
 *
 * @return      None
 *
 * @details     This function is used to set USBD vendor request callback function
 */
void USBD_SetVendorRequest(VENDOR_REQ pfnVendorReq)
{
    g_usbd_pfnVendorRequest = pfnVendorReq;
}

/**
 * @brief       The callback function which called when get SET CONFIGURATION request
 *
 * @param[in]   pfnSetConfigCallback    Callback function pointer for SET CONFIGURATION request
 *
 * @return      None
 *
 * @details     This function is used to set the callback function which will be called at SET CONFIGURATION request.
 */
void USBD_SetConfigCallback(SET_CONFIG_CB pfnSetConfigCallback)
{
    g_usbd_pfnSetConfigCallback = pfnSetConfigCallback;
}


/**
 * @brief       EP stall lock function to avoid stall clear by USB SET FEATURE request.
 *
 * @param[in]   u32EpBitmap    Use bitmap to select which endpoints will be locked
 *
 * @return      None
 *
 * @details     This function is used to lock relative endpoint to avoid stall clear by SET FEATURE request.
 *              If ep stall locked, user needs to reset USB device or re-configure device to clear it.
 */
void USBD_LockEpStall(uint32_t u32EpBitmap)
{
    g_u32EpStallLock = u32EpBitmap;
}


/*@}*/ /* end of group USBD_EXPORTED_FUNCTIONS */

/*@}*/ /* end of group USBD_Driver */

/*@}*/ /* end of group Standard_Driver */

#ifdef __cplusplus
}
#endif
