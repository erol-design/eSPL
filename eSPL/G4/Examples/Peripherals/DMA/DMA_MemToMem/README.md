# DMA_MemToMem

## Description

Three memory-to-memory transfers on DMA1 channel 1, each ended by an interrupt: (A) 1 KiB
SRAM -> SRAM in 32-bit words, data checked, cycles from `DMA_Enable` to the TC handler (DWT);
(B) 16 bytes of a const table in flash -> 16 words in SRAM with 8-bit source / 32-bit destination
width (the DMA zero-extends every byte, RM0440 Table 89); (C) a read from the reserved address
0xB0000000: bus error, TE interrupt, CCR.EN cleared by hardware, items left from CNDTR.
Shows the MEM2MEM address roles (CPAR = source), `DMA_Interrupts` after `DMA_Init`, stale flags
and the NVIC pending bit cleared before enabling, the handler clearing only TC / HT / TE (GIF is
refused while EN = 1, ES0431 2.3.1), `DMA_DeInit` before a new set-up, and the DSB before the
handler return (ES0431 2.1.3). No DMAMUX request is needed for memory-to-memory transfers.

## Hardware

NUCLEO-G431RB, no wiring. Console: ST-LINK virtual COM port, 115200 8N1.

## Expected result

```
DMA_MemToMem: DMA1 channel 1, memory-to-memory, TC / TE interrupts
A  1 KiB SRAM->SRAM: flags 0x00000002, wrong words 0, 1580 cycles to the TC handler  OK
B  flash bytes -> SRAM words: [1] 0x00000011 [15] 0x000000FF, wrong words 0  OK
C  read from 0xB0000000: flags 0x00000008, items left 4  TE as expected
done
```

The cycle count depends on the bus load; LD2 blinks at 1 Hz afterwards. The bus response of the
reserved area is the one RM0440 12.4.7 describes (transfer error); line C prints what the
silicon did, a missing TE is reported as `UNEXPECTED: no TE`.

## Driver calls

`RCC_EnablePeriphClock`, `NVIC_SetGrouping`, `NVIC_SetIrqPriority`, `NVIC_ClearPending`,
`NVIC_Enable`, `DMA_DeInit`, `DMA_Init`, `DMA_ClearFlags`, `DMA_Interrupts`, `DMA_Enable`,
`DMA_Flags`, `DMA_Remaining`. Direct (no driver API): DWT cycle counter.
