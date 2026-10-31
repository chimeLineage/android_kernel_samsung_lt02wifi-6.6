// SPDX-License-Identifier: GPL-2.0-only
/*
 * Marvell PXA988/PXA986 clock driver
 *
 * Only the clocks the SM-T210 (lt02wifi) bring-up needs, with the
 * register fields, selections and rates of the vendor 3.4 kernel of that
 * board (kernel/samsung/lt02, arch/arm/mach-mmp/: clock-pxa988.c,
 * pxa988.c, reset.c, include/mach/regs-*.h). lt02/CLOCKS.md lists every
 * clock with the vendor file:line it comes from.
 *
 * No PLL is programmed. PLL1 and the sources behind the APB function
 * clock selections run as the bootloader left them and are registered as
 * fixed rates, at the rates the vendor kernel declares for them. What is
 * programmed is what the vendor kernel programs at boot: the function
 * clock selections, the SDH source and divider, and the gates.
 *
 * Nothing here is turned off for being unused: the APBC clocks have no
 * is_enabled and the gates are CLK_IGNORE_UNUSED, so whatever the
 * bootloader left running keeps running until a driver takes it.
 */

#include <linux/bitfield.h>
#include <linux/clk-provider.h>
#include <linux/delay.h>
#include <linux/io.h>
#include <linux/iopoll.h>
#include <linux/kernel.h>
#include <linux/of_address.h>
#include <linux/slab.h>
#include <linux/spinlock.h>

#include <dt-bindings/clock/marvell,pxa988.h>

#include "clk.h"

/* APBC at 0xd4015000 and APBCP at 0xd403b000 (regs-apbc.h:80-109) */
#define APBC_UART1		0x000
#define APBC_UART2		0x004
#define APBC_GPIO		0x008
#define APBC_PWM2		0x014
#define APBC_PWM3		0x018
#define APBC_RTC		0x028
#define APBC_TWSI0		0x02c
#define APBC_TIMERS		0x034
#define APBC_DROTS		0x058	/* the thermal sensor */
#define APBC_TWSI1		0x060
#define APBCP_PWRTWSI		0x028

/* MPMU at 0xd4050000 (regs-mpmu.h:18-28, :50) */
#define MPMU_FCCR		0x008
#define MPMU_PLL3CR		0x01c
#define MPMU_PLL2CR		0x034
#define MPMU_WDTPCR		0x200

/* APMU at 0xd4282800 (regs-apmu.h:38-39, :56 for PXA988, :74-94) */
#define APMU_CP_CCR		0x000
#define APMU_CCR		0x004
#define APMU_CCSR		0x00c
#define APMU_SDH0		0x054
#define APMU_SDH1		0x058
#define APMU_SDH2		0x0e0
#define APMU_USB		0x05c	/* regs-apmu.h:40 */
#define APMU_ISR		0x0a0
#define APMU_MC_HW_SLP_TYPE	0x0b0
#define APMU_PLL_SEL_STATUS	0x0c4
#define APMU_GC			0x0cc	/* regs-apmu.h:48 */
#define APMU_CC2SR		0x104
#define CIU_CA9_CPU_CONF_SRAM_0	0x0c8	/* L1 read/write timing, regs-ciu.h:64 */
#define CIU_CA9_CPU_CONF_SRAM_1	0x0cc	/* L2 */

/* APB spare at 0xd4090000: PLL2 and PLL3 software control (clocks-soc.py) */
#define APBS_PLL2SW		0x104
#define APBS_PLL3SW		0x108

/* APB clock control bits (regs-apbc.h:156-163) */
#define APBC_APBCLK		BIT(0)
#define APBC_FNCLK		BIT(1)
#define APBC_RST		BIT(2)
#define APBC_FNCLKSEL_MASK	GENMASK(6, 4)
/* apbc_clk_enable() and twsi_clk_enable() wait 10 us between the steps */
#define APBC_DELAY_US		10

/* SDH clock control (clock-pxa988.c:974-986) */
#define SDH_ALL_RESET		BIT(0)	/* APMU_SDH0 only: 1 while any host runs */
#define SDH_ACLK_EN		BIT(3)	/* APMU_SDH0 only: AXI clock of the 3 hosts */
#define SDH_FCLK_EN		(BIT(4) | BIT(1))
#define SDH_FCLK_SEL_SHIFT	6
#define SDH_FCLK_SEL_WIDTH	1
#define SDH_FCLK_DIV_SHIFT	8
#define SDH_FCLK_DIV_WIDTH	3
#define SDH_FCLK_REQ_BIT	11

/* USB device controller clock (clock-pxa988.c:3013-3014) */
#define USB_AXI_RST		BIT(0)
#define USB_AXICLK_EN		BIT(3)

/* GPU clock control (clock-pxa988.c:1486-1500) */
#define GC_ACLK_EN		BIT(3)
#define GC_FCLK_EN		(BIT(4) | BIT(5))	/* function and AHB register clocks */
#define GC_FCLK_SEL_SHIFT	6
#define GC_FCLK_DIV_SHIFT	12
#define GC_FCLK_REQ_BIT		15
#define GC_ACLK_SEL_SHIFT	20
#define GC_ACLK_DIV_SHIFT	17
#define GC_ACLK_REQ_BIT		16
#define GC_SEL_WIDTH		2
#define GC_DIV_WIDTH		3

/*
 * Core frequency change (acpuclock-pxa988.c:55-160, the pmum_fccr,
 * pmua_cc, pmua_dm_cc, pmua_cc2 and pmua_pllsel unions; clock-pxa988.c:60-100
 * for the PLL registers). APMU_CCR and APMU_CCSR share the divider fields.
 */
#define FCCR_MOHCLKSEL		GENMASK(31, 29)	/* core source */
#define FCCR_AXICLKSEL1		BIT(25)		/* AXI source, high bit */
#define FCCR_DDRCLKSEL		GENMASK(24, 23)	/* DDR source */
#define FCCR_AXICLKSEL0		BIT(19)		/* AXI source, low bit */
#define CC_CORE_DIV		GENMASK(2, 0)
#define CC_BUS_MC_DIV		GENMASK(5, 3)	/* DDR interface (pdclk) */
#define CC_BIU_DIV		GENMASK(8, 6)	/* bus interface (baclk) */
#define CC_L2_DIV		GENMASK(11, 9)
#define CC_DDR_DIV		GENMASK(14, 12)	/* dclk = source / (n + 1) / 2 */
#define CC_BUS_DIV		GENMASK(17, 15)	/* AXI */
#define CCR_CORE_FREQ_CHG_REQ	BIT(24)
#define CCR_DDR_FREQ_CHG_REQ	BIT(25)
#define CCR_BUS_FREQ_CHG_REQ	BIT(26)
#define CCR_CORE_ALLOW_SPD_CHG	BIT(27)		/* also in APMU_CP_CCR, the CP's vote */
#define CCR_CORE_RD_ST_CLEAR	BIT(31)
#define CCSR_CP_RD_STATUS	BIT(24)
#define CCSR_AP_RD_STATUS	BIT(25)
#define ISR_AP_FC_DONE		BIT(1)
#define PLLSEL_APCLKSEL		GENMASK(3, 2)
#define PLLSEL_DDRCLKSEL	GENMASK(5, 4)
#define PLLSEL_AXICLKSEL	GENMASK(7, 6)
#define MC_TBL_FC_DIS		BIT(6)		/* APMU_MC_HW_SLP_TYPE: table based FC off */
#define MC_TBL_INDEX		GENMASK(5, 3)
#define CC2_PERI_DIV		GENMASK(2, 0)
#define PLL2CR_EN		BIT(8)
#define PLL2CR_CTRL		BIT(9)		/* 1: software control through EN */
#define PLL2CR_FBD		GENMASK(18, 10)
#define PLL2CR_REFD		GENMASK(23, 19)
#define PLL3CR_REFD		GENMASK(4, 0)
#define PLL3CR_FBD		GENMASK(13, 5)
#define PLL3CR_PCLK_1248_SEL	BIT(18)		/* core source 1 is PLL3P, not PLL1 1248 */
#define PLL3CR_PU		BIT(19)
#define PLLSW_DIVSELSE		GENMASK(7, 4)	/* single-ended output, PLL2 */
#define PLLSW_DIVSELDIFF	GENMASK(11, 8)	/* differential output, PLL3P */

#define NR_CLKS			(PXA988_CLK_DDR + 1)

struct pxa988_clk_unit {
	struct mmp_clk_unit unit;
	void __iomem *mpmu_base;
	void __iomem *apmu_base;
	void __iomem *apbc_base;
	void __iomem *apbcp_base;
	void __iomem *apbs_base;
	void __iomem *ciu_base;
};

/*
 * pll1_416 and pll1_624: clock-pxa988.c:179-189. The others are the rates
 * the vendor gives the APB clocks for the selection it programs (see
 * apbc_clks[]); RTC is 32000 in the vendor table, not 32768.
 */
static struct mmp_param_fixed_rate_clk fixed_rate_clks[] = {
	{PXA988_CLK_32K, "clk_32k", NULL, 0, 32000},
	{PXA988_CLK_3M25, "clk_3m25", NULL, 0, 3250000},
	{PXA988_CLK_13M, "clk_13m", NULL, 0, 13000000},
	{PXA988_CLK_14M7, "clk_14m7", NULL, 0, 14745600},
	{PXA988_CLK_33M, "clk_33m", NULL, 0, 33000000},
	{PXA988_CLK_PLL1_416, "pll1_416", NULL, 0, 416000000},
	{PXA988_CLK_PLL1_624, "pll1_624", NULL, 0, 624000000},
};

struct pxa988_apbc_clk {
	unsigned int id;
	const char *name;
	const char *parent_name;	/* NULL: the vendor gives no rate */
	unsigned int offset;
	u8 sel_shift;
	u8 sel_width;			/* 0: no function clock selection */
	u8 sel;
	unsigned int apbc_flags;
};

/*
 * Function clock selections as the vendor kernel programs them:
 * UART 1 = 14.7456 MHz, GPIO 0 = 13 MHz, RTC 0 = 32 kHz with the RTC
 * register access bit 7 (rtc_pe) (clock-pxa988.c:3302-3327); I2C 0 =
 * 33 MHz (twsi_clk_getrate(), :3100), PWRTWSI with its field at bits 3-4
 * (:3199); timer 3 = 3.25 MHz (pxa988.c:564-567). APBC_TIMERS feeds the
 * AP timer block at 0xd4014000, the vendor TIMERS1 (regs-timers.h:16).
 * The thermal sensor ("THERMALCLK", APBC_PXA988_DROTS) runs at 13 MHz,
 * selection 0 (clock-pxa988.c:3330).
 */
static const struct pxa988_apbc_clk apbc_clks[] = {
	{PXA988_CLK_UART1, "uart1_clk", "clk_14m7", APBC_UART1, 4, 3, 1, 0},
	{PXA988_CLK_UART2, "uart2_clk", "clk_14m7", APBC_UART2, 4, 3, 1, 0},
	{PXA988_CLK_GPIO, "gpio_clk", "clk_13m", APBC_GPIO, 4, 3, 0, 0},
	{PXA988_CLK_RTC, "rtc_clk", "clk_32k", APBC_RTC, 4, 3, 0, APBC_POWER_CTRL},
	{PXA988_CLK_I2C0, "i2c0_clk", "clk_33m", APBC_TWSI0, 4, 3, 0, 0},
	{PXA988_CLK_TIMERS1, "timers1_clk", "clk_3m25", APBC_TIMERS, 4, 3, 3, 0},
	{PXA988_CLK_I2C1, "i2c1_clk", "clk_33m", APBC_TWSI1, 4, 3, 0, 0},
	{PXA988_CLK_THERMAL, "thermal_clk", "clk_13m", APBC_DROTS, 4, 3, 0, 0},
};

static const struct pxa988_apbc_clk apbcp_clks[] = {
	{PXA988_CLK_I2C2, "i2c2_clk", "clk_33m", APBCP_PWRTWSI, 3, 2, 0, 0},
};

/* reset.c:345-348 writes 0x7, then 0x3: same layout as an APBC register */
static const struct pxa988_apbc_clk mpmu_clks[] = {
	{PXA988_CLK_WDT, "wdt_clk", NULL, MPMU_WDTPCR, 0, 0, 0, 0},
};

static DEFINE_SPINLOCK(apbc_lock);

/*
 * PWM3 and PWM4 share the APB bus clock of the PWM3 register (vendor
 * "pwm2", APBC + 0x14); the PWM4 function clock is in its own register
 * (vendor "pwm3", APBC + 0x18). pwm_clk_enable() (clock-pxa988.c:2741)
 * sets FNCLK with selection 0 (13 MHz), the shared APBCLK, and takes
 * both registers out of reset; pwm_clk_disable() clears FNCLK and the
 * selection, then the shared APBCLK.
 */
static struct mmp_param_gate_clk apbc_gate_clks[] = {
	{0, "pwm34_apb", "clk_13m", CLK_SET_RATE_PARENT | CLK_IGNORE_UNUSED,
	 APBC_PWM2, APBC_APBCLK | APBC_RST, APBC_APBCLK, 0, 0, &apbc_lock},
	{PXA988_CLK_PWM4, "pwm4_clk", "pwm34_apb", CLK_SET_RATE_PARENT | CLK_IGNORE_UNUSED,
	 APBC_PWM3, APBC_FNCLKSEL_MASK | APBC_RST | APBC_FNCLK, APBC_FNCLK, 0, 0, &apbc_lock},
};

/*
 * Puts the function clock selection where the vendor kernel puts it. As
 * in twsi_clk_init() (clock-pxa988.c:3036), a clock whose selection has
 * to change is gated first; its consumer's prepare turns it back on.
 */
static void __init pxa988_apbc_select(void __iomem *reg,
				      const struct pxa988_apbc_clk *c)
{
	u32 mask, val, old;

	if (!c->sel_width)
		return;

	mask = GENMASK(c->sel_shift + c->sel_width - 1, c->sel_shift);
	val = readl_relaxed(reg);
	old = (val & mask) >> c->sel_shift;
	if (old == c->sel)
		return;

	val &= ~APBC_FNCLK;
	writel_relaxed(val, reg);
	udelay(APBC_DELAY_US);
	val &= ~APBC_APBCLK;
	writel_relaxed(val, reg);
	val = (val & ~mask) | ((u32)c->sel << c->sel_shift);
	writel_relaxed(val, reg);
	pr_info("pxa988-clk: %s: function clock selection %u -> %u, gated\n",
		c->name, old, c->sel);
}

static void __init pxa988_register_apbc(struct mmp_clk_unit *unit,
					void __iomem *base,
					const struct pxa988_apbc_clk *clks,
					int size)
{
	struct clk *clk;
	int i;

	for (i = 0; i < size; i++) {
		pxa988_apbc_select(base + clks[i].offset, &clks[i]);
		clk = mmp_clk_register_apbc(clks[i].name, clks[i].parent_name,
					    base + clks[i].offset,
					    APBC_DELAY_US, clks[i].apbc_flags,
					    &apbc_lock);
		if (IS_ERR_OR_NULL(clk)) {
			pr_err("pxa988-clk: failed to register %s\n",
			       clks[i].name);
			continue;
		}
		mmp_clk_add(unit, clks[i].id, clk);
	}
}

static void __init pxa988_apb_periph_clk_init(struct pxa988_clk_unit *pxa_unit)
{
	struct mmp_clk_unit *unit = &pxa_unit->unit;

	pxa988_register_apbc(unit, pxa_unit->apbc_base, apbc_clks,
			     ARRAY_SIZE(apbc_clks));
	pxa988_register_apbc(unit, pxa_unit->apbcp_base, apbcp_clks,
			     ARRAY_SIZE(apbcp_clks));
	pxa988_register_apbc(unit, pxa_unit->mpmu_base, mpmu_clks,
			     ARRAY_SIZE(mpmu_clks));
	mmp_register_gate_clks(unit, apbc_gate_clks, pxa_unit->apbc_base,
			       ARRAY_SIZE(apbc_gate_clks));
}

static DEFINE_SPINLOCK(sdh_lock);

/* enum periph_clk_src (clock-pxa988.c:111-113): 0 pll1_416, 1 pll1_624 */
static const char * const sdh_parent_names[] = {"pll1_416", "pll1_624"};

struct pxa988_sdh_clk {
	unsigned int id;
	const char *name;
	const char *mix_name;
	unsigned int offset;
	u8 sel;
	u8 div;			/* register value: divides by div + 1 */
};

/*
 * Vendor host n is APMU_SDHn; the device table numbers the hosts from 1
 * (pxa988.c:844-846). Rates as sdhc_clk_init() programs them
 * (clock-pxa988.c:1070-1120): SD card 416/2 = 208 MHz, Wi-Fi 624/7 =
 * 89.1 MHz, eMMC 416/2 = 208 MHz.
 */
static const struct pxa988_sdh_clk sdh_clks[] = {
	{PXA988_CLK_SDH1, "sdh1_clk", "sdh1_mix", APMU_SDH0, 0, 1},
	{PXA988_CLK_SDH2, "sdh2_clk", "sdh2_mix", APMU_SDH1, 1, 6},
	{PXA988_CLK_SDH3, "sdh3_clk", "sdh3_mix", APMU_SDH2, 0, 1},
};

/*
 * The AXI clock of the three hosts and the reset of all of them live in
 * APMU_SDH0 (clock-pxa988.c:976-991): the gate keeps SDH_ALL_RESET at 1
 * (hosts out of reset) both ways.
 */
static struct mmp_param_gate_clk sdh_axi_gate_clk[] = {
	{PXA988_CLK_SDH_AXI, "sdh_axi_clk", NULL, CLK_IGNORE_UNUSED,
	 APMU_SDH0, SDH_ACLK_EN | SDH_ALL_RESET, SDH_ACLK_EN | SDH_ALL_RESET,
	 SDH_ALL_RESET, 0, &sdh_lock},
};

/*
 * The USB device controller's AXI clock and reset, "UDCCLK" of the 3.4
 * (clock-pxa988.c:3346): udc_clk_enable() writes both bits, udc_clk_disable()
 * clears them (:3015-3028). 0x9 on 3.4 with the gadget running (TWRP).
 */
static DEFINE_SPINLOCK(usb_lock);

static struct mmp_param_gate_clk usb_gate_clk[] = {
	{PXA988_CLK_USB, "usb_clk", NULL, 0, APMU_USB, USB_AXICLK_EN | USB_AXI_RST,
	 USB_AXICLK_EN | USB_AXI_RST, 0, 0, &usb_lock},
};

/*
 * As sdhc_clk_init() (clock-pxa988.c:1015) does, programs the source and
 * divider with a frequency change request; registers already holding
 * them are left alone.
 */
static void __init pxa988_sdh_select(void __iomem *reg,
				     const struct pxa988_sdh_clk *c)
{
	u32 sel_mask = GENMASK(SDH_FCLK_SEL_SHIFT + SDH_FCLK_SEL_WIDTH - 1,
			       SDH_FCLK_SEL_SHIFT);
	u32 div_mask = GENMASK(SDH_FCLK_DIV_SHIFT + SDH_FCLK_DIV_WIDTH - 1,
			       SDH_FCLK_DIV_SHIFT);
	u32 val = readl_relaxed(reg);
	u32 old_sel = (val & sel_mask) >> SDH_FCLK_SEL_SHIFT;
	u32 old_div = (val & div_mask) >> SDH_FCLK_DIV_SHIFT;

	if (old_sel == c->sel && old_div == c->div)
		return;

	val &= ~(sel_mask | div_mask);
	val |= ((u32)c->sel << SDH_FCLK_SEL_SHIFT) |
	       ((u32)c->div << SDH_FCLK_DIV_SHIFT) | BIT(SDH_FCLK_REQ_BIT);
	writel_relaxed(val, reg);
	pr_info("pxa988-clk: %s: source %u divider %u -> source %u divider %u\n",
		c->name, old_sel, old_div + 1, c->sel, c->div + 1);
}

static DEFINE_SPINLOCK(gc_lock);

/* periph_mux_sel (clock-pxa988.c:1130-1135): 2 and 3 are PLL2, not modelled */
static const char * const gc_parent_names[] = {"pll1_416", "pll1_624"};

struct pxa988_gc_clk {
	unsigned int id;
	const char *name;
	const char *mix_name;
	u8 sel_shift;
	u8 div_shift;
	u8 fc_bit;
	u32 enable;
	u8 sel;
	u8 div;			/* register value: divides by div + 1 */
};

/*
 * The GPU function clock ("GCCLK", clock-pxa988.c:1829) and its AXI bus
 * clock ("GC_ACLK", :1614), both in APMU_GC. gc_clk_enable() and
 * gc_aclk_enable() set the enable bits; the function clock gate also opens
 * the AHB register clock. The bootloader leaves source 0 divider 2 on both,
 * 208 MHz (APMU_GC 0x00021000, read on the tablet, 2026-10-21). The core
 * gets the vendor's top step, 624 MHz from pll1_624 (gc_fclk_tbl, :1663),
 * and the bus the vendor's 312 MHz from pll1_624/2 (gc_clk_init(),
 * clock-pxa988.c:1715, bus "comclk" 312), the way the vendor writes them:
 * source, divider and frequency change request together, the GPU powered or
 * not (__clk_set_mux_div(), :1262-1310), then up to 500 us for the request to
 * clear (__clk_wait_fc_done(), :1242). The core ran at the vendor's 416 MHz
 * boot rate until the soc-thermal zone could slow it through etnaviv's
 * cooling device past 85 C (2026-10-22, with DraVee's yes); 1313 mV is above
 * the 1225 the vendor asks for at 624.
 *
 * The bus runs at 416 MHz from pll1_416, the top of the vendor's gc_aclk_tbl
 * (clock-pxa988.c:1531; the vendor boots it at 312 and its DVFS table has no
 * level for it). What the GPU draws here is bound by memory, not by the core:
 * on the tablet (2026-10-24, tools/hwbench in one boot), core/bus 624/312
 * 6.84 ms for the 1125x1920 wallpaper and 12.31 for the shade composition,
 * 624/416 6.23 and 11.33, the core at 711 MHz (PLL2 single-ended output / 3,
 * DraVee's yes to a GPU overclock) 1-3% more and etnaviv's whole boot slower;
 * the shade's frames in SystemUI, 72 -> 61 ms median at 416.
 */
static const struct pxa988_gc_clk gc_clks[] = {
	{PXA988_CLK_GC, "gc_clk", "gc_mix", GC_FCLK_SEL_SHIFT, GC_FCLK_DIV_SHIFT,
	 GC_FCLK_REQ_BIT, GC_FCLK_EN, 1, 0},
	{PXA988_CLK_GC_BUS, "gc_bus_clk", "gc_bus_mix", GC_ACLK_SEL_SHIFT,
	 GC_ACLK_DIV_SHIFT, GC_ACLK_REQ_BIT, GC_ACLK_EN, 0, 0},
};

static void __init pxa988_gc_select(void __iomem *reg, const struct pxa988_gc_clk *c)
{
	u32 sel_mask = GENMASK(c->sel_shift + GC_SEL_WIDTH - 1, c->sel_shift);
	u32 div_mask = GENMASK(c->div_shift + GC_DIV_WIDTH - 1, c->div_shift);
	u32 val = readl_relaxed(reg);
	u32 old_sel = (val & sel_mask) >> c->sel_shift;
	u32 old_div = (val & div_mask) >> c->div_shift;
	int i;

	if (old_sel == c->sel && old_div == c->div)
		return;
	val &= ~(sel_mask | div_mask);
	val |= ((u32)c->sel << c->sel_shift) | ((u32)c->div << c->div_shift) | BIT(c->fc_bit);
	writel_relaxed(val, reg);
	udelay(2);
	for (i = 0; i < 50 && (readl_relaxed(reg) & BIT(c->fc_bit)); i++)
		udelay(10);
	if (readl_relaxed(reg) & BIT(c->fc_bit))
		pr_err("pxa988-clk: %s: frequency change request still pending (APMU_GC 0x%08x)\n",
		       c->name, readl_relaxed(reg));
	else
		pr_info("pxa988-clk: %s: source %u divider %u -> source %u divider %u\n",
			c->name, old_sel, old_div + 1, c->sel, c->div + 1);
}

static void __init pxa988_gc_clk_init(struct pxa988_clk_unit *pxa_unit)
{
	void __iomem *reg = pxa_unit->apmu_base + APMU_GC;
	struct mmp_clk_mix_config mix_config = {};
	struct clk *clk;
	int i;

	for (i = 0; i < ARRAY_SIZE(gc_clks); i++) {
		pxa988_gc_select(reg, &gc_clks[i]);
		mix_config.reg_info = (struct mmp_clk_mix_reg_info)
			DEFINE_MIX_REG_INFO(GC_DIV_WIDTH, gc_clks[i].div_shift,
					    GC_SEL_WIDTH, gc_clks[i].sel_shift,
					    gc_clks[i].fc_bit);
		mix_config.reg_info.reg_clk_ctrl = reg;
		clk = mmp_clk_register_mix(NULL, gc_clks[i].mix_name, gc_parent_names,
					   ARRAY_SIZE(gc_parent_names), 0, &mix_config,
					   &gc_lock);
		if (IS_ERR_OR_NULL(clk)) {
			pr_err("pxa988-clk: failed to register %s\n", gc_clks[i].mix_name);
			continue;
		}
		/* the core's mix too: where a ceiling on the rate the GPU asks for has to go */
		if (gc_clks[i].id == PXA988_CLK_GC)
			mmp_clk_add(&pxa_unit->unit, PXA988_CLK_GC_MIX, clk);
		clk = mmp_clk_register_gate(NULL, gc_clks[i].name, gc_clks[i].mix_name,
					    CLK_SET_RATE_PARENT, reg, gc_clks[i].enable,
					    gc_clks[i].enable, 0, 0, &gc_lock);
		if (IS_ERR_OR_NULL(clk)) {
			pr_err("pxa988-clk: failed to register %s\n", gc_clks[i].name);
			continue;
		}
		mmp_clk_add(&pxa_unit->unit, gc_clks[i].id, clk);
	}
}

/*
 * The core clock of both Cortex-A9s, with the vendor's operating points
 * for this chip (pxa988_op_array_z3ax_lpddr533, acpuclock-pxa988.c:481, as
 * the 3.4 prints them at boot with ddr_mode=1:
 * boot66/dump-20261020-1224/last_kmsg.txt). No PLL is programmed: PLL1 624
 * runs always, PLL2 at 1066 MHz feeds the DDR and PLL3P at 1205 MHz is where
 * the bootloader leaves the core. Each point keeps PERIPHCLK at core/8
 * (peri_clk_div 1 in all of them), so the driver never writes APMU_CC2.
 *
 * The voltage is not this driver's: the rail (drivers/devfreq/pxa988-ddr.c)
 * raises it before a change up and lowers it after a change down, through
 * the cpufreq transition notifier. The L1/L2 SRAM timing (RTC/WTC) follows
 * the point as in the vendor's core_fc_seq(): a slower point with a faster
 * point's timing needs more than its own voltage (its comment, acpuclock-
 * pxa988.c:1261), so the target's timing goes in before a change up, with
 * the voltage already raised, and after a change down, with it not yet
 * lowered.
 */
struct pxa988_cpu_op {
	unsigned long rate;	/* the vendor's name for the point, in Hz */
	u8 sel;			/* MPMU_FCCR mohclksel and PLL_SEL apclksel; 4: PLL1 1248 */
	u8 core_div;		/* register values: each divides by n + 1 */
	u8 l2_div;		/* from the core clock */
	u8 bus_mc_div;		/* from the L2 clock */
	u8 biu_div;		/* from the L2 clock */
	unsigned long exact;	/* from the PLL registers at init; 0: unusable */
};

static struct pxa988_cpu_op pxa988_cpu_ops[] = {
	{312000000, 0, 1, 0, 1, 1},	/* PLL1 624 / 2, L2 312, DDR 156, bus 156 */
	{624000000, 0, 0, 1, 0, 1},	/* PLL1 624, L2 312, DDR 312, bus 156 */
	{1066000000, 2, 0, 1, 0, 1},	/* PLL2, L2 533, DDR 533, bus 266 */
	{1205000000, 1, 0, 1, 0, 1},	/* PLL3P, L2 602, DDR 602, bus 301 */
	{1248000000, 4, 0, 1, 0, 1},	/* PLL1 1248, L2 624, DDR 624, bus 312 */
};

/*
 * 1248 MHz is the one point above the vendor's (DraVee, 2026-10-22: "um
 * pouco de overclock ... mas nao seja exagerado"): +3.6%, from PLL1's VCO
 * through source 1 with PLL3CR[18] clear, so no PLL is programmed either,
 * at the top voltage level (1313 mV) and the 1205 MHz SRAM timing. Source
 * 1 is PLL3P or PLL1 1248 by that bit, which switches the clock under a
 * core that runs from source 1: the bit only changes with the core on
 * another source.
 */
#define SEL_PLL1_1248		4

/*
 * cpu_rtcwtc_ax (acpuclock-pxa988.c:697): the L1 and L2 SRAM timing for the
 * points up to each rate; a point above the last takes the last
 * (__init_cpu_rtcwtc(), :702).
 */
static const struct pxa988_sram_timing {
	unsigned long max_rate;
	u32 l1, l2;
} pxa988_sram_timings[] = {
	{800000000, 0x88888888, 0x00008444},
	{1066000000, 0x99999999, 0x00009555},
	{1205000000, 0xaaaaaaaa, 0x0000a555},
};

/* pll_post_div_tbl (clock-pxa988.c:149): register value -> divider */
static const u8 pxa988_pll_post_div[16] = {
	[0] = 1, [2] = 2, [4] = 3, [5] = 4, [7] = 6, [8] = 8,
};

/* the vendor polls the lock 100000 reads and the FC done 1000 reads */
#define FC_LOCK_TIMEOUT_US	1000
#define FC_DONE_TIMEOUT_US	1000

struct pxa988_cpu_clk {
	struct clk_hw hw;
	void __iomem *mpmu;
	void __iomem *apmu;
	void __iomem *ciu;
	unsigned long rate;	/* the last rate the status registers gave */
};

#define to_pxa988_cpu_clk(_hw) container_of(_hw, struct pxa988_cpu_clk, hw)

static DEFINE_SPINLOCK(fc_lock);

/*
 * AP-CP frequency change exclusion (get_fc_lock(), acpuclock-pxa988.c:924):
 * a read of APMU_CCSR claims the lock for the AP, which holds it once
 * ap_rd_status is set and cp_rd_status clear. The CP never runs on this
 * Wi-Fi tablet, but it is the register protocol. Called with fc_lock held.
 */
static int pxa988_fc_get(struct pxa988_cpu_clk *c, u32 *ccsr)
{
	int ret = readl_poll_timeout_atomic(c->apmu + APMU_CCSR, *ccsr,
			(*ccsr & (CCSR_AP_RD_STATUS | CCSR_CP_RD_STATUS)) == CCSR_AP_RD_STATUS,
			1, FC_LOCK_TIMEOUT_US);

	if (ret)
		pr_err("pxa988-clk: cpu: the CP holds the frequency change lock (APMU_CCSR 0x%08x)\n",
		       *ccsr);
	return ret;
}

/* put_fc_lock(), acpuclock-pxa988.c:958: a pulse on core_rd_st_clear */
static void pxa988_fc_put(struct pxa988_cpu_clk *c)
{
	u32 ccr = readl_relaxed(c->apmu + APMU_CCR);

	writel_relaxed(ccr | CCR_CORE_RD_ST_CLEAR, c->apmu + APMU_CCR);
	writel_relaxed(ccr & ~CCR_CORE_RD_ST_CLEAR, c->apmu + APMU_CCR);
}

/* the SRAM timing for a core rate; called with fc_lock held */
static void pxa988_sram_timing_set(struct pxa988_cpu_clk *c, unsigned long rate)
{
	const struct pxa988_sram_timing *t = &pxa988_sram_timings[0];

	while (rate > t->max_rate && t < &pxa988_sram_timings[ARRAY_SIZE(pxa988_sram_timings) - 1])
		t++;
	if (readl_relaxed(c->ciu + CIU_CA9_CPU_CONF_SRAM_0) != t->l1 ||
	    readl_relaxed(c->ciu + CIU_CA9_CPU_CONF_SRAM_1) != t->l2) {
		writel_relaxed(t->l1, c->ciu + CIU_CA9_CPU_CONF_SRAM_0);
		writel(t->l2, c->ciu + CIU_CA9_CPU_CONF_SRAM_1);
	}
}

/* The source the core runs from now: PLL_SEL apclksel, 1 split by PLL3CR[18] */
static unsigned int pxa988_cpu_cur_sel(struct pxa988_cpu_clk *c)
{
	unsigned int sel = FIELD_GET(PLLSEL_APCLKSEL,
				     readl_relaxed(c->apmu + APMU_PLL_SEL_STATUS));

	if (sel == 1 && !(readl_relaxed(c->mpmu + MPMU_PLL3CR) & PLL3CR_PCLK_1248_SEL))
		return SEL_PLL1_1248;
	return sel;
}

static const struct pxa988_cpu_op *pxa988_cpu_op_of(unsigned int sel, u32 cc)
{
	int i;

	for (i = 0; i < ARRAY_SIZE(pxa988_cpu_ops); i++) {
		const struct pxa988_cpu_op *op = &pxa988_cpu_ops[i];

		if (op->sel == sel && op->core_div == FIELD_GET(CC_CORE_DIV, cc) &&
		    op->l2_div == FIELD_GET(CC_L2_DIV, cc) &&
		    op->bus_mc_div == FIELD_GET(CC_BUS_MC_DIV, cc) &&
		    op->biu_div == FIELD_GET(CC_BIU_DIV, cc))
			return op;
	}
	return NULL;
}

/* The point the core runs at, read from the status registers; NULL if none */
static const struct pxa988_cpu_op *pxa988_cpu_cur_op(struct pxa988_cpu_clk *c, u32 *ccsr)
{
	unsigned long flags;
	int ret;

	spin_lock_irqsave(&fc_lock, flags);
	ret = pxa988_fc_get(c, ccsr);
	if (!ret)
		pxa988_fc_put(c);
	spin_unlock_irqrestore(&fc_lock, flags);
	return ret ? NULL : pxa988_cpu_op_of(pxa988_cpu_cur_sel(c), *ccsr);
}

static unsigned long pxa988_cpu_recalc_rate(struct clk_hw *hw, unsigned long parent_rate)
{
	struct pxa988_cpu_clk *c = to_pxa988_cpu_clk(hw);
	const struct pxa988_cpu_op *op;
	u32 ccsr = 0;

	op = pxa988_cpu_cur_op(c, &ccsr);
	if (op) {
		c->rate = op->rate;
		return c->rate;
	}
	/*
	 * Without the lock, or at a point outside the table, the last rate read
	 * stands: 0 would reach the TWD through its rate notifier, and
	 * clockevents_config() divides by it
	 */
	pr_err("pxa988-clk: cpu: source %u with APMU_CCSR 0x%08x is none of the operating points, keeping %lu Hz\n",
	       pxa988_cpu_cur_sel(c), ccsr, c->rate);
	return c->rate;
}

/* The fastest usable point at or below the rate asked, else the slowest */
static int pxa988_cpu_determine_rate(struct clk_hw *hw, struct clk_rate_request *req)
{
	const struct pxa988_cpu_op *best = NULL, *low = NULL;
	int i;

	for (i = 0; i < ARRAY_SIZE(pxa988_cpu_ops); i++) {
		const struct pxa988_cpu_op *op = &pxa988_cpu_ops[i];

		if (!op->exact)
			continue;
		if (!low)
			low = op;
		if (op->rate <= req->rate)
			best = op;
	}
	if (!low)
		return -EINVAL;
	req->rate = (best ?: low)->rate;
	return 0;
}

/*
 * core_fc_seq() and set_core_freq() (acpuclock-pxa988.c:1284-1449), with
 * the lock taken and the interrupts off for the whole sequence: the SRAM
 * timing of a faster target, source, dividers with the request, the wait for
 * the AP FC done bit, the request cleared, the SRAM timing of the point it
 * runs at. A stale done bit is cleared first, so the wait sees this change.
 * From a point that is none of the table's, the timing changes only once the
 * change is done.
 */
static int pxa988_cpu_fc(struct pxa988_cpu_clk *c, const struct pxa988_cpu_op *op)
{
	const struct pxa988_cpu_op *now, *from, *ran;
	bool no_done = false;
	unsigned long flags;
	u32 ccsr, val, isr;
	int ret;

	spin_lock_irqsave(&fc_lock, flags);
	ret = pxa988_fc_get(c, &ccsr);
	if (ret)
		goto out_unlock;
	from = pxa988_cpu_op_of(pxa988_cpu_cur_sel(c), ccsr);
	if (from && from->rate < op->rate)
		pxa988_sram_timing_set(c, op->rate);

	val = readl_relaxed(c->apmu + APMU_CP_CCR);
	if (!(val & CCR_CORE_ALLOW_SPD_CHG)) {
		pr_warn("pxa988-clk: cpu: the CP did not allow the change, voting for it\n");
		writel_relaxed(val | CCR_CORE_ALLOW_SPD_CHG, c->apmu + APMU_CP_CCR);
	}
	writel_relaxed(readl_relaxed(c->apmu + APMU_ISR) & ~ISR_AP_FC_DONE, c->apmu + APMU_ISR);

	val = readl_relaxed(c->mpmu + MPMU_FCCR);
	val = (val & ~FCCR_MOHCLKSEL) |
	      FIELD_PREP(FCCR_MOHCLKSEL, op->sel == SEL_PLL1_1248 ? 1 : op->sel);
	writel_relaxed(val, c->mpmu + MPMU_FCCR);

	val = readl_relaxed(c->apmu + APMU_CCR);
	val &= ~(CC_CORE_DIV | CC_L2_DIV | CC_BUS_MC_DIV | CC_BIU_DIV);
	val |= FIELD_PREP(CC_CORE_DIV, op->core_div) | FIELD_PREP(CC_L2_DIV, op->l2_div) |
	       FIELD_PREP(CC_BUS_MC_DIV, op->bus_mc_div) | FIELD_PREP(CC_BIU_DIV, op->biu_div) |
	       CCR_CORE_ALLOW_SPD_CHG | CCR_CORE_FREQ_CHG_REQ;
	writel(val, c->apmu + APMU_CCR);

	ret = readl_poll_timeout_atomic(c->apmu + APMU_ISR, isr, isr & ISR_AP_FC_DONE,
					1, FC_DONE_TIMEOUT_US);
	no_done = ret;
	writel_relaxed(isr & ~ISR_AP_FC_DONE, c->apmu + APMU_ISR);
	writel_relaxed(readl_relaxed(c->apmu + APMU_CCR) & ~CCR_CORE_FREQ_CHG_REQ,
		       c->apmu + APMU_CCR);
	if (!no_done) {
		ran = pxa988_cpu_op_of(pxa988_cpu_cur_sel(c), readl_relaxed(c->apmu + APMU_CCSR));
		if (ran)
			pxa988_sram_timing_set(c, ran->rate);
	}
	pxa988_fc_put(c);
out_unlock:
	spin_unlock_irqrestore(&fc_lock, flags);
	if (no_done)
		pr_err("pxa988-clk: cpu: no FC done for %lu MHz (APMU_ISR 0x%08x)\n",
		       op->rate / 1000000, isr);
	if (ret)
		return ret;

	now = pxa988_cpu_cur_op(c, &ccsr);
	if (now != op) {
		pr_err("pxa988-clk: cpu: asked %lu MHz, runs %lu MHz (FCCR 0x%08x CCR 0x%08x CCSR 0x%08x PLL_SEL 0x%08x PLL3CR 0x%08x)\n",
		       op->rate / 1000000, now ? now->rate / 1000000 : 0,
		       readl_relaxed(c->mpmu + MPMU_FCCR), readl_relaxed(c->apmu + APMU_CCR),
		       ccsr, readl_relaxed(c->apmu + APMU_PLL_SEL_STATUS),
		       readl_relaxed(c->mpmu + MPMU_PLL3CR));
		return -EIO;
	}
	return 0;
}

static const struct pxa988_cpu_op *pxa988_cpu_usable(unsigned long rate)
{
	int i;

	for (i = 0; i < ARRAY_SIZE(pxa988_cpu_ops); i++)
		if (pxa988_cpu_ops[i].rate == rate && pxa988_cpu_ops[i].exact)
			return &pxa988_cpu_ops[i];
	return NULL;
}

static int pxa988_cpu_set_rate(struct clk_hw *hw, unsigned long rate, unsigned long parent_rate)
{
	struct pxa988_cpu_clk *c = to_pxa988_cpu_clk(hw);
	const struct pxa988_cpu_op *op = pxa988_cpu_usable(rate), *bridge;
	unsigned int cur;
	unsigned long flags;
	bool want_pll3p;
	u32 pll3cr;
	int ret;

	if (!op) {
		pr_err("pxa988-clk: cpu: %lu Hz is not a usable operating point\n", rate);
		return -EINVAL;
	}
	if (op->sel != 1 && op->sel != SEL_PLL1_1248)
		return pxa988_cpu_fc(c, op);

	/* source 1: PLL3CR[18] has to be right before the change, flipped off source 1 */
	want_pll3p = op->sel == 1;
	pll3cr = readl_relaxed(c->mpmu + MPMU_PLL3CR);
	if (!!(pll3cr & PLL3CR_PCLK_1248_SEL) != want_pll3p) {
		cur = pxa988_cpu_cur_sel(c);
		if (cur == 1 || cur == SEL_PLL1_1248) {
			bridge = pxa988_cpu_usable(1066000000) ?: pxa988_cpu_usable(624000000);
			if (!bridge) {
				pr_err("pxa988-clk: cpu: no point off source 1 to change PLL3CR[18] from\n");
				return -EINVAL;
			}
			ret = pxa988_cpu_fc(c, bridge);
			if (ret)
				return ret;
		}
		spin_lock_irqsave(&fc_lock, flags);
		pll3cr = readl_relaxed(c->mpmu + MPMU_PLL3CR);
		if (want_pll3p)
			pll3cr |= PLL3CR_PCLK_1248_SEL;
		else
			pll3cr &= ~PLL3CR_PCLK_1248_SEL;
		writel(pll3cr, c->mpmu + MPMU_PLL3CR);
		spin_unlock_irqrestore(&fc_lock, flags);
	}
	return pxa988_cpu_fc(c, op);
}

static const struct clk_ops pxa988_cpu_clk_ops = {
	.recalc_rate = pxa988_cpu_recalc_rate,
	.determine_rate = pxa988_cpu_determine_rate,
	.set_rate = pxa988_cpu_set_rate,
};

/*
 * PERIPHCLK, which the private timers (TWD) count: core / 4 / (peri_clk_div
 * + 1) on the A0 stepping (get_cur_cpu_op(), acpuclock-pxa988.c:1022), core/8
 * at every point. A child of the cpu clock so the TWD driver hears each
 * change (twd_rate_change(), arch/arm/kernel/smp_twd.c), with the exact rate
 * of the PLL behind the point: 1205 MHz is 26 MHz x 139 / 3.
 */
static unsigned long pxa988_twd_recalc_rate(struct clk_hw *hw, unsigned long parent_rate)
{
	int i;

	for (i = 0; i < ARRAY_SIZE(pxa988_cpu_ops); i++)
		if (pxa988_cpu_ops[i].rate == parent_rate && pxa988_cpu_ops[i].exact)
			return pxa988_cpu_ops[i].exact / 8;
	return parent_rate / 8;
}

static const struct clk_ops pxa988_twd_clk_ops = {
	.recalc_rate = pxa988_twd_recalc_rate,
};

static u32 __init pxa988_field(u32 mask, u32 val)
{
	return (val & mask) >> __ffs(mask);
}

/* PLL2 single-ended or PLL3 differential output in Hz, 0 when off or unknown */
static unsigned long __init pxa988_pll_rate(u32 cr, u32 fbd_mask, u32 refd_mask, u32 sw, u32 div_mask)
{
	unsigned int refd = pxa988_field(refd_mask, cr);
	unsigned int div = pxa988_pll_post_div[pxa988_field(div_mask, sw)];

	if (!refd || !div)
		return 0;
	return div_u64(26000000ULL * pxa988_field(fbd_mask, cr), refd * div);
}

static void __init pxa988_cpu_clk_init(struct pxa988_clk_unit *pxa_unit)
{
	struct clk_init_data init = {}, twd_init = {};
	static const char * const twd_parent[] = {"cpu"};
	unsigned long src[5] = {624000000, 0, 0, 0, 1248000000};
	struct pxa988_cpu_clk *c;
	struct clk_hw *twd;
	unsigned long flags, rate;
	u32 cr, peri;
	int i, ret;

	if (!pxa_unit->apbs_base || !pxa_unit->ciu_base)
		return;
	peri = FIELD_GET(CC2_PERI_DIV, readl_relaxed(pxa_unit->apmu_base + APMU_CC2SR));
	if (peri != 1) {
		pr_err("pxa988-clk: cpu: peri_clk_div %u, the operating points need 1: no cpu clock\n",
		       peri);
		return;
	}

	cr = readl_relaxed(pxa_unit->mpmu_base + MPMU_PLL2CR);
	if (!(cr & PLL2CR_CTRL) || (cr & PLL2CR_EN))	/* __pll2_is_enabled() */
		src[2] = pxa988_pll_rate(cr, PLL2CR_FBD, PLL2CR_REFD,
					 readl_relaxed(pxa_unit->apbs_base + APBS_PLL2SW),
					 PLLSW_DIVSELSE);
	cr = readl_relaxed(pxa_unit->mpmu_base + MPMU_PLL3CR);
	if (cr & PLL3CR_PU)
		src[1] = pxa988_pll_rate(cr, PLL3CR_FBD, PLL3CR_REFD,
					 readl_relaxed(pxa_unit->apbs_base + APBS_PLL3SW),
					 PLLSW_DIVSELDIFF);

	/* a point whose source is off or more than 0.1% away from its name stays out */
	for (i = 0; i < ARRAY_SIZE(pxa988_cpu_ops); i++) {
		struct pxa988_cpu_op *op = &pxa988_cpu_ops[i];
		unsigned long exact = src[op->sel] / (op->core_div + 1);

		if (abs_diff(exact, op->rate) > op->rate / 1000) {
			pr_err("pxa988-clk: cpu: %lu MHz left out, its source gives %lu Hz\n",
			       op->rate / 1000000, exact);
			continue;
		}
		op->exact = exact;
	}

	c = kzalloc(sizeof(*c), GFP_KERNEL);
	if (!c)
		return;
	c->mpmu = pxa_unit->mpmu_base;
	c->apmu = pxa_unit->apmu_base;
	c->ciu = pxa_unit->ciu_base;
	init.name = "cpu";
	init.ops = &pxa988_cpu_clk_ops;
	c->hw.init = &init;
	ret = clk_hw_register(NULL, &c->hw);
	if (ret) {
		pr_err("pxa988-clk: failed to register cpu: %d\n", ret);
		kfree(c);
		return;
	}
	mmp_clk_add(&pxa_unit->unit, PXA988_CLK_CPU, c->hw.clk);
	/* the timing of the point the core runs at, before any change; none from an unknown one */
	rate = clk_hw_get_rate(&c->hw);
	if (rate) {
		spin_lock_irqsave(&fc_lock, flags);
		pxa988_sram_timing_set(c, rate);
		spin_unlock_irqrestore(&fc_lock, flags);
	}

	twd = kzalloc(sizeof(*twd), GFP_KERNEL);
	if (!twd)
		return;
	twd_init.name = "twd";
	twd_init.ops = &pxa988_twd_clk_ops;
	twd_init.parent_names = twd_parent;
	twd_init.num_parents = 1;
	twd->init = &twd_init;
	ret = clk_hw_register(NULL, twd);
	if (ret) {
		pr_err("pxa988-clk: failed to register twd: %d\n", ret);
		kfree(twd);
		return;
	}
	mmp_clk_add(&pxa_unit->unit, PXA988_CLK_TWD, twd->clk);
	pr_info("pxa988-clk: cpu at %lu MHz, TWD at %lu Hz\n",
		clk_hw_get_rate(&c->hw) / 1000000, clk_hw_get_rate(twd));
}

/*
 * LPDDR2 and AXI, changed together as the vendor does (ddr_axi_fc_seq(),
 * acpuclock-pxa988.c:1656), at the vendor's points for this chip with
 * LPDDR2 533 (lpddr533_axi_oparray_z3ax, as the 3.4 prints them at boot:
 * boot66/dump-20261020-1224/last_kmsg.txt). The change is table based: the
 * memory controller runs the timing table of the point's index, which the
 * bootloader programs (the vendor kernel never writes them on the A0
 * stepping: ddr_dll_rst_wkr() is Zx only), and APMU_MC_HW_SLP_TYPE picks it.
 * Sources: 1 is pll1_624, 3 is PLL2P.
 */
struct pxa988_ddr_op {
	unsigned long rate;	/* dclk, Hz */
	u8 ddr_sel;		/* FCCR ddrclksel, PLL_SEL ddrclksel */
	u8 ddr_div;		/* dclk = source / (n + 1) / 2 */
	u8 tbl;			/* timing table index */
	u8 axi_sel;		/* FCCR axiclksel1:0, PLL_SEL axiclksel */
	u8 axi_div;		/* aclk = source / (n + 1) */
	unsigned long exact;	/* from the PLL registers at init; 0: unusable */
};

static struct pxa988_ddr_op pxa988_ddr_ops[] = {
	{156000000, 1, 1, 1, 1, 7},	/* pll1_624, AXI 78 */
	{312000000, 1, 0, 3, 1, 3},	/* pll1_624, AXI 156 */
	{533000000, 3, 0, 5, 3, 3},	/* PLL2P 1066, AXI 266 */
};

/* the same register handles as the cpu clock, and the same fc_lock */
static const struct pxa988_ddr_op *pxa988_ddr_cur_op(struct pxa988_cpu_clk *c, u32 *ccsr)
{
	unsigned long flags;
	u32 sel;
	int i, ret;

	spin_lock_irqsave(&fc_lock, flags);
	ret = pxa988_fc_get(c, ccsr);
	if (!ret)
		pxa988_fc_put(c);
	spin_unlock_irqrestore(&fc_lock, flags);
	if (ret)
		return NULL;
	sel = readl_relaxed(c->apmu + APMU_PLL_SEL_STATUS);
	for (i = 0; i < ARRAY_SIZE(pxa988_ddr_ops); i++) {
		const struct pxa988_ddr_op *op = &pxa988_ddr_ops[i];

		if (op->ddr_sel == FIELD_GET(PLLSEL_DDRCLKSEL, sel) &&
		    op->axi_sel == FIELD_GET(PLLSEL_AXICLKSEL, sel) &&
		    op->ddr_div == FIELD_GET(CC_DDR_DIV, *ccsr) &&
		    op->axi_div == FIELD_GET(CC_BUS_DIV, *ccsr))
			return op;
	}
	return NULL;
}

static unsigned long pxa988_ddr_recalc_rate(struct clk_hw *hw, unsigned long parent_rate)
{
	struct pxa988_cpu_clk *c = to_pxa988_cpu_clk(hw);
	const struct pxa988_ddr_op *op;
	u32 ccsr = 0;

	op = pxa988_ddr_cur_op(c, &ccsr);
	if (op)
		return op->rate;
	pr_err("pxa988-clk: ddr: PLL_SEL 0x%08x with APMU_CCSR 0x%08x is none of the points\n",
	       readl_relaxed(c->apmu + APMU_PLL_SEL_STATUS), ccsr);
	return 0;
}

static int pxa988_ddr_determine_rate(struct clk_hw *hw, struct clk_rate_request *req)
{
	const struct pxa988_ddr_op *best = NULL, *low = NULL;
	int i;

	for (i = 0; i < ARRAY_SIZE(pxa988_ddr_ops); i++) {
		const struct pxa988_ddr_op *op = &pxa988_ddr_ops[i];

		if (!op->exact)
			continue;
		if (!low)
			low = op;
		if (op->rate <= req->rate)
			best = op;
	}
	if (!low)
		return -EINVAL;
	req->rate = (best ?: low)->rate;
	return 0;
}

/* ddr_axi_fc_seq() and set_ddr_axi_freq(), under fc_lock with the interrupts off */
static int pxa988_ddr_set_rate(struct clk_hw *hw, unsigned long rate, unsigned long parent_rate)
{
	struct pxa988_cpu_clk *c = to_pxa988_cpu_clk(hw);
	const struct pxa988_ddr_op *op = NULL, *now;
	bool no_done = false;
	unsigned long flags;
	u32 ccsr, val, isr;
	int i, ret;

	for (i = 0; i < ARRAY_SIZE(pxa988_ddr_ops); i++)
		if (pxa988_ddr_ops[i].rate == rate && pxa988_ddr_ops[i].exact)
			op = &pxa988_ddr_ops[i];
	if (!op) {
		pr_err("pxa988-clk: ddr: %lu Hz is not a usable point\n", rate);
		return -EINVAL;
	}

	spin_lock_irqsave(&fc_lock, flags);
	ret = pxa988_fc_get(c, &ccsr);
	if (ret)
		goto out_unlock;

	val = readl_relaxed(c->apmu + APMU_CP_CCR);
	if (!(val & CCR_CORE_ALLOW_SPD_CHG)) {
		pr_warn("pxa988-clk: ddr: the CP did not allow the change, voting for it\n");
		writel_relaxed(val | CCR_CORE_ALLOW_SPD_CHG, c->apmu + APMU_CP_CCR);
	}
	writel_relaxed(readl_relaxed(c->apmu + APMU_ISR) & ~ISR_AP_FC_DONE, c->apmu + APMU_ISR);

	val = readl_relaxed(c->mpmu + MPMU_FCCR);
	val &= ~(FCCR_DDRCLKSEL | FCCR_AXICLKSEL0 | FCCR_AXICLKSEL1);
	val |= FIELD_PREP(FCCR_DDRCLKSEL, op->ddr_sel) |
	       FIELD_PREP(FCCR_AXICLKSEL0, op->axi_sel & 1) |
	       FIELD_PREP(FCCR_AXICLKSEL1, op->axi_sel >> 1);
	writel_relaxed(val, c->mpmu + MPMU_FCCR);

	val = readl_relaxed(c->apmu + APMU_MC_HW_SLP_TYPE);
	val &= ~(MC_TBL_FC_DIS | MC_TBL_INDEX);
	val |= FIELD_PREP(MC_TBL_INDEX, op->tbl);
	writel_relaxed(val, c->apmu + APMU_MC_HW_SLP_TYPE);

	val = readl_relaxed(c->apmu + APMU_CCR);
	val &= ~(CC_DDR_DIV | CC_BUS_DIV);
	val |= FIELD_PREP(CC_DDR_DIV, op->ddr_div) | FIELD_PREP(CC_BUS_DIV, op->axi_div) |
	       CCR_CORE_ALLOW_SPD_CHG | CCR_DDR_FREQ_CHG_REQ | CCR_BUS_FREQ_CHG_REQ;
	writel(val, c->apmu + APMU_CCR);

	ret = readl_poll_timeout_atomic(c->apmu + APMU_ISR, isr, isr & ISR_AP_FC_DONE,
					1, FC_DONE_TIMEOUT_US);
	no_done = ret;
	writel_relaxed(isr & ~ISR_AP_FC_DONE, c->apmu + APMU_ISR);
	writel_relaxed(readl_relaxed(c->apmu + APMU_CCR) &
		       ~(CCR_DDR_FREQ_CHG_REQ | CCR_BUS_FREQ_CHG_REQ), c->apmu + APMU_CCR);
	pxa988_fc_put(c);
out_unlock:
	spin_unlock_irqrestore(&fc_lock, flags);
	if (no_done)
		pr_err("pxa988-clk: ddr: no FC done for %lu MHz (APMU_ISR 0x%08x)\n",
		       rate / 1000000, isr);
	if (ret)
		return ret;

	now = pxa988_ddr_cur_op(c, &ccsr);
	if (now != op) {
		pr_err("pxa988-clk: ddr: asked %lu MHz, runs %lu MHz (FCCR 0x%08x CCR 0x%08x CCSR 0x%08x PLL_SEL 0x%08x MC_HW_SLP_TYPE 0x%08x)\n",
		       rate / 1000000, now ? now->rate / 1000000 : 0,
		       readl_relaxed(c->mpmu + MPMU_FCCR), readl_relaxed(c->apmu + APMU_CCR),
		       ccsr, readl_relaxed(c->apmu + APMU_PLL_SEL_STATUS),
		       readl_relaxed(c->apmu + APMU_MC_HW_SLP_TYPE));
		return -EIO;
	}
	return 0;
}

static const struct clk_ops pxa988_ddr_clk_ops = {
	.recalc_rate = pxa988_ddr_recalc_rate,
	.determine_rate = pxa988_ddr_determine_rate,
	.set_rate = pxa988_ddr_set_rate,
};

static void __init pxa988_ddr_clk_init(struct pxa988_clk_unit *pxa_unit)
{
	struct clk_init_data init = {};
	unsigned long src[4] = {416000000, 624000000};
	struct pxa988_cpu_clk *c;
	u32 cr;
	int i, ret;

	if (!pxa_unit->apbs_base)
		return;
	cr = readl_relaxed(pxa_unit->mpmu_base + MPMU_PLL2CR);
	if (!(cr & PLL2CR_CTRL) || (cr & PLL2CR_EN)) {
		u32 sw = readl_relaxed(pxa_unit->apbs_base + APBS_PLL2SW);

		src[2] = pxa988_pll_rate(cr, PLL2CR_FBD, PLL2CR_REFD, sw, PLLSW_DIVSELSE);
		src[3] = pxa988_pll_rate(cr, PLL2CR_FBD, PLL2CR_REFD, sw, PLLSW_DIVSELDIFF);
	}
	for (i = 0; i < ARRAY_SIZE(pxa988_ddr_ops); i++) {
		struct pxa988_ddr_op *op = &pxa988_ddr_ops[i];
		unsigned long exact = src[op->ddr_sel] / (op->ddr_div + 1) / 2;

		if (abs_diff(exact, op->rate) > op->rate / 1000) {
			pr_err("pxa988-clk: ddr: %lu MHz left out, its source gives %lu Hz\n",
			       op->rate / 1000000, exact);
			continue;
		}
		op->exact = exact;
	}

	c = kzalloc(sizeof(*c), GFP_KERNEL);
	if (!c)
		return;
	c->mpmu = pxa_unit->mpmu_base;
	c->apmu = pxa_unit->apmu_base;
	init.name = "ddr";
	init.ops = &pxa988_ddr_clk_ops;
	/* the memory never stops: nothing gates it */
	init.flags = CLK_IS_CRITICAL;
	c->hw.init = &init;
	ret = clk_hw_register(NULL, &c->hw);
	if (ret) {
		pr_err("pxa988-clk: failed to register ddr: %d\n", ret);
		kfree(c);
		return;
	}
	mmp_clk_add(&pxa_unit->unit, PXA988_CLK_DDR, c->hw.clk);
	pr_info("pxa988-clk: ddr at %lu MHz\n", clk_hw_get_rate(&c->hw) / 1000000);
}

static void __init pxa988_axi_periph_clk_init(struct pxa988_clk_unit *pxa_unit)
{
	struct mmp_clk_unit *unit = &pxa_unit->unit;
	struct mmp_clk_mix_config mix_config = {
		.reg_info = DEFINE_MIX_REG_INFO(SDH_FCLK_DIV_WIDTH,
						SDH_FCLK_DIV_SHIFT,
						SDH_FCLK_SEL_WIDTH,
						SDH_FCLK_SEL_SHIFT,
						SDH_FCLK_REQ_BIT),
	};
	void __iomem *reg;
	struct clk *clk;
	int i;

	mmp_register_gate_clks(unit, sdh_axi_gate_clk, pxa_unit->apmu_base,
			       ARRAY_SIZE(sdh_axi_gate_clk));
	mmp_register_gate_clks(unit, usb_gate_clk, pxa_unit->apmu_base,
			       ARRAY_SIZE(usb_gate_clk));

	for (i = 0; i < ARRAY_SIZE(sdh_clks); i++) {
		reg = pxa_unit->apmu_base + sdh_clks[i].offset;
		pxa988_sdh_select(reg, &sdh_clks[i]);

		/* no CLK_SET_RATE_PARENT: the PLL1 outputs stay as they are */
		mix_config.reg_info.reg_clk_ctrl = reg;
		clk = mmp_clk_register_mix(NULL, sdh_clks[i].mix_name,
					   sdh_parent_names,
					   ARRAY_SIZE(sdh_parent_names), 0,
					   &mix_config, &sdh_lock);
		if (IS_ERR_OR_NULL(clk)) {
			pr_err("pxa988-clk: failed to register %s\n",
			       sdh_clks[i].mix_name);
			continue;
		}

		clk = mmp_clk_register_gate(NULL, sdh_clks[i].name,
					    sdh_clks[i].mix_name,
					    CLK_SET_RATE_PARENT | CLK_IGNORE_UNUSED,
					    reg, SDH_FCLK_EN, SDH_FCLK_EN, 0, 0,
					    &sdh_lock);
		if (IS_ERR_OR_NULL(clk)) {
			pr_err("pxa988-clk: failed to register %s\n",
			       sdh_clks[i].name);
			continue;
		}
		mmp_clk_add(unit, sdh_clks[i].id, clk);
	}
}

static void __init pxa988_clk_init(struct device_node *np)
{
	struct pxa988_clk_unit *pxa_unit;
	int i, n;

	pxa_unit = kzalloc(sizeof(*pxa_unit), GFP_KERNEL);
	if (!pxa_unit)
		return;

	pxa_unit->mpmu_base = of_iomap(np, 0);
	if (!pxa_unit->mpmu_base) {
		pr_err("pxa988-clk: failed to map mpmu registers\n");
		goto free_memory;
	}

	pxa_unit->apmu_base = of_iomap(np, 1);
	if (!pxa_unit->apmu_base) {
		pr_err("pxa988-clk: failed to map apmu registers\n");
		goto unmap_mpmu_region;
	}

	pxa_unit->apbc_base = of_iomap(np, 2);
	if (!pxa_unit->apbc_base) {
		pr_err("pxa988-clk: failed to map apbc registers\n");
		goto unmap_apmu_region;
	}

	pxa_unit->apbcp_base = of_iomap(np, 3);
	if (!pxa_unit->apbcp_base) {
		pr_err("pxa988-clk: failed to map apbcp registers\n");
		goto unmap_apbc_region;
	}

	/* only the cpu clock needs it (the PLL post dividers): without it the rest still runs */
	pxa_unit->apbs_base = of_iomap(np, 4);
	if (!pxa_unit->apbs_base)
		pr_err("pxa988-clk: failed to map apb spare registers: no cpu clock\n");
	/* and the SRAM timing of each point */
	pxa_unit->ciu_base = of_iomap(np, 5);
	if (!pxa_unit->ciu_base)
		pr_err("pxa988-clk: failed to map ciu registers: no cpu clock\n");

	mmp_clk_init(np, &pxa_unit->unit, NR_CLKS);
	if (!pxa_unit->unit.clk_table) {
		pr_err("pxa988-clk: no memory for the clock table\n");
		goto unmap_apbs_region;
	}

	mmp_register_fixed_rate_clks(&pxa_unit->unit, fixed_rate_clks,
				     ARRAY_SIZE(fixed_rate_clks));
	pxa988_apb_periph_clk_init(pxa_unit);
	pxa988_axi_periph_clk_init(pxa_unit);
	pxa988_gc_clk_init(pxa_unit);
	pxa988_cpu_clk_init(pxa_unit);
	pxa988_ddr_clk_init(pxa_unit);

	/* 29 when every clock with an ID registered (lt02/CLOCKS.md) */
	for (i = 0, n = 0; i < NR_CLKS; i++)
		if (pxa_unit->unit.clk_table[i])
			n++;
	pr_info("pxa988-clk: %d clocks registered\n", n);
	return;

unmap_apbs_region:
	if (pxa_unit->ciu_base)
		iounmap(pxa_unit->ciu_base);
	if (pxa_unit->apbs_base)
		iounmap(pxa_unit->apbs_base);
	iounmap(pxa_unit->apbcp_base);
unmap_apbc_region:
	iounmap(pxa_unit->apbc_base);
unmap_apmu_region:
	iounmap(pxa_unit->apmu_base);
unmap_mpmu_region:
	iounmap(pxa_unit->mpmu_base);
free_memory:
	kfree(pxa_unit);
}

CLK_OF_DECLARE(pxa988_clk, "marvell,pxa988-clock", pxa988_clk_init);
