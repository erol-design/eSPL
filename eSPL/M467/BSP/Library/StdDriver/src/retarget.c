/**************************************************************************//**
 * @file     retarget.c
 * @version  V3.00
 * @brief    Debug Port and Semihost Setting Source File
 *
 * @copyright SPDX-License-Identifier: Apache-2.0
 * @copyright Copyright (C) 2022 Nuvoton Technology Corp. All rights reserved.
 ******************************************************************************/


#include <stdio.h>
#include "NuMicro.h"

#if(defined(__ICCARM__) && (__VER__ >= 9020000))
    #include <LowLevelIOInterface.h>
#endif


#if defined (__ICCARM__)
    #pragma diag_suppress=Pm150
#endif

int kbhit(void);
int IsDebugFifoEmpty(void);
void _ttywrch(int ch);


char GetChar(void);
void SendChar_ToUART(int ch);
void SendChar(int ch);

/* eSPL patch 0083 (ERR_CL_M46X_322) Contract: every debug port TX wait is bounded by RETARGET_TX_SPIN polls of
   FIFOSTS.TXFULL; a character that still finds the FIFO full is dropped and counted in g_u32RetargetTxDrop
   (vendor: endless wait, a stuck debug UART hung every printf). RX (GetChar, fgetc, _read) still blocks until a
   character arrives: reading the console is a blocking call by design. */
#ifndef RETARGET_TX_SPIN
#define RETARGET_TX_SPIN    (SystemCoreClock / 100UL)                    /* eSPL patch 0083: > 10 ms of polls */
#endif
volatile uint32_t g_u32RetargetTxDrop = 0UL;                             /* eSPL patch 0083 */

static void Retarget_PutRaw(uint32_t u32Ch)                              /* eSPL patch 0083 */
{
    uint32_t u32Spin = RETARGET_TX_SPIN;                                 /* eSPL patch 0083 */

    while((DEBUG_PORT->FIFOSTS & UART_FIFOSTS_TXFULL_Msk) != 0UL)        /* eSPL patch 0083 */
    {
        if(u32Spin-- == 0UL)                                             /* eSPL patch 0083 */
        {
            g_u32RetargetTxDrop++;                                       /* eSPL patch 0083 */
            return;                                                      /* eSPL patch 0083 */
        }
    }
    DEBUG_PORT->DAT = u32Ch;                                             /* eSPL patch 0083 */
}



#if defined(__ICCARM__)

# ifndef DEBUG_ENABLE_SEMIHOST
size_t __write(int handle, const unsigned char *buf, size_t bufSize)
{
    size_t nChars = 0;

    /* Check for the command to flush all handles */
    if(handle == -1)
    {
        return 0;
    }

    /* Check for stdout and stderr      (only necessary if FILE descriptors are enabled.) */

    if(handle != 1 && handle != 2)
    {
        return -1;
    }

    for(/* Empty */; bufSize > 0; --bufSize)
    {
        SendChar(*buf);
        ++buf;
        ++nChars;
    }

    return nChars;
}


size_t __read(int handle, unsigned char* buf, size_t bufSize)
{
    size_t nChars = 0;
    /* Check for stdin      (only necessary if FILE descriptors are enabled) */
    if(handle != 0)
    {
        return -1;
    }

    for(; bufSize > 0; --bufSize)
    {
        unsigned char c;
        c = GetChar();
        if(c == 0)
            break;
        *buf++ = c;
        ++nChars;
    }
    return nChars;
}
# endif
#endif


#if (defined(__ARMCC_VERSION) || defined(__ICCARM__))
    int fgetc(FILE* stream);
    int fputc(int ch, FILE* stream);
    int ferror(FILE* stream);
#endif



#if (defined(__ARMCC_VERSION ) && (__ARMCC_VERSION >= 400000) &&  (__ARMCC_VERSION < 600000))
    /* Insist on keeping widthprec, to avoid X propagation by benign code in C-lib */
    #pragma import _printf_widthprec
#endif

#if (defined(__ARMCC_VERSION) && (__ARMCC_VERSION < 6040000)) || (defined(__ICCARM__) && (__VER__ >= 8000000))
struct __FILE
{
    int handle; /* Add whatever you need here */
};
#endif

#if defined(__ARMCC_VERSION) && (__ARMCC_VERSION >= 6010050)
# ifdef __MICROLIB
FILE __stdout;
FILE __stdin;

__WEAK __NO_RETURN
void __aeabi_assert(const char* expr, const char* file, int line)
{
    char str[12], * p;

    fputs("*** assertion failed: ", stderr);
    fputs(expr, stderr);
    fputs(", file ", stderr);
    fputs(file, stderr);
    fputs(", line ", stderr);

    p = str + sizeof(str);
    *--p = '\0';
    *--p = '\n';
    while(line > 0)
    {
        *--p = '0' + (line % 10);
        line /= 10;
    }
    fputs(p, stderr);

    for(;;);
}


__WEAK
void abort(void)
{
    for(;;);
}

# else
__asm("  .global __ARM_use_no_argv\n");
__asm("  .global __use_no_semihosting\n");


FILE __stdout;
FILE __stdin;
FILE __stderr;

void _sys_exit(int return_code)__attribute__((noreturn));
void _sys_exit(int return_code)
{
    (void) return_code;
    while(1);
}


# endif
#endif // defined(__ARMCC_VERSION) && (__ARMCC_VERSION >= 6010050)


#if (defined(__ARMCC_VERSION) || defined(__ICCARM__))
    __WEAK
    uint32_t ProcessHardFault(uint32_t lr, uint32_t msp, uint32_t psp);
#endif


#if defined(DEBUG_ENABLE_SEMIHOST)
#if (defined(__ARMCC_VERSION) || defined(__ICCARM__))
/* The static buffer is used to speed up the semihost */
static char g_buf[16];
static uint8_t g_buf_len = 0;
static volatile int32_t g_ICE_Conneced = 1;



void _sys_exit(int return_code)__attribute__((noreturn));

/**
 * @brief    This function is called by Hardfault handler.
 * @param    None
 * @returns  None
 * @details  This function is called by Hardfault handler and check if it is caused by __BKPT or not.
 *
 */

uint32_t ProcessHardFault(uint32_t lr, uint32_t msp, uint32_t psp)
{
    uint32_t *sp = NULL;
    uint32_t inst = 0UL;   /* eSPL patch 0083 (ERR_CL_M46X_321): was compared uninitialised when sp is NULL */

    /* Check the used stack */
    if(lr & 0x40)
    {
        /* Secure stack used */
        if(lr & 4)
            sp = (uint32_t *)psp;
        else
            sp = (uint32_t *)msp;

    }
#if defined (__ARM_FEATURE_CMSE) &&  (__ARM_FEATURE_CMSE == 3U)
    else
    {
        /* Non-secure stack used */
        if(lr & 4)
            sp = (uint32_t *)__TZ_get_PSP_NS();
        else
            sp = (uint32_t *)__TZ_get_MSP_NS();

    }
#endif

    /* Get the instruction caused the hardfault */
    if(sp != NULL)
        inst = M16(sp[6]);


    if((sp != NULL) && (inst == 0xBEAB))   /* eSPL patch 0083 */
    {
        /*
            If the instruction is 0xBEAB, it means it is caused by BKPT without ICE connected.
            We still return for output/input message to UART.
        */
        g_ICE_Conneced = 0; // Set a flag for ICE offline
        sp[6] += 2; // return to next instruction
        return lr;  // Keep lr in R0
    }

    /* It is casued by hardfault (Not semihost). Just process the hard fault here. */
    /* TODO: Implement your hardfault handle code here */

    /*
    printf("  HardFault!\n\n");
    printf("r0  = 0x%x\n", sp[0]);
    printf("r1  = 0x%x\n", sp[1]);
    printf("r2  = 0x%x\n", sp[2]);
    printf("r3  = 0x%x\n", sp[3]);
    printf("r12 = 0x%x\n", sp[4]);
    printf("lr  = 0x%x\n", sp[5]);
    printf("pc  = 0x%x\n", sp[6]);
    printf("psr = 0x%x\n", sp[7]);
    */

    while(1) {}

}


static int32_t SH_DoCommand(int32_t n32In_R0, int32_t n32In_R1)
{
    __BKPT(0xAB);


    return n32In_R0;
}

static int32_t SH_ReadC()
{
    return SH_DoCommand(0x07, 0);   /* eSPL patch 0083: NULL is not an int32_t */
}

static int32_t SH_Write0(char *str)
{
    return SH_DoCommand(0x04, (int32_t)str);
}

static int32_t SH_ReportException()
{
    return SH_DoCommand(0x18, 0x20026);
}

#ifdef __ARMCC_VERSION
static int32_t SH_kbhit()
{
    return SH_DoCommand(0x101, 0);   /* eSPL patch 0083 */
}
#endif



/**
 *
 * @brief      The function to process semihosted command
 * @param[in]  n32In_R0  : semihost register 0
 * @param[in]  n32In_R1  : semihost register 1
 * @param[out] pn32Out_R0: semihost register 0
 * @retval     0: No ICE debug
 * @retval     1: ICE debug
 *
 */

#endif


# ifdef __ICCARM__
void __exit(int return_code)
{

    /* Check if link with ICE */
    if(SH_ReportException() == 0)
    {
        /* Make sure all message is print out */
        while(IsDebugFifoEmpty() == 0);
    }
label:
    goto label;  /* endless loop */
}
# else
void _sys_exit(int return_code)
{
    (void)return_code;
    /* Check if link with ICE */
    if(SH_ReportException() == 0)
    {
        /* Make sure all message is print out */
        while(IsDebugFifoEmpty() == 0);
    }
label:
    goto label;  /* endless loop */
}
# endif

#else // defined(DEBUG_ENABLE_SEMIHOST)
/* eSPL patch 0083 (ERR_CL_M46X_321): fault dump rewritten.
   - The stack pointer is checked before any read (vendor printed sp[6] before the NULL check and ended in
     `while(1U | *sp)`: a bad stack pointer faulted again, lockup).
   - Output goes through Retarget_PutRaw (bounded polled TX), not printf (heap, locks and blocking waits inside
     a fault handler).
   - The exception frame holds r0-r3, r12, lr, pc, xPSR only: r4..r7 are not decoded (vendor read sp[4..7] =
     r12 / lr / pc / xPSR and printed them as r4..r7). Immediate offsets are scaled (word x4, halfword x2) and the
     SP-relative form uses the stack pointer before the exception (vendor: pc + imm8). */
static void HF_PutStr(const char *pcStr)                                 /* eSPL patch 0083 */
{
    while(*pcStr != '\0')                                               /* eSPL patch 0083 */
    {
        if(*pcStr == '\n')                                              /* eSPL patch 0083 */
        {
            Retarget_PutRaw('\r');                                      /* eSPL patch 0083 */
        }
        Retarget_PutRaw((uint32_t)(uint8_t)*pcStr++);                    /* eSPL patch 0083 */
    }
}

static void HF_PutHex(const char *pcName, uint32_t u32Val)               /* eSPL patch 0083 */
{
    static const char s_acHex[] = "0123456789ABCDEF";                    /* eSPL patch 0083 */
    char acBuf[11];                                                      /* eSPL patch 0083 */
    uint32_t i;                                                          /* eSPL patch 0083 */

    acBuf[0] = '0';                                                      /* eSPL patch 0083 */
    acBuf[1] = 'x';                                                      /* eSPL patch 0083 */
    for(i = 0UL; i < 8UL; i++)                                           /* eSPL patch 0083 */
    {
        acBuf[2UL + i] = s_acHex[(u32Val >> (28UL - (4UL * i))) & 0xFUL];   /* eSPL patch 0083 */
    }
    acBuf[10] = '\0';                                                   /* eSPL patch 0083 */
    HF_PutStr(pcName);                                                   /* eSPL patch 0083 */
    HF_PutStr(acBuf);                                                    /* eSPL patch 0083 */
}

/* r0..r3 come from the exception frame; r4..r7 are not saved there: 0 (not known) */
static uint32_t HF_Reg(const uint32_t *sp, uint32_t u32R, uint32_t *pu32Val)   /* eSPL patch 0083 */
{
    if(u32R > 3UL)                                                       /* eSPL patch 0083 */
    {
        return 0UL;                                                      /* eSPL patch 0083 */
    }
    *pu32Val = sp[u32R];                                                 /* eSPL patch 0083 */
    return 1UL;                                                          /* eSPL patch 0083 */
}

__WEAK uint32_t ProcessHardFault(uint32_t lr, uint32_t msp, uint32_t psp)
{
    uint32_t *sp = NULL;
    uint32_t inst, addr, taddr = 0UL, tdata = 0UL, u32Base = 0UL, u32Off = 0UL;   /* eSPL patch 0083 */
    uint32_t u32Known = 0UL, u32HaveData;                                /* eSPL patch 0083 */
    uint32_t rm, rn, rt;                                                 /* eSPL patch 0083 */

    /* Check the used stack */
    if(lr & 0x40ul)                                                      /* eSPL patch 0083 */
    {
        /* Secure stack used */
        sp = (lr & 4UL) ? (uint32_t *)psp : (uint32_t *)msp;             /* eSPL patch 0083 */
    }
#if defined (__ARM_FEATURE_CMSE) &&  (__ARM_FEATURE_CMSE == 3)
    else
    {
        /* Non-secure stack used */
        if(lr & 4)
            sp = (uint32_t *)(__TZ_get_PSP_NS());
        else
            sp = (uint32_t *)(__TZ_get_MSP_NS());

    }
#endif

    if(sp == NULL)                                                       /* eSPL patch 0083: checked first */
    {
        HF_PutStr("HardFault: no exception frame\n");                   /* eSPL patch 0083 */
        for(;;)                                                          /* eSPL patch 0083 */
        {
        }
    }

    /* exception frame: r0 = sp[0], r1, r2, r3, r12 = sp[4], lr = sp[5], pc = sp[6], xPSR = sp[7] */
    addr = sp[6];                                                        /* eSPL patch 0083 */
    HF_PutHex("HardFault pc=", addr);                                    /* eSPL patch 0083 */
    HF_PutHex(" lr=", sp[5]);                                            /* eSPL patch 0083 */
    HF_PutHex(" xpsr=", sp[7]);                                          /* eSPL patch 0083 */
    HF_PutHex(" exc_return=", lr);                                       /* eSPL patch 0083 */
    HF_PutHex("\nr0=", sp[0]);                                          /* eSPL patch 0083 */
    HF_PutHex(" r1=", sp[1]);                                            /* eSPL patch 0083 */
    HF_PutHex(" r2=", sp[2]);                                            /* eSPL patch 0083 */
    HF_PutHex(" r3=", sp[3]);                                            /* eSPL patch 0083 */
    HF_PutHex(" r12=", sp[4]);                                           /* eSPL patch 0083 */
    HF_PutHex("\nCFSR=", SCB->CFSR);                                    /* eSPL patch 0083 */
    HF_PutHex(" HFSR=", SCB->HFSR);                                      /* eSPL patch 0083 */
    HF_PutHex(" BFAR=", SCB->BFAR);                                      /* eSPL patch 0083 */
    HF_PutHex(" MMFAR=", SCB->MMFAR);                                    /* eSPL patch 0083 */

    inst = M16(addr);                                                    /* eSPL patch 0083 */
    HF_PutHex("\ninst=", inst);                                         /* eSPL patch 0083 */

    rt = inst & 0x7UL;                                                   /* eSPL patch 0083 */
    rn = (inst >> 3) & 0x7UL;                                            /* eSPL patch 0083 */
    if(inst == 0xBEABUL)                                                 /* eSPL patch 0083 */
    {
        HF_PutStr(" BKPT without ICE connected\n");                     /* eSPL patch 0083 */
    }
    else if((inst >> 12) == 5UL)                                         /* eSPL patch 0083 */
    {
        /* 0101xx Load/store (register offset) */
        rm = (inst >> 6) & 0x7UL;                                        /* eSPL patch 0083 */
        u32Known = HF_Reg(sp, rn, &u32Base) & HF_Reg(sp, rm, &u32Off);   /* eSPL patch 0083 */
    }
    else if((inst >> 13) == 3UL)                                         /* eSPL patch 0083 */
    {
        /* 011Bxx Load/store word / byte (immediate offset): word offset imm5 x 4, byte imm5 */
        u32Off = ((inst >> 6) & 0x1FUL) * (((inst & BIT12) != 0UL) ? 1UL : 4UL);   /* eSPL patch 0083 */
        u32Known = HF_Reg(sp, rn, &u32Base);                             /* eSPL patch 0083 */
    }
    else if((inst >> 12) == 8UL)                                         /* eSPL patch 0083 */
    {
        /* 1000xx Load/store halfword (immediate offset): imm5 x 2 */
        u32Off = ((inst >> 6) & 0x1FUL) * 2UL;                           /* eSPL patch 0083 */
        u32Known = HF_Reg(sp, rn, &u32Base);                             /* eSPL patch 0083 */
    }
    else if((inst >> 12) == 9UL)                                         /* eSPL patch 0083 */
    {
        /* 1001xx Load/store (SP-relative): imm8 x 4 from the SP before the exception (frame 0x20 bytes, 0x68 with
           the FP context, + 4 when xPSR bit 9 shows the alignment word) */
        rt = (inst >> 8) & 0x7UL;                                        /* eSPL patch 0083 */
        u32Off = (inst & 0xFFUL) * 4UL;                                  /* eSPL patch 0083 */
        u32Base = (uint32_t)(uintptr_t)sp + (((lr & 0x10UL) != 0UL) ? 0x20UL : 0x68UL) +
                  (((sp[7] & BIT9) != 0UL) ? 4UL : 0UL);                 /* eSPL patch 0083 */
        u32Known = 1UL;                                                  /* eSPL patch 0083 */
    }
    else
    {
        HF_PutStr(" not a decoded load / store\n");                     /* eSPL patch 0083 */
        for(;;)                                                          /* eSPL patch 0083 */
        {
        }
    }

    if(inst != 0xBEABUL)                                                 /* eSPL patch 0083 */
    {
        HF_PutStr(((inst & BIT11) != 0UL) ? " LDR" : " STR");            /* eSPL patch 0083 */
        if(u32Known != 0UL)                                              /* eSPL patch 0083 */
        {
            taddr = u32Base + u32Off;                                    /* eSPL patch 0083 */
            HF_PutHex(" address=", taddr);                               /* eSPL patch 0083 */
        }
        else
        {
            HF_PutStr(" address not known (base / index register r4..r7 is not in the exception frame)");   /* eSPL patch 0083 */
        }
        u32HaveData = HF_Reg(sp, rt, &tdata);                            /* eSPL patch 0083 */
        if(((inst & BIT11) == 0UL) && (u32HaveData != 0UL))              /* eSPL patch 0083: STR data */
        {
            HF_PutHex(" data=", tdata);                                  /* eSPL patch 0083 */
        }
        HF_PutStr("\n");                                                /* eSPL patch 0083 */
    }

    for(;;)                                                              /* eSPL patch 0083 (vendor: while(1U | *sp)) */
    {
    }
}
#endif /* defined(DEBUG_ENABLE_SEMIHOST) */


/**
 * @brief    Routine to send a char
 *
 * @param[in] ch  A character data writes to debug port
 *
 * @returns  Send value from UART debug port
 *
 * @details  Send a target char to UART debug port .
 */
void SendChar_ToUART(int ch)
{
    if((char)ch == '\n')
    {
        Retarget_PutRaw('\r');               /* eSPL patch 0083: bounded wait */
    }

    Retarget_PutRaw((uint32_t)(uint8_t)ch);   /* eSPL patch 0083: bounded wait */
}

/**
 * @brief    Routine to send a char
 *
 * @param[in] ch A character data writes to debug port
 *
 * @returns  Send value from UART debug port or semihost
 *
 * @details  Send a target char to UART debug port or semihost.
 */
void SendChar(int ch)
{
#if defined(DEBUG_ENABLE_SEMIHOST)

    g_buf[g_buf_len++] = (char)ch;
    g_buf[g_buf_len] = '\0';
    if(g_buf_len + 1 >= sizeof(g_buf) || ch == '\n' || ch == '\0')
    {
        /* Send the char */
        if(g_ICE_Conneced)
        {

            (void)SH_Write0(g_buf);   /* eSPL patch 0083 */
        }
        else
        {
# if (DEBUG_ENABLE_SEMIHOST == 2) // Re-direct to UART Debug Port only when DEBUG_ENABLE_SEMIHOST=2
            int i;

            for(i = 0; i < g_buf_len; i++)
                SendChar_ToUART(g_buf[i]);
# endif
        }
        /* eSPL patch 0083 (ERR_CL_M46X_320): the buffer is emptied on every flush path. The vendor reset it only
           when SH_Write0 returned non-zero or after the UART copy (value 2): with the ICE gone and value 1, or
           SH_Write0 = 0, g_buf_len kept growing and g_buf[g_buf_len++] wrote past the 16-byte buffer. Without an
           ICE and with value 1 the text is dropped (no output path), as documented for DEBUG_ENABLE_SEMIHOST=1. */
        g_buf_len = 0;                 /* eSPL patch 0083 */
    }
#else
    SendChar_ToUART(ch);
#endif
}

/**
 * @brief    Routine to get a char
 *
 * @param    None
 *
 * @returns  Get value from UART debug port or semihost
 *
 * @details  Wait UART debug port or semihost to input a char.
 *           Contract (eSPL patch 0083, ERR_CL_M46X_322): blocks until a character arrives (no time-out).
 */
char GetChar(void)
{
#ifdef DEBUG_ENABLE_SEMIHOST
    int nRet;

# if defined (__ICCARM__)
    if(g_ICE_Conneced)
    {
        nRet = SH_ReadC();
        if(nRet != 0)
        {
            return nRet;
        }
    }
# else
    while(SH_kbhit())
    {
        {
            if((nRet = SH_ReadC()) != 0)
                return nRet;
        }
    }   /* eSPL patch 0083 (ERR_CL_M46X_320): closing brace of the while was missing (non-IAR build did not compile) */
# endif

# if (DEBUG_ENABLE_SEMIHOST == 2) // Re-direct to UART Debug Port only when DEBUG_ENABLE_SEMIHOST=2
    /* Use debug port when ICE is not connected at semihost mode */
    while(!g_ICE_Conneced)
    {
        if((DEBUG_PORT->FIFOSTS & UART_FIFOSTS_RXEMPTY_Msk) == 0)
        {
            return (DEBUG_PORT->DAT);
        }
    }
# endif


    return (0);
#else

    while(1)
    {
        if((DEBUG_PORT->FIFOSTS & UART_FIFOSTS_RXEMPTY_Msk) == 0U)
        {
            return ((char)DEBUG_PORT->DAT);
        }
    }

#endif
}

/**
 * @brief    Check any char input from UART
 *
 * @param    None
 *
 * @retval   0: No any char input
 * @retval   1: Have some char input
 *
 * @details  Check UART RSR RX EMPTY or not to determine if any char input from UART
 */

int kbhit(void)
{
    return !((DEBUG_PORT->FIFOSTS & UART_FIFOSTS_RXEMPTY_Msk) == UART_FIFOSTS_RXEMPTY_Msk);
}
/**
 * @brief    Check if debug message finished
 *
 * @param    None
 *
 * @retval   1: Message is finished
 * @retval   0: Message is transmitting.
 *
 * @details  Check if message finished (FIFO empty of debug port)
 */

int IsDebugFifoEmpty(void)
{
    return ((DEBUG_PORT->FIFOSTS & UART_FIFOSTS_TXEMPTYF_Msk) != 0U);
}

/**
 * @brief    C library retargetting
 *
 * @param[in]  ch  Write a character data
 *
 * @returns  None
 *
 * @details  Check if message finished (FIFO empty of debug port)
 */

void _ttywrch(int ch)
{
    SendChar(ch);
    return;
}


/**
 * @brief      Write character to stream
 *
 * @param[in]  ch       Character to be written. The character is passed as its int promotion.
 * @param[in]  stream   Pointer to a FILE object that identifies the stream where the character is to be written.
 *
 * @returns    If there are no errors, the same character that has been written is returned.
 *             If an error occurs, EOF is returned and the error indicator is set (see ferror).
 *
 * @details    Writes a character to the stream and advances the position indicator.\n
 *             The character is written at the current position of the stream as indicated \n
 *             by the internal position indicator, which is then advanced one character.
 *
 * @note       The above descriptions are copied from http://www.cplusplus.com/reference/clibrary/cstdio/fputc/.
 *
 *
 */

int fputc(int ch, FILE *stream)
{
    (void)stream;
    SendChar(ch);
    return ch;
}


#if (defined(__GNUC__) && !defined(__ARMCC_VERSION))

#if !defined(OS_USE_SEMIHOSTING)

#include <sys/stat.h>

int _write(int fd, char *ptr, int len)
{
    int i = len;

    if((ptr == NULL) || (len < 0))            /* eSPL patch 0083 (ERR_CL_M46X_322): vendor while(i--) ran over memory */
    {
        return -1;                            /* eSPL patch 0083 */
    }
    while(i--)
    {
        if(*ptr == '\n')
        {
            Retarget_PutRaw('\r');           /* eSPL patch 0083: bounded wait */
        }

        Retarget_PutRaw((uint32_t)(uint8_t)*ptr++);   /* eSPL patch 0083: bounded wait */

    }
    return len;
}

/* Contract (eSPL patch 0083): blocks until one character arrives (console read); len < 1 or ptr NULL: -1 */
int _read(int fd, char *ptr, int len)
{
    if((ptr == NULL) || (len < 1))            /* eSPL patch 0083 */
    {
        return -1;                            /* eSPL patch 0083 */
    }

    while((DEBUG_PORT->FIFOSTS & UART_FIFOSTS_RXEMPTY_Msk) != 0);
    *ptr = DEBUG_PORT->DAT;
    return 1;
}

/* Add implementations to fix linker warnings from the newlib-nano C library in VSCode-GCC14.3.1 */
int _close(int file) 
{
    return -1;
}

int _lseek(int file, int ptr, int dir) 
{
    return 0;
}

int _fstat(int file, struct stat *st) 
{
    st->st_mode = S_IFCHR;
    return 0;
}

int _isatty(int file) 
{
    return 1;
}

int _kill(int pid, int sig) 
{
    return -1;
}

int _getpid(void) 
{
    return 1;
}

int _open(const char *path, int flags, int mode)
{
    return -1;   /* eSPL patch 0083 (ERR_CL_M46X_322): no file system; vendor returned 1 (stdout) */
}

int _unlink(const char *path)
{
    return -1; 
}

#endif

#else
/**
 * @brief      Get character from UART debug port or semihosting input
 *
 * @param[in]  stream   Pointer to a FILE object that identifies the stream on which the operation is to be performed.
 *
 * @returns    The character read from UART debug port or semihosting
 *
 * @details    For get message from debug port or semihosting.
 *
 */

int fgetc(FILE *stream)
{
    (void)stream;
    return ((int)GetChar());
}

/**
 * @brief      Check error indicator
 *
 * @param[in]  stream   Pointer to a FILE object that identifies the stream.
 *
 * @returns    If the error indicator associated with the stream was set, the function returns a nonzero value.
 *             Otherwise, it returns a zero value.
 *
 * @details    Checks if the error indicator associated with stream is set, returning a value different
 *             from zero if it is. This indicator is generally set by a previous operation on the stream that failed.
 *
 * @note       The above descriptions are copied from http://www.cplusplus.com/reference/clibrary/cstdio/ferror/.
 *
 */

int ferror(FILE *stream)
{
    (void)stream;
    return 0;   /* eSPL patch 0083 (ERR_CL_M46X_322): no error indicator is kept; vendor EOF (non-zero) = always an error */
}
#endif
