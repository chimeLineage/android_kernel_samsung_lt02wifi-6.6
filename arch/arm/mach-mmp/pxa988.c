// SPDX-License-Identifier: GPL-2.0-only
/*
 *  Marvell PXA988/PXA986 (dual Cortex-A9) support
 *
 *  Only what a device tree cannot express lives here: the L2 cache
 *  auxiliary control value. Everything else (GIC, SCU, APB timer, UART,
 *  framebuffer) is described in pxa988.dtsi.
 */

#include <asm/mach/arch.h>
#include <asm/hardware/cache-l2x0.h>

static const char *const pxa988_dt_board_compat[] __initconst = {
	"marvell,pxa988",
	NULL,
};

/*
 * The vendor 3.4 kernel of the SM-T210 calls
 * l2x0_init(base, 0x30800000, 0xFE7FFFFF) and logs
 * "AUX_CTRL 0x32c50000" with this value on the board.
 */
DT_MACHINE_START(PXA988_DT, "Marvell PXA988")
	.dt_compat	= pxa988_dt_board_compat,
	.l2c_aux_val	= 0x30800000,
	.l2c_aux_mask	= 0xfe7fffff,
MACHINE_END
