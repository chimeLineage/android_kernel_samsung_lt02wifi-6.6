// SPDX-License-Identifier: GPL-2.0-only
/*
 * Marvell PXA988/PXA986 LPDDR2 frequency, and the voltage of the rail the DDR
 * shares with the cores and the GPU.
 *
 * The DDR is a devfreq device that follows the cores (the passive governor
 * with cpufreq as parent): the vendor 3.4 kernel scales it by its own load
 * counters, this one puts it at the bottom point with the cores at the bottom
 * and at the top with them near the top, and the power HAL's push of the cores
 * on a touch takes the DDR along. The change itself is the "ddr" clock of the
 * PXA988 clock driver (drivers/clk/mmp/clk-of-pxa988.c).
 *
 * With a vdd supply this driver is also the rail, as the vendor's
 * dvfs-pxa988.c: one voltage for the cores, the DDR and the GPU, the highest
 * level any of them needs at its frequency (freqs_cmb_ax), each level in mV
 * from the chip's fused profile (vm_millivolts_986ax_svc, the profile from
 * fuse bits 240-255 as __init_read_droinfo() decodes them). It is the only
 * consumer of the regulator, so no device can pull the voltage down before
 * another has said what it needs: the cores through the cpufreq transition
 * notifier (up before the change, down after), the DDR around its own change,
 * the GPU through its power domain (up before the island turns on, down after
 * it turns off). The hardware DVC is off on this bootloader (PMUM_DVCR 0), so
 * the first BUCK1 level register, the one the regulator writes, is the
 * voltage. The vendor's way, the PMU's DVC levels, is not used: turned on
 * here it hung the SoC at the next frequency change (2026-10-22,
 * lt02/ANDROID10.md).
 *
 * The GPU follows the DDR (pxa988_gpu_follow()): its full rate with the DDR at
 * the top, where the rail already is at its top level for the DDR, and 416
 * MHz, one level down, with the DDR lower.
 *
 * A change on the power I2C takes 1.1 ms idle and 2.2 ms with both cores
 * busy (2026-10-22), and the cores go up and down every few sampling periods
 * of ondemand while the screen moves. So the rail goes up at once and comes
 * down only after rail_down_ms with no consumer needing more: within a
 * burst the changes find it already up.
 */

#include <linux/clk.h>
#include <linux/cpufreq.h>
#include <linux/delay.h>
#include <linux/devfreq.h>
#include <linux/io.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/of_platform.h>
#include <linux/platform_device.h>
#include <linux/pm_domain.h>
#include <linux/pm_opp.h>
#include <linux/regulator/consumer.h>
#include <linux/workqueue.h>

#define VL_NUM		4
/*
 * How long the rail waits with no consumer needing more before it comes down;
 * a parameter so lt02/tools/rail-trace.sh can weigh it on the tablet without a
 * rebuild. Screen on and idle, 60 s each, twice (2026-10-24): at 100 ms the
 * rail spent 8-10% of the time at its top level, 1077 mV on average, with 87-91
 * changes; at 40 ms 3.6%, 1063 mV, 76-78 changes; 20 and 10 ms no lower and
 * more changes. Scrolling and the shade the same at 100 and 40.
 */
static unsigned int rail_down_ms = 40;
module_param(rail_down_ms, uint, 0644);
MODULE_PARM_DESC(rail_down_ms, "ms with no consumer needing more before the rail comes down");

/* BUCK1 steps: volt_to_reg() (dvfs-pxa988.c:239) rounds the table's mV down to them */
#define BUCK1_BASE_UV	600000
#define BUCK1_STEP_UV	12500

/* vm_millivolts_986ax_svc (dvfs-pxa988.c:174), by fused profile 0-8 */
static const int pxa986ax_svc_mv[9][VL_NUM] = {
	{1050, 1138, 1275, 1350},
	{1050, 1100, 1100, 1200},
	{1050, 1100, 1113, 1200},
	{1050, 1100, 1138, 1213},
	{1050, 1100, 1150, 1238},
	{1050, 1100, 1175, 1263},
	{1050, 1100, 1200, 1288},
	{1050, 1138, 1225, 1313},
	{1050, 1138, 1275, 1350},
};

/*
 * freqs_cmb_ax (dvfs-pxa988.c:538): the highest frequency each level allows.
 * The cores above the last entry (the 1248 MHz point) stay at the top level.
 */
static const unsigned long cpu_khz_max[VL_NUM] = {624000, 624000, 1066000, 1205000};
static const unsigned long ddr_hz_max[VL_NUM] = {312000000, 312000000, 312000000, 533000000};
static const unsigned long gpu_hz_max[VL_NUM] = {0, 416000000, 624000000, 624000000};
/* the GPU's rate with the DDR below its top: the vendor's step at VL1, pll1_416 */
#define GPU_LOW_HZ		416000000U

/* fuse block (AXI + 0x1410): main fuse 95-64 at 0x08, block 0 bits 224-255 at 0x10 */
#define FUSE_95_64		0x08
#define FUSE_224_255		0x10
#define APMU_GEU_CLK_ON		BIT(3)
#define APMU_GEU_CLK_ENABLE	0x9

struct pxa988_ddr {
	struct devfreq_dev_profile profile;
	struct devfreq_passive_data passive;
	struct device *dev;
	struct clk *clk;

	/* the rail, with a vdd supply */
	struct regulator *vdd;
	int mv[VL_NUM];
	struct mutex lock;	/* the three states and the regulator */
	unsigned long cpu_khz;
	unsigned long ddr_hz;
	unsigned long gpu_hz;	/* 0 while the GPU island is off */
	unsigned long gpu_rate;
	/* the GPU's ceiling (pxa988_gpu_follow()): NULL without a gpu-mix clock */
	struct clk *gpu_mix;
	unsigned long gpu_high;	/* the core's rate at probe */
	unsigned long gpu_cap;
	int uv;			/* last voltage set */
	struct delayed_work down;
	struct notifier_block cpu_nb;
	struct notifier_block gpu_nb;
	struct device *gpu_dev;
};

static int pxa988_level(unsigned long v, const unsigned long *max, bool zero_any)
{
	int i;

	if (!v && zero_any)
		return 0;
	for (i = 0; i < VL_NUM; i++)
		if (v <= max[i])
			return i;
	return VL_NUM - 1;
}

/* the voltage of level lv, in BUCK1 steps */
static int pxa988_rail_uv(struct pxa988_ddr *d, int lv)
{
	return BUCK1_BASE_UV + (d->mv[lv] * 1000 - BUCK1_BASE_UV) / BUCK1_STEP_UV * BUCK1_STEP_UV;
}

/* the level the three states need now; with the lock held */
static int pxa988_rail_level(struct pxa988_ddr *d)
{
	return max3(pxa988_level(d->cpu_khz, cpu_khz_max, false),
		    pxa988_level(d->ddr_hz, ddr_hz_max, false),
		    pxa988_level(d->gpu_hz, gpu_hz_max, true));
}

/* called with the lock held */
static int pxa988_rail_write(struct pxa988_ddr *d, int uv)
{
	int ret = regulator_set_voltage(d->vdd, uv, d->mv[VL_NUM - 1] * 1000);

	if (ret) {
		dev_err(d->dev, "rail to %d uV (cpu %lu kHz, ddr %lu Hz, gpu %lu Hz) failed: %d\n",
			uv, d->cpu_khz, d->ddr_hz, d->gpu_hz, ret);
		return ret;
	}
	dev_dbg(d->dev, "rail %d -> %d uV\n", d->uv, uv);
	d->uv = uv;
	return 0;
}

/* up at once, down from the delayed work; called with the lock held */
static int pxa988_rail_apply(struct pxa988_ddr *d)
{
	int uv = pxa988_rail_uv(d, pxa988_rail_level(d));

	if (uv > d->uv)
		return pxa988_rail_write(d, uv);
	if (uv < d->uv)
		mod_delayed_work(system_wq, &d->down, msecs_to_jiffies(READ_ONCE(rail_down_ms)));
	return 0;
}

/* down to what the states need once the delay has passed with no need for more */
static void pxa988_rail_down(struct work_struct *work)
{
	struct pxa988_ddr *d = container_of(to_delayed_work(work), struct pxa988_ddr, down);
	int uv;

	mutex_lock(&d->lock);
	uv = pxa988_rail_uv(d, pxa988_rail_level(d));
	if (uv < d->uv)
		pxa988_rail_write(d, uv);
	mutex_unlock(&d->lock);
}

/* the new state of one consumer: up before the change, down after it */
static int pxa988_rail_set(struct pxa988_ddr *d, unsigned long *state, unsigned long v)
{
	int ret;

	mutex_lock(&d->lock);
	*state = v;
	ret = pxa988_rail_apply(d);
	mutex_unlock(&d->lock);
	return ret;
}

static int pxa988_rail_cpu(struct notifier_block *nb, unsigned long event, void *data)
{
	struct pxa988_ddr *d = container_of(nb, struct pxa988_ddr, cpu_nb);
	struct cpufreq_freqs *f = data;

	if ((event == CPUFREQ_PRECHANGE && f->new > f->old) ||
	    (event == CPUFREQ_POSTCHANGE && f->new < f->old))
		return notifier_from_errno(pxa988_rail_set(d, &d->cpu_khz, f->new));
	return NOTIFY_OK;
}

static int pxa988_rail_gpu(struct notifier_block *nb, unsigned long action, void *data)
{
	struct pxa988_ddr *d = container_of(nb, struct pxa988_ddr, gpu_nb);

	if (action == GENPD_NOTIFY_PRE_ON)
		return notifier_from_errno(pxa988_rail_set(d, &d->gpu_hz, d->gpu_rate));
	if (action == GENPD_NOTIFY_OFF)
		return notifier_from_errno(pxa988_rail_set(d, &d->gpu_hz, 0));
	return NOTIFY_OK;
}

/*
 * The GPU follows the DDR. What it draws here is bound by memory: with the DDR
 * at 533 MHz its core at 416 MHz costs 4% on the shade composition and 28% on a
 * plain frame (tools/hwbench, 2026-10-24), and the rail is already at its top
 * for the DDR at 533, so there the GPU keeps its full rate at no cost. With the
 * DDR lower it gets GPU_LOW_HZ, the vendor's step one level down (VL1), and the
 * rail can stay down while the GPU works. The ceiling goes on the core's mix,
 * the clock etnaviv's rate request reaches: before a higher rate the GPU's
 * level goes up, after a lower rate it comes down. Going up, the rate is asked
 * again: lowering the ceiling stored the clamped rate as the mix's request
 * (clk_set_rate_range()), so it would not come back by itself; etnaviv puts
 * its thermal rate back at the GPU's next resume.
 */
static int pxa988_gpu_follow(struct pxa988_ddr *d, unsigned long ddr_hz)
{
	unsigned long want;
	int ret;

	if (!d->gpu_mix)
		return 0;
	want = ddr_hz >= ddr_hz_max[VL_NUM - 1] ? d->gpu_high : GPU_LOW_HZ;
	if (want == d->gpu_cap)
		return 0;
	if (want > d->gpu_cap) {
		mutex_lock(&d->lock);
		d->gpu_rate = want;
		if (d->gpu_hz)
			d->gpu_hz = want;
		ret = pxa988_rail_apply(d);
		mutex_unlock(&d->lock);
		if (!ret)
			ret = clk_set_max_rate(d->gpu_mix, want);
		if (!ret)
			ret = clk_set_rate(d->gpu_mix, want);
	} else {
		ret = clk_set_max_rate(d->gpu_mix, want);
		if (!ret) {
			mutex_lock(&d->lock);
			d->gpu_rate = want;
			if (d->gpu_hz)
				d->gpu_hz = want;
			ret = pxa988_rail_apply(d);
			mutex_unlock(&d->lock);
		}
	}
	if (ret) {
		dev_err(d->dev, "GPU ceiling %lu -> %lu Hz (DDR %lu Hz) failed: %d\n",
			d->gpu_cap, want, ddr_hz, ret);
		return ret;
	}
	d->gpu_cap = want;
	return 0;
}

static int pxa988_ddr_target(struct device *dev, unsigned long *freq, u32 flags)
{
	struct pxa988_ddr *d = dev_get_drvdata(dev);
	struct dev_pm_opp *opp;
	unsigned long old;
	int ret;

	opp = devfreq_recommended_opp(dev, freq, flags);
	if (IS_ERR(opp))
		return PTR_ERR(opp);
	dev_pm_opp_put(opp);
	if (!d->vdd)
		return dev_pm_opp_set_rate(dev, *freq);

	old = clk_get_rate(d->clk);
	if (*freq > old)
		ret = pxa988_rail_set(d, &d->ddr_hz, *freq);
	else
		ret = pxa988_gpu_follow(d, *freq);
	if (ret)
		return ret;
	ret = dev_pm_opp_set_rate(dev, *freq);
	if (ret) {
		pxa988_rail_set(d, &d->ddr_hz, clk_get_rate(d->clk));
		pxa988_gpu_follow(d, clk_get_rate(d->clk));
		return ret;
	}
	if (*freq < old)
		ret = pxa988_rail_set(d, &d->ddr_hz, *freq);
	else
		ret = pxa988_gpu_follow(d, *freq);
	return ret;
}

static int pxa988_ddr_get_cur_freq(struct device *dev, unsigned long *freq)
{
	struct pxa988_ddr *d = dev_get_drvdata(dev);

	*freq = clk_get_rate(d->clk);
	return 0;
}

/* convert_FusesToProfile() (acpuclock-pxa988.c:2206): n pairs of ones is profile n */
static int pxa988_fused_profile(u32 fuses)
{
	u32 ones = 3;
	int i, profile = 0;

	for (i = 0; i < 9; i++) {
		ones |= 3 << (i * 2);
		if (ones == fuses)
			profile = i + 1;
	}
	return profile;
}

static int pxa988_rail_init(struct pxa988_ddr *d, struct platform_device *pdev)
{
	struct device *dev = d->dev;
	struct cpufreq_policy *policy;
	struct device_node *np;
	struct platform_device *gpu;
	void __iomem *fuse, *geu;
	struct clk *gpu_clk;
	u32 f95_64, f224_255, g;
	int profile, svc, ret, i;

	/* the cores' frequency has to be known before any voltage is set */
	policy = cpufreq_cpu_get(0);
	if (!policy)
		return -EPROBE_DEFER;
	cpufreq_cpu_put(policy);

	fuse = devm_platform_ioremap_resource(pdev, 1);
	if (IS_ERR(fuse))
		return dev_err_probe(dev, PTR_ERR(fuse), "no fuse block\n");
	geu = devm_platform_ioremap_resource(pdev, 2);
	if (IS_ERR(geu))
		return dev_err_probe(dev, PTR_ERR(geu), "no APMU_GEU\n");

	/* __init_read_droinfo(): the fuses read with the GEU clock on */
	g = readl(geu);
	if (!(g & APMU_GEU_CLK_ON)) {
		writel(g | APMU_GEU_CLK_ENABLE, geu);
		udelay(10);
	}
	f95_64 = readl(fuse + FUSE_95_64);
	f224_255 = readl(fuse + FUSE_224_255);
	writel(g, geu);
	svc = ((f224_255 >> 14) & 3) == 3;
	profile = pxa988_fused_profile(f224_255 >> 16);
	if (!svc)
		return dev_err_probe(dev, -EINVAL,
				     "fuses 0x%08x: not an SVC part, no voltage table for it\n", f224_255);
	for (i = 0; i < VL_NUM; i++)
		d->mv[i] = pxa986ax_svc_mv[profile][i];

	/* the GPU: its core clock picks its level, its power domain says when */
	np = of_parse_phandle(dev->of_node, "marvell,gpu", 0);
	if (!np)
		return dev_err_probe(dev, -EINVAL, "no marvell,gpu\n");
	gpu = of_find_device_by_node(np);
	gpu_clk = of_clk_get_by_name(np, "core");
	of_node_put(np);
	if (!gpu)
		return -EPROBE_DEFER;
	d->gpu_dev = &gpu->dev;
	if (IS_ERR(gpu_clk)) {
		put_device(d->gpu_dev);
		return dev_err_probe(dev, PTR_ERR(gpu_clk), "no GPU core clock\n");
	}
	d->gpu_rate = clk_get_rate(gpu_clk);
	clk_put(gpu_clk);
	d->gpu_high = d->gpu_rate;
	d->gpu_cap = d->gpu_rate;
	if (d->gpu_mix && d->gpu_high <= GPU_LOW_HZ) {
		dev_info(dev, "GPU at %lu Hz, not above %u: no ceiling to follow the DDR\n",
			 d->gpu_high, GPU_LOW_HZ);
		d->gpu_mix = NULL;
	}

	/*
	 * The notifiers first, then the state: a change that lands in between
	 * has already put its value, and the higher of the two is kept, so a
	 * race can only leave the rail above what is needed until the next
	 * change. The GPU counts as on until its island says off.
	 */
	mutex_lock(&d->lock);
	d->gpu_hz = d->gpu_rate;
	d->uv = regulator_get_voltage(d->vdd);
	mutex_unlock(&d->lock);
	INIT_DELAYED_WORK(&d->down, pxa988_rail_down);
	d->gpu_nb.notifier_call = pxa988_rail_gpu;
	ret = dev_pm_genpd_add_notifier(d->gpu_dev, &d->gpu_nb);
	if (ret) {
		put_device(d->gpu_dev);
		/* the GPU is not in its domain until etnaviv probes it */
		return ret == -ENODEV ? -EPROBE_DEFER : dev_err_probe(dev, ret, "no GPU power notifier\n");
	}
	d->cpu_nb.notifier_call = pxa988_rail_cpu;
	ret = cpufreq_register_notifier(&d->cpu_nb, CPUFREQ_TRANSITION_NOTIFIER);
	if (ret)
		goto err_gpu;

	mutex_lock(&d->lock);
	d->cpu_khz = max(d->cpu_khz, (unsigned long)cpufreq_quick_get(0));
	d->ddr_hz = clk_get_rate(d->clk);
	ret = pxa988_rail_apply(d);
	mutex_unlock(&d->lock);
	if (ret)
		goto err_cpu;
	dev_info(dev, "rail: fused profile %d (fuses 0x%08x 0x%08x), %d/%d/%d/%d mV, now %d uV\n",
		 profile, f95_64, f224_255, d->mv[0], d->mv[1], d->mv[2], d->mv[3], d->uv);
	return 0;

err_cpu:
	cpufreq_unregister_notifier(&d->cpu_nb, CPUFREQ_TRANSITION_NOTIFIER);
err_gpu:
	dev_pm_genpd_remove_notifier(d->gpu_dev);
	cancel_delayed_work_sync(&d->down);
	put_device(d->gpu_dev);
	return ret;
}

/* with no notifier left, only the top voltage fits whatever the cores and the GPU do */
static void pxa988_rail_exit(void *data)
{
	struct pxa988_ddr *d = data;

	cpufreq_unregister_notifier(&d->cpu_nb, CPUFREQ_TRANSITION_NOTIFIER);
	dev_pm_genpd_remove_notifier(d->gpu_dev);
	put_device(d->gpu_dev);
	cancel_delayed_work_sync(&d->down);
	mutex_lock(&d->lock);
	if (d->uv < pxa988_rail_uv(d, VL_NUM - 1))
		pxa988_rail_write(d, pxa988_rail_uv(d, VL_NUM - 1));
	mutex_unlock(&d->lock);
}

static int pxa988_ddr_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct pxa988_ddr *d;
	struct devfreq *df;
	int ret;

	d = devm_kzalloc(dev, sizeof(*d), GFP_KERNEL);
	if (!d)
		return -ENOMEM;
	d->dev = dev;
	mutex_init(&d->lock);
	d->clk = devm_clk_get(dev, NULL);
	if (IS_ERR(d->clk))
		return dev_err_probe(dev, PTR_ERR(d->clk), "no clock\n");
	d->gpu_mix = devm_clk_get_optional(dev, "gpu-mix");
	if (IS_ERR(d->gpu_mix))
		return dev_err_probe(dev, PTR_ERR(d->gpu_mix), "no gpu-mix clock\n");
	platform_set_drvdata(pdev, d);

	ret = devm_pm_opp_of_add_table(dev);
	if (ret)
		return dev_err_probe(dev, ret, "no OPP table\n");

	if (of_property_present(dev->of_node, "vdd-supply")) {
		d->vdd = devm_regulator_get(dev, "vdd");
		if (IS_ERR(d->vdd))
			return dev_err_probe(dev, PTR_ERR(d->vdd), "no vdd supply\n");
		ret = pxa988_rail_init(d, pdev);
		if (ret)
			return ret;
		ret = devm_add_action_or_reset(dev, pxa988_rail_exit, d);
		if (ret)
			return ret;
	}

	d->profile.target = pxa988_ddr_target;
	d->profile.get_cur_freq = pxa988_ddr_get_cur_freq;
	d->profile.initial_freq = clk_get_rate(d->clk);
	d->passive.parent_type = CPUFREQ_PARENT_DEV;
	df = devm_devfreq_add_device(dev, &d->profile, DEVFREQ_GOV_PASSIVE, &d->passive);
	if (IS_ERR(df))
		return dev_err_probe(dev, PTR_ERR(df), "no devfreq device\n");
	dev_info(dev, "DDR at %lu MHz, following the cores\n", d->profile.initial_freq / 1000000);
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

MODULE_DESCRIPTION("Marvell PXA988 DDR frequency and rail voltage");
MODULE_LICENSE("GPL");
