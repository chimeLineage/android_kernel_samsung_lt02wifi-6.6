// SPDX-License-Identifier: GPL-2.0-only
/*
 * PXA988/PXA986 GPU power island, as a generic power domain for the GC1000
 * (etnaviv, "vivante,gc").
 *
 * The vendor 3.4 kernel powers the island in hardware mode (gc_pwr(),
 * arch/arm/mach-mmp/pxa988.c:163-200 with GC_USE_HW_PWRCTRL): GC_HWMODE in
 * APMU_GC, the recommended value in the power block timer, then the GC bit of
 * APMU_PWR_CTRL, polled in APMU_PWR_STATUS for up to 5 ms; off clears the bit
 * and polls the other way. The hardware sequences the power switches, resets
 * and isolation itself. The bootloader leaves the island off (APMU_GC
 * 0x00021000, PWR_CTRL 0, PWR_STATUS 0, read on the tablet under the 6.6,
 * 2026-10-21).
 *
 * GC_HWMODE shares APMU_GC with the GPU clocks of the clock driver, so it is
 * set once here at probe, before any consumer can touch those clocks, and
 * left set, as the vendor never clears it. PWR_CTRL also holds the VPU and
 * ISP bits, which nothing drives on this kernel yet; the lock covers its
 * read-modify-write.
 *
 * The domain is not IRQ safe: the rail of the PXA988 DDR driver
 * (drivers/devfreq/pxa988-ddr.c) raises the voltage from its power
 * notifier before the island turns on, through the PMIC on I2C.
 *
 * reg: APMU_GC, then the power block from APMU_PWR_CTRL (0xd8) to
 * APMU_PWR_STATUS (0xf0).
 */

#include <linux/bitops.h>
#include <linux/io.h>
#include <linux/iopoll.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/pm_domain.h>
#include <linux/spinlock.h>

#define APMU_GC_HWMODE		BIT(11)		/* pxa988.c:144 */
#define PWR_CTRL		0x00		/* APMU 0xd8, regs-apmu.h:106 */
#define PWR_BLK_TMR		0x04		/* APMU 0xdc, regs-apmu.h:107 */
#define PWR_STATUS		0x18		/* APMU 0xf0, regs-apmu.h:108 */
#define PWR_GC			BIT(0)		/* GC_AUTO_PWR_ON, pxa988.c:128 */
#define PWR_BLK_TMR_VALUE	0x20001fff	/* "recommend value", pxa988.c:174 */
#define PWR_POLL_US		200
#define PWR_TIMEOUT_US		5000

struct pxa988_gc_power {
	struct generic_pm_domain genpd;
	struct device *dev;
	void __iomem *gc;
	void __iomem *pwr;
	spinlock_t lock;	/* PWR_CTRL, shared with the VPU and ISP bits */
};

static int pxa988_gc_power_set(struct generic_pm_domain *genpd, bool on)
{
	struct pxa988_gc_power *p = container_of(genpd, struct pxa988_gc_power, genpd);
	unsigned long flags;
	u32 val;
	int ret;

	spin_lock_irqsave(&p->lock, flags);
	if (on)
		writel(PWR_BLK_TMR_VALUE, p->pwr + PWR_BLK_TMR);
	val = readl(p->pwr + PWR_CTRL);
	writel(on ? val | PWR_GC : val & ~PWR_GC, p->pwr + PWR_CTRL);
	spin_unlock_irqrestore(&p->lock, flags);

	ret = readl_poll_timeout_atomic(p->pwr + PWR_STATUS, val, !!(val & PWR_GC) == on,
					PWR_POLL_US, PWR_TIMEOUT_US);
	if (ret)
		dev_err(p->dev, "GPU power %s timed out: APMU_GC 0x%08x PWR_CTRL 0x%08x PWR_STATUS 0x%08x\n",
			on ? "on" : "off", readl(p->gc), readl(p->pwr + PWR_CTRL), val);
	else
		dev_dbg(p->dev, "GPU power %s\n", on ? "on" : "off");
	return ret;
}

static int pxa988_gc_power_on(struct generic_pm_domain *genpd)
{
	return pxa988_gc_power_set(genpd, true);
}

static int pxa988_gc_power_off(struct generic_pm_domain *genpd)
{
	return pxa988_gc_power_set(genpd, false);
}

static int pxa988_gc_power_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct pxa988_gc_power *p;
	bool off;
	int ret;

	p = devm_kzalloc(dev, sizeof(*p), GFP_KERNEL);
	if (!p)
		return -ENOMEM;
	p->dev = dev;
	spin_lock_init(&p->lock);
	p->gc = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(p->gc))
		return dev_err_probe(dev, PTR_ERR(p->gc), "cannot map APMU_GC\n");
	p->pwr = devm_platform_ioremap_resource(pdev, 1);
	if (IS_ERR(p->pwr))
		return dev_err_probe(dev, PTR_ERR(p->pwr), "cannot map the power block\n");

	writel(readl(p->gc) | APMU_GC_HWMODE, p->gc);
	off = !(readl(p->pwr + PWR_STATUS) & PWR_GC);

	p->genpd.name = "gc";
	p->genpd.power_on = pxa988_gc_power_on;
	p->genpd.power_off = pxa988_gc_power_off;
	ret = pm_genpd_init(&p->genpd, NULL, off);
	if (ret)
		return dev_err_probe(dev, ret, "pm_genpd_init failed\n");
	ret = of_genpd_add_provider_simple(dev->of_node, &p->genpd);
	if (ret) {
		pm_genpd_remove(&p->genpd);
		return dev_err_probe(dev, ret, "cannot add the power domain provider\n");
	}
	dev_info(dev, "GPU power island %s (APMU_GC 0x%08x PWR_CTRL 0x%08x PWR_STATUS 0x%08x)\n",
		 off ? "off" : "on", readl(p->gc), readl(p->pwr + PWR_CTRL),
		 readl(p->pwr + PWR_STATUS));
	return 0;
}

static const struct of_device_id pxa988_gc_power_of_match[] = {
	{ .compatible = "marvell,pxa988-gc-power" },
	{ }
};

static struct platform_driver pxa988_gc_power_driver = {
	.driver = {
		.name = "pxa988-gc-power",
		.of_match_table = pxa988_gc_power_of_match,
		.suppress_bind_attrs = true,
	},
	.probe = pxa988_gc_power_probe,
};
builtin_platform_driver(pxa988_gc_power_driver);
