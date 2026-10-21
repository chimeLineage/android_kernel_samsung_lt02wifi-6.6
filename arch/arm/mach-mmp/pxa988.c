// SPDX-License-Identifier: GPL-2.0-only
/*
 *  Marvell PXA988/PXA986 (dual Cortex-A9) support
 *
 *  Only what a device tree cannot express lives here: the L2 cache
 *  auxiliary control value, enabling the SCU, quieting the Marvell ICU next
 *  to the GIC and the watchdog restart. Everything else (GIC, APB timer,
 *  UART, framebuffer) is described in pxa988.dtsi.
 */

#include <linux/delay.h>
#include <linux/init.h>
#include <linux/io.h>
#include <linux/irqchip.h>
#include <linux/of.h>
#include <linux/of_address.h>
#include <linux/printk.h>
#include <linux/reboot.h>
#include <asm/mach/arch.h>
#include <asm/hardware/cache-l2x0.h>
#include <asm/smp.h>
#include <asm/smp_scu.h>

/*
 * Watchdog restart, the sequence of do_wdt_reset() in the vendor 3.4 kernel
 * (arch/arm/mach-mmp/reset.c:329): the CP_TIMERS2 watchdog, clocked through
 * MPMU_WDTPCR, resets the SoC 0x20 ticks after it is armed. The vendor also
 * writes "reco" to RTC_BR0 here for "reboot recovery"; drivers/misc/
 * lt02_bootguard.c writes it from its reboot notifier instead, with the PMIC
 * bit the bootloader also needs.
 */
#define MPMU_PHYS		0xd4050000	/* include/mach/addr-map.h:43 */
#define MPMU_CPRR		0x0020		/* include/mach/regs-mpmu.h:24 */
#define MPMU_WDTPCR		0x0200		/* regs-mpmu.h:50 */
#define MPMU_APRR		0x1020		/* regs-mpmu.h:53 */
#define MPMU_DVCR		0x2000		/* regs-mpmu.h:74, PMUM_DVCR */
#define MPMU_DVC_AP		0x2020		/* regs-mpmu.h:68, PMUM_DVC_AP */
#define MPMU_DVC_STATUS		0x2040		/* regs-mpmu.h:73, PMUM_DVC_STATUS */
#define MPMU_APRR_CPR		BIT(0)		/* reset.c:317 */
#define MPMU_APRR_WDTR		BIT(4)		/* reset.c:316 */
#define MPMU_CPRR_DSPR		BIT(2)		/* reset.c:318 */
#define MPMU_CPRR_BBR		BIT(3)		/* reset.c:319 */

#define CP_TIMERS2_PHYS		0xd4080000	/* lt02/HARDWARE.md, SoC blocks */
#define TMR_WMER		0x0064		/* include/mach/regs-timers.h:27 */
#define TMR_WMR			0x0068		/* regs-timers.h:28 */
#define TMR_WVR			0x006c		/* regs-timers.h:29 */
#define TMR_WSR			0x0070		/* regs-timers.h:30 */
#define TMR_WFAR		0x009c		/* regs-timers.h:37 */
#define TMR_WSAR		0x00a0		/* regs-timers.h:38 */

/*
 * The Marvell ICU sits next to the GIC and can drive the cores' legacy IRQ and
 * FIQ lines, which the GIC passes through while its bypass is enabled (the GIC
 * driver keeps the bypass bits it finds). Before the GIC comes up, the vendor
 * masks the ICU's global outputs for every core and leaves each source routed
 * to core 0 as an IRQ with priority 0, that is masked (mmp_wakeupgen_init(),
 * arch/arm/mach-mmp/wakeupgen.c), except the three the CP owns. Without it a
 * source the bootloader left unmasked raises an FIQ that nobody handles and the
 * kernel freezes on the spot (the D1 boots, 10 to 25 s in).
 */
#define ICU_PHYS		0xd4282000	/* include/mach/regs-icu.h:16 */
#define ICU_INT_CONF(n)		((n) << 2)	/* regs-icu.h:19 */
#define ICU_INT_CONF_CPU0	BIT(6)		/* wakeupgen.c:27 */
#define ICU_INT_CONF_IRQ	BIT(4)		/* wakeupgen.c:30, IRQ rather than FIQ */
#define ICU_A9C0_FIQ_NUM	0x108		/* regs-icu.h:187 */
#define ICU_A9C0_IRQ_NUM	0x10c		/* regs-icu.h:188 */
#define ICU_CP_GBL_INT_MSK	0x110		/* regs-icu.h:189 */
#define ICU_A9C0_GBL_INT_MSK	0x114		/* regs-icu.h:190 */
#define ICU_A9C1_GBL_INT_MSK	0x144		/* pxa988_headsmp.S:76 */
#define ICU_GBL_MASK_IRQ_FIQ	0x3
#define ICU_NR_SOURCES		64
/* CP-owned sources (include/mach/irqs.h:121, :152, :153, minus 32) */
#define ICU_SRC_AIRQ		0
#define ICU_SRC_CP_TIMER1	31
#define ICU_SRC_CP_TIMER2_3	32
#define GIC_CPU_PHYS		0xd1dfe100	/* pxa988.dtsi, GIC CPU interface */
#define GIC_CPU_CTRL		0x00

/*
 * The bootloader leaves the SCU off (SCU_CTRL 0, read on 6.6 by stage D4)
 * while the kernel runs with the SMP bit of ACTLR set. The vendor 3.4 kernel
 * enables it in platform_smp_prepare_cpus() (platsmp.c:202; SCU_CTRL 0x21 on
 * the board, read from TWRP); mainline does that only from SMP operations,
 * whose smp_prepare_cpus this machine leaves out. Done here, the first
 * machine hook that can map it, so it also holds with nosmp.
 */
static void __init pxa988_init_scu(void)
{
	struct device_node *np;
	void __iomem *scu;
	u32 before;

	if (!IS_ENABLED(CONFIG_SMP) || !IS_ENABLED(CONFIG_HAVE_ARM_SCU))
		return;
	np = of_find_compatible_node(NULL, NULL, "arm,cortex-a9-scu");
	scu = of_iomap(np, 0);
	of_node_put(np);
	if (!scu) {
		pr_err("pxa988: cannot map the SCU, left off\n");
		return;
	}
	before = readl(scu);
	scu_enable(scu);
	pr_info("pxa988: SCU_CTRL 0x%x -> 0x%x\n", before, readl(scu));
	iounmap(scu);
}

static void __init pxa988_init_irq(void)
{
	void __iomem *icu = ioremap(ICU_PHYS, 0x200);
	void __iomem *gicc = ioremap(GIC_CPU_PHYS, 0x100);
	int src;

	pxa988_init_scu();
	if (!icu || !gicc) {
		pr_err("pxa988: cannot map the ICU or the GIC CPU interface, ICU left as found\n");
	} else {
		/* What the bootloader left, before it changes */
		pr_info("pxa988: ICU global masks CP 0x%x C0 0x%x C1 0x%x, C0 FIQ/IRQ num 0x%x/0x%x, GICC_CTLR 0x%x\n",
			readl(icu + ICU_CP_GBL_INT_MSK), readl(icu + ICU_A9C0_GBL_INT_MSK),
			readl(icu + ICU_A9C1_GBL_INT_MSK), readl(icu + ICU_A9C0_FIQ_NUM),
			readl(icu + ICU_A9C0_IRQ_NUM), readl(gicc + GIC_CPU_CTRL));
		writel(ICU_GBL_MASK_IRQ_FIQ, icu + ICU_CP_GBL_INT_MSK);
		writel(ICU_GBL_MASK_IRQ_FIQ, icu + ICU_A9C0_GBL_INT_MSK);
		writel(ICU_GBL_MASK_IRQ_FIQ, icu + ICU_A9C1_GBL_INT_MSK);
		for (src = 0; src < ICU_NR_SOURCES; src++) {
			if (src == ICU_SRC_AIRQ || src == ICU_SRC_CP_TIMER1 ||
			    src == ICU_SRC_CP_TIMER2_3)
				writel(readl(icu + ICU_INT_CONF(src)) & ~ICU_INT_CONF_CPU0,
				       icu + ICU_INT_CONF(src));
			else
				writel(ICU_INT_CONF_IRQ | ICU_INT_CONF_CPU0, icu + ICU_INT_CONF(src));
		}
	}
	if (icu)
		iounmap(icu);
	if (gicc)
		iounmap(gicc);
	irqchip_init();
}

static void __iomem *mpmu;
static void __iomem *wdt;

/* The watchdog registers take a write only after this two-word key */
static void pxa988_wdt_unlock(void)
{
	writel(0xbaba, wdt + TMR_WFAR);
	writel(0xeb10, wdt + TMR_WSAR);
}

static void pxa988_restart(enum reboot_mode mode, const char *cmd)
{
	u32 count;

	if (!mpmu || !wdt) {
		pr_emerg("pxa988: watchdog not mapped, cannot restart\n");
		return;
	}

	/* reset and enable the watchdog clock */
	writel(0x7, mpmu + MPMU_WDTPCR);
	readl(mpmu + MPMU_WDTPCR);
	writel(0x3, mpmu + MPMU_WDTPCR);
	readl(mpmu + MPMU_WDTPCR);

	/* watchdog counts and resets on match */
	pxa988_wdt_unlock();
	writel(0x3, wdt + TMR_WMER);

	/* hold the communication processor and reset its MSA, as the vendor */
	writel(readl(mpmu + MPMU_APRR) | MPMU_APRR_CPR, mpmu + MPMU_APRR);
	udelay(10);
	writel(readl(mpmu + MPMU_CPRR) | MPMU_CPRR_DSPR | MPMU_CPRR_BBR,
	       mpmu + MPMU_CPRR);
	udelay(10);

	/* negate the hardware reset to the watchdog after the system reset */
	writel(readl(mpmu + MPMU_APRR) | MPMU_APRR_WDTR, mpmu + MPMU_APRR);

	/* clear the previous status and match 0x20 ticks from now */
	pxa988_wdt_unlock();
	writel(0, wdt + TMR_WSR);
	count = readl(wdt + TMR_WVR);
	pxa988_wdt_unlock();
	writel((0x20 + count) & 0xffff, wdt + TMR_WMR);

	mdelay(1000);
	pr_emerg("pxa988: the watchdog did not reset the SoC\n");
}

static int __init pxa988_restart_init(void)
{
	if (!of_machine_is_compatible("marvell,pxa988"))
		return 0;
	mpmu = ioremap(MPMU_PHYS, 0x3000);
	wdt = ioremap(CP_TIMERS2_PHYS, 0x100);
	if (!mpmu || !wdt) {
		pr_err("pxa988: cannot map MPMU or CP_TIMERS2, restart will not work\n");
		return -ENOMEM;
	}
	/*
	 * Bring-up report of the voltage the bootloader left: the AP DVC level
	 * picks one of the four BUCK1 levels of the PMIC (vendor
	 * dvfs-pxa988.c:190; the levels are printed by lt02_bootguard)
	 */
	pr_info("pxa988: DVCR 0x%08x DVC_AP 0x%08x DVC_STATUS 0x%08x\n",
		readl(mpmu + MPMU_DVCR), readl(mpmu + MPMU_DVC_AP),
		readl(mpmu + MPMU_DVC_STATUS));
	return 0;
}
arch_initcall(pxa988_restart_init);

/*
 * The second Cortex-A9. The vendor 3.4 points the warm reset vector of the CIU
 * at the entry the core's boot ROM jumps to (reset-pxa988.c:137) and then
 * takes the core out of the core, debug and watchdog resets it sits in from
 * power-on (pxa_cpu_reset(), reset-pxa988.c:37-51: APMU_CC2_AP 0x00d00001 on
 * the board, read on 6.6). The 6.6 ARMv7 setup invalidates the L1 of a
 * Cortex-A9 itself (proc-v7.S __v7_ca9mp_setup), which the vendor's own entry
 * did before secondary_startup. Both cores idle with their APMU idle config
 * at 0 (no power down on WFI, read on 6.6), so a plain GIC IPI wakes them;
 * the vendor's extra APMU wakeup per IPI (platsmp.c:143) is for the low power
 * states this kernel does not use.
 */
#define CIU_PHYS		0xd4282c00	/* include/mach/addr-map.h */
#define CIU_CA9_WARM_RESET_VECTOR 0xd8		/* include/mach/regs-ciu.h:68 */
#define APMU_PHYS		0xd4282800
#define APMU_CC2_AP		0x100		/* include/mach/regs-apmu.h:47 */
#define APMU_CPU1_RESETS	(BIT(20) | BIT(22) | BIT(23))	/* reset-pxa988.h:20-22 */

static int pxa988_boot_secondary(unsigned int cpu, struct task_struct *idle)
{
	void __iomem *ciu = ioremap(CIU_PHYS, 0x100);
	void __iomem *apmu = ioremap(APMU_PHYS, 0x200);
	u32 cc2;
	int ret = 0;

	if (!ciu || !apmu) {
		pr_err("pxa988: cannot map the CIU or the APMU, CPU%u stays down\n", cpu);
		ret = -ENOMEM;
		goto out;
	}
	cc2 = readl(apmu + APMU_CC2_AP);
	if (cpu != 1 || !(cc2 & APMU_CPU1_RESETS)) {
		/* no hotplug: CPU1 runs once, out of the reset it powered on in */
		pr_err("pxa988: CPU%u not in reset (APMU_CC2_AP 0x%08x), not started\n", cpu, cc2);
		ret = -EBUSY;
		goto out;
	}
	/*
	 * secondary_startup_arm is ARM code, but in this Thumb-2 kernel the
	 * symbol carries the Thumb bit (vmlinux: c0101341, the code at
	 * c0101340 is "add r9, pc, #1; bx r9"). The boot ROM interworks on the
	 * vector, so with bit 0 set CPU1 ran that ARM code as Thumb and never
	 * came online (U1 on 21/10, the vector read back as 0x00101341).
	 */
	writel(__pa_symbol(secondary_startup_arm) & ~1UL, ciu + CIU_CA9_WARM_RESET_VECTOR);
	writel(cc2 & ~APMU_CPU1_RESETS, apmu + APMU_CC2_AP);
	pr_info("pxa988: CPU%u out of reset (APMU_CC2_AP 0x%08x -> 0x%08x)\n", cpu, cc2,
		readl(apmu + APMU_CC2_AP));
out:
	if (ciu)
		iounmap(ciu);
	if (apmu)
		iounmap(apmu);
	return ret;
}

static const struct smp_operations pxa988_smp_ops __initconst = {
	.smp_boot_secondary	= pxa988_boot_secondary,
};
CPU_METHOD_OF_DECLARE(pxa988_smp, "marvell,pxa988-smp", &pxa988_smp_ops);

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
	.init_irq	= pxa988_init_irq,
	.restart	= pxa988_restart,
MACHINE_END
