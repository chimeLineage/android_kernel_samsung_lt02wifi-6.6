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

#include <linux/clk-provider.h>
#include <linux/delay.h>
#include <linux/io.h>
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
#define APBC_TWSI1		0x060
#define APBCP_PWRTWSI		0x028

/* MPMU at 0xd4050000 (regs-mpmu.h:50) */
#define MPMU_WDTPCR		0x200

/* APMU at 0xd4282800 (regs-apmu.h:38-39, :56 for PXA988) */
#define APMU_SDH0		0x054
#define APMU_SDH1		0x058
#define APMU_SDH2		0x0e0
#define APMU_USB		0x05c	/* regs-apmu.h:40 */
#define APMU_GC			0x0cc	/* regs-apmu.h:48 */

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

#define NR_CLKS			(PXA988_CLK_GC_BUS + 1)

struct pxa988_clk_unit {
	struct mmp_clk_unit unit;
	void __iomem *mpmu_base;
	void __iomem *apmu_base;
	void __iomem *apbc_base;
	void __iomem *apbcp_base;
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
 */
static const struct pxa988_apbc_clk apbc_clks[] = {
	{PXA988_CLK_UART1, "uart1_clk", "clk_14m7", APBC_UART1, 4, 3, 1, 0},
	{PXA988_CLK_UART2, "uart2_clk", "clk_14m7", APBC_UART2, 4, 3, 1, 0},
	{PXA988_CLK_GPIO, "gpio_clk", "clk_13m", APBC_GPIO, 4, 3, 0, 0},
	{PXA988_CLK_RTC, "rtc_clk", "clk_32k", APBC_RTC, 4, 3, 0, APBC_POWER_CTRL},
	{PXA988_CLK_I2C0, "i2c0_clk", "clk_33m", APBC_TWSI0, 4, 3, 0, 0},
	{PXA988_CLK_TIMERS1, "timers1_clk", "clk_3m25", APBC_TIMERS, 4, 3, 3, 0},
	{PXA988_CLK_I2C1, "i2c1_clk", "clk_33m", APBC_TWSI1, 4, 3, 0, 0},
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
 * 208 MHz (APMU_GC 0x00021000, read on the tablet, 2026-10-21). They get the
 * vendor's boot rates, core 416 MHz from pll1_416 and bus 312 MHz from
 * pll1_624/2 (gc_clk_init(), clock-pxa988.c:1715; the 416 entry of
 * gc_fclk_tbl, :1663, bus "comclk" 312), the way the vendor writes them:
 * source, divider and frequency change request together, the GPU powered or
 * not (__clk_set_mux_div(), :1262-1310), then up to 500 us for the request to
 * clear (__clk_wait_fc_done(), :1242). 624/416 is the vendor's top step; it
 * waits for thermal control.
 */
static const struct pxa988_gc_clk gc_clks[] = {
	{PXA988_CLK_GC, "gc_clk", "gc_mix", GC_FCLK_SEL_SHIFT, GC_FCLK_DIV_SHIFT,
	 GC_FCLK_REQ_BIT, GC_FCLK_EN, 0, 0},
	{PXA988_CLK_GC_BUS, "gc_bus_clk", "gc_bus_mix", GC_ACLK_SEL_SHIFT,
	 GC_ACLK_DIV_SHIFT, GC_ACLK_REQ_BIT, GC_ACLK_EN, 1, 1},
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

	mmp_clk_init(np, &pxa_unit->unit, NR_CLKS);
	if (!pxa_unit->unit.clk_table) {
		pr_err("pxa988-clk: no memory for the clock table\n");
		goto unmap_apbcp_region;
	}

	mmp_register_fixed_rate_clks(&pxa_unit->unit, fixed_rate_clks,
				     ARRAY_SIZE(fixed_rate_clks));
	pxa988_apb_periph_clk_init(pxa_unit);
	pxa988_axi_periph_clk_init(pxa_unit);
	pxa988_gc_clk_init(pxa_unit);

	/* 24 when every clock with an ID registered (lt02/CLOCKS.md) */
	for (i = 0, n = 0; i < NR_CLKS; i++)
		if (pxa_unit->unit.clk_table[i])
			n++;
	pr_info("pxa988-clk: %d clocks registered\n", n);
	return;

unmap_apbcp_region:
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
