/* SPDX-License-Identifier: MIT */
/* AES_Ctr: AES-128 counter mode with the NIST SP 800-38A F.5.1 / F.5.2 test vectors (CTR-AES128,
 * key 2b7e1516 28aed2a6 abf71588 09cf4f3c, initial counter block f0f1f2f3 ... fcfdfeff, four
 * blocks). Encrypts, compares, reads the counter back (it must have advanced by four), then
 * decrypts the ciphertext and compares it with the plaintext.
 *
 * Shows: CTR needs no key derivation (decryption uses the same key schedule; Mode 3 here); the
 * counter block goes to the IV registers with AES_IVR0 = its last 32 bits, which is the 32-bit
 * counter the hardware increments after each block (AES_GetIv reads it back); the word order of
 * key, IV and data as in AES_EcbCbc. A partial last block (not used here) is zero-padded by the
 * caller and the extra output bytes are discarded. GCM / GMAC / CCM are available in the driver
 * too (AES_SetPhase), but the message formatting (ICB / B0, length block) and the tag comparison
 * are the caller's.
 * SKU: AES exists on STM32G041 / G061 / G081 / G0C1 only, not on NUCLEO-G0B1RE. */
#include "ex_board.h"

#if SPL_G0_HAS_AES

#define BLOCKS 4U

static const uint32_t s_key[4] = {0x2B7E1516UL, 0x28AED2A6UL, 0xABF71588UL, 0x09CF4F3CUL};
static const uint32_t s_counter[4] = {0xF0F1F2F3UL, 0xF4F5F6F7UL, 0xF8F9FAFBUL, 0xFCFDFEFFUL};
static const uint32_t s_plain[BLOCKS][4] = {
    {0x6BC1BEE2UL, 0x2E409F96UL, 0xE93D7E11UL, 0x7393172AUL},
    {0xAE2D8A57UL, 0x1E03AC9CUL, 0x9EB76FACUL, 0x45AF8E51UL},
    {0x30C81C46UL, 0xA35CE411UL, 0xE5FBC119UL, 0x1A0A52EFUL},
    {0xF69F2445UL, 0xDF4F9B17UL, 0xAD2B417BUL, 0xE66C3710UL}};
static const uint32_t s_cipher[BLOCKS][4] = {
    {0x874D6191UL, 0xB620E326UL, 0x1BEF6864UL, 0x990DB6CEUL},
    {0x9806F66BUL, 0x7970FDFFUL, 0x8617187BUL, 0xB9FFFDFFUL},
    {0x5AE4DF3EUL, 0xDBD5D35EUL, 0x5B4F0902UL, 0x0DB03EABUL},
    {0x1E031DDAUL, 0x2FBE03D1UL, 0x792170A0UL, 0xF3009CEEUL}};

static void KeyToRegs(const uint32_t natural[4], uint32_t regs[4])
{
    uint32_t i;

    for (i = 0U; i < 4U; i++)
    {
        regs[i] = natural[3U - i]; /* AES_KEYR0 / AES_IVR0 = the last word */
    }
}

static void Start(AES_ModeTypeDef mode)
{
    AES_ConfigTypeDef cfg;
    uint32_t key[4];
    uint32_t iv[4];

    cfg.chaining = (uint8_t)AES_CHAIN_CTR;
    cfg.mode = (uint8_t)mode;
    cfg.key_256 = 0U;
    cfg.data_type = (uint8_t)AES_DATATYPE_32BIT;
    EX_CHECK(AES_Config(&cfg));
    KeyToRegs(s_key, key);
    KeyToRegs(s_counter, iv);
    EX_CHECK(AES_SetKey(key, 4U));
    EX_CHECK(AES_SetIv(iv));
    EX_CHECK(AES_Enable());
}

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
        EX_WAIT(AES_TryReadBlock(out), 5U);
        for (w = 0U; w < 4U; w++)
        {
            if (out[w] != expect[b][w])
            {
                ok = 0U;
            }
        }
    }
    Ex_Print(name);
    Ex_Print((ok != 0U) ? "  OK\r\n" : "  FAILED\r\n");
    return ok;
}

int main(void)
{
    uint32_t iv[4] = {0U, 0U, 0U, 0U};
    uint8_t all_ok = 1U;

    Ex_Init();
    Ex_Print("\r\nAES_Ctr: NIST SP 800-38A CTR-AES128\r\n");
    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_AES));
    EX_CHECK(AES_Disable());

    Start(AES_MODE_ENCRYPT);
    if (RunBlocks("CTR encrypt", s_plain, s_cipher) == 0U)
    {
        all_ok = 0U;
    }
    /* The counter (AES_IVR0) advanced once per block: 0xFCFDFEFF + 4. */
    EX_CHECK(AES_GetIv(iv));
    EX_CHECK(AES_Disable());
    Ex_Print("counter after 4 blocks ");
    Ex_PrintHex(iv[0]);
    if (iv[0] == (s_counter[3] + BLOCKS))
    {
        Ex_Print("  OK\r\n");
    }
    else
    {
        Ex_Print("  FAILED\r\n");
        all_ok = 0U;
    }

    Start(AES_MODE_DECRYPT);
    if (RunBlocks("CTR decrypt", s_cipher, s_plain) == 0U)
    {
        all_ok = 0U;
    }
    EX_CHECK(AES_Disable());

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
    Ex_Print("\r\nAES_Ctr: needs a SKU with AES (STM32G041 / G061 / G081 / G0C1)\r\n");
    for (;;)
    {
    }
}

#endif /* SPL_G0_HAS_AES */
