/* SPDX-License-Identifier: MIT */
/* AES_EcbCbc: AES-128 ECB and CBC encryption and decryption of the NIST SP 800-38A test vectors
 * (appendix F.1.1 / F.1.2 ECB-AES128, F.2.1 / F.2.2 CBC-AES128: four blocks, key
 * 2b7e1516 28aed2a6 abf71588 09cf4f3c, CBC IV 00010203 ... 0e0f). Every output block is compared
 * with the published value.
 *
 * Shows: the word order of the driver (no guessing): AES_KEYR0 / AES_IVR0 hold the LAST 32 bits
 * of the key / IV, so a key written in its usual reading order is reversed word by word
 * (KeyToRegs); data blocks are written first word = bits 127..96 with DATATYPE 32-bit (no
 * swapping). Decryption of ECB / CBC needs the decryption key schedule: once with Mode 2 (key
 * derivation, EN clears itself, AES_TryComplete reports the end) followed by Mode 3, once with
 * Mode 4 (derivation + decryption in one go). AES_Config, AES_SetKey and AES_SetIv need EN = 0;
 * every block result is collected (AES_TryReadBlock) before the next AES_WriteBlock. The AES has
 * only the AHB clock (caller duty: RCC_PERIPH_AES).
 * SKU: AES exists on STM32G041 / G061 / G081 / G0C1 only, not on NUCLEO-G0B1RE. */
#include "ex_board.h"

#if SPL_G0_HAS_AES

#define BLOCKS 4U

/* SP 800-38A, words in reading order (first byte = most significant byte of word 0). */
static const uint32_t s_key[4] = {0x2B7E1516UL, 0x28AED2A6UL, 0xABF71588UL, 0x09CF4F3CUL};
static const uint32_t s_iv[4] = {0x00010203UL, 0x04050607UL, 0x08090A0BUL, 0x0C0D0E0FUL};
static const uint32_t s_plain[BLOCKS][4] = {
    {0x6BC1BEE2UL, 0x2E409F96UL, 0xE93D7E11UL, 0x7393172AUL},
    {0xAE2D8A57UL, 0x1E03AC9CUL, 0x9EB76FACUL, 0x45AF8E51UL},
    {0x30C81C46UL, 0xA35CE411UL, 0xE5FBC119UL, 0x1A0A52EFUL},
    {0xF69F2445UL, 0xDF4F9B17UL, 0xAD2B417BUL, 0xE66C3710UL}};
static const uint32_t s_ecb[BLOCKS][4] = {{0x3AD77BB4UL, 0x0D7A3660UL, 0xA89ECAF3UL, 0x2466EF97UL},
                                          {0xF5D3D585UL, 0x03B9699DUL, 0xE785895AUL, 0x96FDBAAFUL},
                                          {0x43B1CD7FUL, 0x598ECE23UL, 0x881B00E3UL, 0xED030688UL},
                                          {0x7B0C785EUL, 0x27E8AD3FUL, 0x82232071UL, 0x04725DD4UL}};
static const uint32_t s_cbc[BLOCKS][4] = {{0x7649ABACUL, 0x8119B246UL, 0xCEE98E9BUL, 0x12E9197DUL},
                                          {0x5086CB9BUL, 0x507219EEUL, 0x95DB113AUL, 0x917678B2UL},
                                          {0x73BED6B8UL, 0xE3C1743BUL, 0x7116E69EUL, 0x22229516UL},
                                          {0x3FF1CAA1UL, 0x681FAC09UL, 0x120ECA30UL, 0x7586E1A7UL}};

/* Reading order -> register order: AES_KEYR0 / AES_IVR0 = bits 31..0 = the last word. */
static void KeyToRegs(const uint32_t natural[4], uint32_t regs[4])
{
    uint32_t i;

    for (i = 0U; i < 4U; i++)
    {
        regs[i] = natural[3U - i];
    }
}

static void Configure(AES_ChainTypeDef chain, AES_ModeTypeDef mode)
{
    AES_ConfigTypeDef cfg;

    cfg.chaining = (uint8_t)chain;
    cfg.mode = (uint8_t)mode;
    cfg.key_256 = 0U;
    cfg.data_type = (uint8_t)AES_DATATYPE_32BIT;
    EX_CHECK(AES_Config(&cfg));
}

/* Runs the four blocks through the enabled AES and compares them with expect. */
static uint8_t RunBlocks(const char *name, const uint32_t in[BLOCKS][4],
                         const uint32_t expect[BLOCKS][4])
{
    uint32_t out[4] = {0U, 0U, 0U, 0U};
    uint8_t ok = 1U;
    uint32_t b;
    uint32_t w;

    for (b = 0U; b < BLOCKS; b++)
    {
        EX_CHECK(AES_WriteBlock(in[b]));
        EX_WAIT(AES_TryReadBlock(out), 5U); /* a block takes microseconds */
        for (w = 0U; w < 4U; w++)
        {
            if (out[w] != expect[b][w])
            {
                ok = 0U;
            }
        }
    }
    EX_CHECK(AES_Disable());
    Ex_Print(name);
    Ex_Print(" last word ");
    Ex_PrintHex(out[3]);
    Ex_Print((ok != 0U) ? "  OK\r\n" : "  FAILED\r\n");
    return ok;
}

int main(void)
{
    uint32_t key[4];
    uint32_t iv[4];
    uint8_t enabled = 1U;
    uint8_t all_ok = 1U;

    Ex_Init();
    Ex_Print("\r\nAES_EcbCbc: NIST SP 800-38A AES-128 ECB / CBC\r\n");
    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_AES));
    EX_CHECK(AES_Disable()); /* EN = 0: configuration registers writable */
    KeyToRegs(s_key, key);
    KeyToRegs(s_iv, iv);

    /* ECB encryption: Mode 1. */
    Configure(AES_CHAIN_ECB, AES_MODE_ENCRYPT);
    EX_CHECK(AES_SetKey(key, 4U));
    EX_CHECK(AES_Enable());
    all_ok &= RunBlocks("ECB encrypt", s_plain, s_ecb);

    /* ECB decryption: Mode 2 prepares the decryption key in the key registers, then Mode 3. */
    Configure(AES_CHAIN_ECB, AES_MODE_KEY_DERIVATION);
    EX_CHECK(AES_SetKey(key, 4U));
    EX_CHECK(AES_Enable());
    EX_WAIT(AES_TryComplete(), 5U);
    EX_CHECK(AES_GetEnabled(&enabled));
    if (enabled != 0U) /* RM0444 20.7.1: EN is cleared by hardware after the derivation */
    {
        Ex_Fatal(SPL_ERR_HW, (uint32_t)__LINE__);
    }
    Configure(AES_CHAIN_ECB, AES_MODE_DECRYPT); /* keeps the derived key: no AES_SetKey */
    EX_CHECK(AES_Enable());
    all_ok &= RunBlocks("ECB decrypt", s_ecb, s_plain);

    /* CBC encryption: Mode 1 with the IV. */
    Configure(AES_CHAIN_CBC, AES_MODE_ENCRYPT);
    EX_CHECK(AES_SetKey(key, 4U));
    EX_CHECK(AES_SetIv(iv));
    EX_CHECK(AES_Enable());
    all_ok &= RunBlocks("CBC encrypt", s_plain, s_cbc);

    /* CBC decryption: Mode 4, key derivation and decryption in one step. */
    Configure(AES_CHAIN_CBC, AES_MODE_KEY_DERIVATION_DECRYPT);
    EX_CHECK(AES_SetKey(key, 4U));
    EX_CHECK(AES_SetIv(iv));
    EX_CHECK(AES_Enable());
    all_ok &= RunBlocks("CBC decrypt", s_cbc, s_plain);

    for (;;)
    {
        Ex_LedToggle(); /* slow blink = all OK, fast blink = a check failed */
        Ex_DelayMs((all_ok != 0U) ? 1000U : 100U);
    }
}

#else /* SPL_G0_HAS_AES */

int main(void)
{
    Ex_Init();
    Ex_Print("\r\nAES_EcbCbc: needs a SKU with AES (STM32G041 / G061 / G081 / G0C1)\r\n");
    for (;;)
    {
    }
}

#endif /* SPL_G0_HAS_AES */
