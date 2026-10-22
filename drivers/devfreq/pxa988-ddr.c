// SPDX-License-Identifier: GPL-2.0-only
/*
 * Marvell PXA988/PXA986 LPDDR2 frequency, as a devfreq device that follows
 * the cores (the passive governor with cpufreq as parent).
 *
 * The vendor 3.4 kernel scales the DDR by its own load counters
 * (devfreq-ddr); this one moves it with the cores instead: the interpolation
 * of the passive governor puts it at the bottom point with the cores at the
 * bottom and at the top with them near the top, and the power HAL's push of
 * the cores on a touch takes the DDR along. The frequency change itself is the
 * "ddr" clock of the PXA988 clock driver (drivers/clk/mmp/clk-of-pxa988.c).
 * With a "vdd" supply the OPP table carries the voltage each point needs on
 * the rail it shares with the cores and the GPU, and the OPP core raises it
 * before going up and lowers it after going down.
 */

#include <linux/clk.h>
#include <linux/devfreq.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/pm_opp.h>

struct pxa988_ddr {
	struct devfreq_dev_profile profile;
	struct devfreq_passive_data passive;
	struct clk *clk;
};

static int pxa988_ddr_target(struct device *dev, unsigned long *freq, u32 flags)
{
	struct dev_pm_opp *opp;

	opp = devfreq_recommended_opp(dev, freq, flags);
	if (IS_ERR(opp))
		return PTR_ERR(opp);
	dev_pm_opp_put(opp);
	return dev_pm_opp_set_rate(dev, *freq);
}

static int pxa988_ddr_get_cur_freq(struct device *dev, unsigned long *freq)
{
	struct pxa988_ddr *ddr = dev_get_drvdata(dev);

	*freq = clk_get_rate(ddr->clk);
	return 0;
}

static int pxa988_ddr_probe(struct platform_device *pdev)
{
	static const char * const supplies[] = { "vdd", NULL };
	struct device *dev = &pdev->dev;
	struct pxa988_ddr *ddr;
	struct devfreq *df;
	int ret;

	ddr = devm_kzalloc(dev, sizeof(*ddr), GFP_KERNEL);
	if (!ddr)
		return -ENOMEM;
	ddr->clk = devm_clk_get(dev, NULL);
	if (IS_ERR(ddr->clk))
		return dev_err_probe(dev, PTR_ERR(ddr->clk), "no clock\n");
	platform_set_drvdata(pdev, ddr);

	if (of_property_present(dev->of_node, "vdd-supply")) {
		ret = devm_pm_opp_set_regulators(dev, supplies);
		if (ret)
			return dev_err_probe(dev, ret, "no vdd supply\n");
	}
	ret = devm_pm_opp_of_add_table(dev);
	if (ret)
		return dev_err_probe(dev, ret, "no OPP table\n");

	ddr->profile.target = pxa988_ddr_target;
	ddr->profile.get_cur_freq = pxa988_ddr_get_cur_freq;
	ddr->profile.initial_freq = clk_get_rate(ddr->clk);
	ddr->passive.parent_type = CPUFREQ_PARENT_DEV;
	df = devm_devfreq_add_device(dev, &ddr->profile, DEVFREQ_GOV_PASSIVE, &ddr->passive);
	if (IS_ERR(df))
		return dev_err_probe(dev, PTR_ERR(df), "no devfreq device\n");
	dev_info(dev, "DDR at %lu MHz, following the cores\n", ddr->profile.initial_freq / 1000000);
	return 0;
}

static const struct of_device_id pxa988_ddr_of_match[] = {
	{ .compatible = "marvell,pxa988-ddr" },
	{ }
};
MODULE_DEVICE_TABLE(of, pxa988_ddr_of_match);

static struct platform_driver pxa988_ddr_driver = {
	.probe = pxa988_ddr_probe,
	.driver = {
		.name = "pxa988-ddr",
		.of_match_table = pxa988_ddr_of_match,
	},
};
module_platform_driver(pxa988_ddr_driver);

MODULE_DESCRIPTION("Marvell PXA988 DDR frequency");
MODULE_LICENSE("GPL");
