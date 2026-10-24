/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Clock IDs of the Marvell PXA988/PXA986 clock controller
 * ("marvell,pxa988-clock"). Peripheral names follow the vendor device
 * table (pxa988.c PXA988_DEVICE()): UART1/UART2 at 0xd4017000/0xd4018000,
 * I2C0-I2C2, PWM4 at 0xd401ac00, SDH1-SDH3 at 0xd4280000/0x800/0x1000.
 */
#ifndef __DTS_MARVELL_PXA988_CLOCK_H
#define __DTS_MARVELL_PXA988_CLOCK_H

/* fixed sources, at the rates the vendor 3.4 kernel declares */
#define PXA988_CLK_32K			1
#define PXA988_CLK_3M25			2
#define PXA988_CLK_13M			3
#define PXA988_CLK_14M7			4
#define PXA988_CLK_33M			5
#define PXA988_CLK_PLL1_416		6
#define PXA988_CLK_PLL1_624		7

/* apb peripherals (APBC, APBCP) and the watchdog (MPMU) */
#define PXA988_CLK_UART1		20
#define PXA988_CLK_UART2		21
#define PXA988_CLK_GPIO			22
#define PXA988_CLK_PWM4			23
#define PXA988_CLK_RTC			24
#define PXA988_CLK_I2C0			25
#define PXA988_CLK_I2C1			26
#define PXA988_CLK_I2C2			27
#define PXA988_CLK_TIMERS1		28
#define PXA988_CLK_WDT			29
#define PXA988_CLK_THERMAL		30

/* axi peripherals (APMU) */
#define PXA988_CLK_SDH_AXI		40
#define PXA988_CLK_SDH1			41
#define PXA988_CLK_SDH2			42
#define PXA988_CLK_SDH3			43
#define PXA988_CLK_USB			44
#define PXA988_CLK_GC			45	/* GPU core (fclk) */
#define PXA988_CLK_GC_BUS		46	/* GPU AXI bus (aclk) */
#define PXA988_CLK_GC_MIX		47	/* GPU core source and divider, under PXA988_CLK_GC */

/* the Cortex-A9 cores and their private timers (PERIPHCLK) */
#define PXA988_CLK_CPU			60
#define PXA988_CLK_TWD			61
#define PXA988_CLK_DDR			62	/* LPDDR2 and AXI, one frequency change */

#endif
