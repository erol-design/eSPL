# M467_Template

Start project for NuMaker-M467HJ (M467HJHAN).

- HCLK 200 MHz from HXT 12 MHz, PCLK0/1 100 MHz.
- UART0 PB12/PB13, 115200 8N1, routed to the Nu-Link2-Me virtual COM port (ICESW2 pins 1 and 2 ON).
- LEDs PH4 / PH5 / PH6 step every 500 ms; a `tick N` line is printed each step.

Open `Keil/M467_Template.uvprojx` with Keil MDK (Arm Compiler 6.22, pack NuMicroM4_DFP 1.0.3).
Select your debug probe in the project options before the first download.

`Keil/sram.ini` comes from the Nuvoton BSP template (Apache-2.0); `main.c` is MIT.
