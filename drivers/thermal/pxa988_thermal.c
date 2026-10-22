// SPDX-License-Identifier: GPL-2.0-only
/*
 * Marvell PXA988/PXA986 thermal sensor
 *
 * From the vendor 3.4 kernel of the SM-T210 (drivers/thermal/pxa988_thermal.c,
 * the A0 path): the sensor measures by itself every 2 s and gives a 4-bit
 * Gray code, 80 C plus 2.5 C a step, so 80 to 117.5 C; below 80 it reads 80.
 * That is the range the vendor's trips live in (85, 95, 105 and 110 C). The
 * vendor took the readings from the data ready interrupt; here the thermal
 * core polls them, and the zone, its trips and its cooling devices come from
 * the device tree.
 *
 * The vendor resets the block on two readings it calls a silicon bug
 * (EMEI-251): 110 C or more on the very first read, and a step of more than
 * 20 C from the last one, both false highs after a reset or a clock off. A
 * false 110 C would shut the tablet down through the critical trip, so such
 * a reading is held back: the last good value stays until the same reading
 * comes three times in a row, and each held reading says so.
 */

#include <linux/bitfield.h>
#include <linux/clk.h>
#include <linux/io.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/thermal.h>

#define TS_CTRL			0x20
#define TS_READ			0x24
#define TS_CLR			0x28
#define TS_THD			0x2c
#define TS_DUR			0x30

#define TS_CTRL_HW_AUTO		BIT(29)	/* measure every TS_DUR */
#define TS_CTRL_OVER_RANGE_RST	BIT(28)	/* the block resets the chip past 117.5 C */
#define TS_CTRL_RST_N		BIT(2)	/* out of reset */
#define TS_CTRL_LOW_RANGE	BIT(1)	/* left clear: the 80-117.5 C range */
#define TS_CTRL_CHOP_EN		BIT(0)

#define TS_READ_RST_FLAG	BIT(12)	/* the last chip reset came from this block */
#define TS_READ_ON		BIT(4)	/* the data is a measurement */
#define TS_READ_DATA		GENMASK(3, 0)

#define TS_CLR_RST_FLAG		BIT(0)

#define TS_DUR_2S		(32000 * 2)	/* 32 kHz ticks */
#define TS_THD_85C		0x2		/* Gray code of the warning step */

#define BASE_MC			80000
#define STEP_MC			2500
#define JUMP_MC			20000
#define CONFIRMS		3

struct pxa988_thermal {
	struct device *dev;
	void __iomem *base;
	int last;		/* last accepted reading, millicelsius; 0 before the first */
	int held;		/* reading held back, and how many times in a row */
	int held_count;
};

/* 4-bit Gray code to binary, as the vendor's gray_decode() */
static unsigned int pxa988_gray_decode(unsigned int gray)
{
	unsigned int bin = gray;

	bin ^= bin >> 2;
	bin ^= bin >> 1;
	return bin & 0xf;
}

static int pxa988_thermal_get_temp(struct thermal_zone_device *tz, int *temp)
{
	struct pxa988_thermal *th = thermal_zone_device_priv(tz);
	u32 v = readl_relaxed(th->base + TS_READ);
	int t;

	if (!(v & TS_READ_ON))
		return th->last ? (*temp = th->last, 0) : -EAGAIN;
	t = BASE_MC + pxa988_gray_decode(FIELD_GET(TS_READ_DATA, v)) * STEP_MC;

	if ((!th->last && t >= 110000) || (th->last && abs(t - th->last) > JUMP_MC)) {
		th->held_count = (t == th->held) ? th->held_count + 1 : 1;
		th->held = t;
		if (th->held_count < CONFIRMS) {
			dev_warn_ratelimited(th->dev, "reading %d mC held back (%d of %d), last %d mC\n",
					     t, th->held_count, CONFIRMS, th->last);
			if (!th->last)
				return -EAGAIN;
			*temp = th->last;
			return 0;
		}
	}
	th->held_count = 0;
	th->last = t;
	*temp = t;
	return 0;
}

static const struct thermal_zone_device_ops pxa988_thermal_ops = {
	.get_temp = pxa988_thermal_get_temp,
};

static int pxa988_thermal_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct thermal_zone_device *tz;
	struct pxa988_thermal *th;
	struct clk *clk;
	u32 v;

	th = devm_kzalloc(dev, sizeof(*th), GFP_KERNEL);
	if (!th)
		return -ENOMEM;
	th->dev = dev;
	th->base = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(th->base))
		return PTR_ERR(th->base);
	clk = devm_clk_get_enabled(dev, NULL);
	if (IS_ERR(clk))
		return dev_err_probe(dev, PTR_ERR(clk), "no clock\n");

	v = readl_relaxed(th->base + TS_READ);
	if (v & TS_READ_RST_FLAG) {
		dev_crit(dev, "the last reset came from the thermal sensor (TS_READ 0x%08x)\n", v);
		writel_relaxed(readl_relaxed(th->base + TS_CLR) | TS_CLR_RST_FLAG, th->base + TS_CLR);
	}

	/* the vendor's A0 setup, without its interrupts: the core polls */
	writel_relaxed(TS_DUR_2S, th->base + TS_DUR);
	writel_relaxed(TS_THD_85C, th->base + TS_THD);
	v = readl_relaxed(th->base + TS_CTRL);
	v &= ~TS_CTRL_LOW_RANGE;
	v |= TS_CTRL_CHOP_EN | TS_CTRL_OVER_RANGE_RST | TS_CTRL_HW_AUTO;
	writel_relaxed(v, th->base + TS_CTRL);
	writel(v | TS_CTRL_RST_N, th->base + TS_CTRL);

	tz = devm_thermal_of_zone_register(dev, 0, th, &pxa988_thermal_ops);
	if (IS_ERR(tz))
		return dev_err_probe(dev, PTR_ERR(tz), "no thermal zone\n");
	return 0;
}

static const struct of_device_id pxa988_thermal_of_match[] = {
	{ .compatible = "marvell,pxa988-thermal" },
	{ }
};
MODULE_DEVICE_TABLE(of, pxa988_thermal_of_match);

static struct platform_driver pxa988_thermal_driver = {
	.probe = pxa988_thermal_probe,
	.driver = {
		.name = "pxa988-thermal",
		.of_match_table = pxa988_thermal_of_match,
	},
};
module_platform_driver(pxa988_thermal_driver);

MODULE_DESCRIPTION("Marvell PXA988 thermal sensor");
MODULE_LICENSE("GPL");
