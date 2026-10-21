// SPDX-License-Identifier: GPL-2.0-only
/*
 * SM-T210 (lt02wifi) boot guard: a boot that does not finish lands in TWRP.
 *
 * The vendor 3.4 "reboot recovery" leaves three markers for the Samsung
 * bootloader ("Sbl(1.0.0)"), and this sets the same three:
 *  - bit 0 of register 0xEF of the 88PM800 PMIC (its reboot notifier,
 *    arch/arm/mach-mmp/board-lt02.c:3008);
 *  - the boot reason in register 0xEA, PM800_USER_DATA3: 0x20, "boot by full
 *    reset", for "recovery", 0x80, "intended reset", for any other restart
 *    (Samsung's kernel_restart(), kernel/sys.c:429; include/linux/mfd/88pm80x.h:285);
 *  - "reco" in the RTC backup register RTC_BR0 (do_wdt_reset(), reset.c:352).
 * Tested on the tablet, 2026-10-20: "reco" alone booted Android on 3.4; 0xEF
 * bit 0 with "reco" booted the kernel again on 6.6 (stage D5), and on 3.4 a
 * panic, which restarts without kernel_restart() and so without 0xEA, booted
 * Android with both.
 *
 * All three are armed at probe, so a reset after that (a panic with panic=N, the
 * watchdog) boots TWRP; a long press of the power key is a cold boot, which
 * the bootloader treats as a normal one. Userspace disarms them once the boot
 * is good through /sys/module/lt02_bootguard/parameters/armed, the interface
 * the tablet's Lineage 17.1 userspace already uses on the vendor kernel, which
 * puts 0xEA and RTC_BR0 back as they were. Until then a restart, whatever its
 * command, is an unfinished boot and keeps the three armed: otherwise a
 * userspace that reboots by itself would boot again and again, each boot with
 * a fresh deadline, and never reach TWRP. Once disarmed, a reboot keeps the
 * vendor semantics: "recovery" and "bootloader" arm the three, a restart
 * disarms them with 0xEA at "intended reset", a power off puts them back, and
 * bit 1 of 0xEF (the vendor's "charger server" flag) is set on every reboot
 * that is not a power off. The RTC_BR0 address comes from the samsung,rtc-br0
 * property.
 *
 * The bootloader leaves the RTC's APB clock off (APBC_RTC 0x2, dumped by stage
 * D4), and RTC_BR0 then reads 0 whatever is written: the guard enables the
 * clock of its node (the RTC clock of drivers/clk/mmp/clk-of-pxa988.c, 0x83
 * as on 3.4) and keeps it on.
 *
 * With lt02_bootguard.deadline=<s> on the command line the guard also gives the
 * boot a deadline: it starts the CP_TIMERS2 watchdog, the one the restart uses,
 * and only disarming (armed=0, which the 17.1 userspace writes once the boot
 * completes) stops it. A boot that hangs without a panic, which nothing else
 * would catch, resets into TWRP. The watchdog counts 256 ticks a second once
 * MPMU_APRR WDTR releases it (read on TWRP, 2026-10-20) and matches on 16 bits,
 * at most 255 s, while a full Android boot takes about 5 min (15.1 build 4). So
 * the watchdog runs a 60 s window that a timer clears every 20 s until the
 * deadline is a window away, then matches on the time left: the reset comes at
 * the deadline, or within 60 s of a hang that stops the timer interrupt.
 * Registers from the samsung,watchdog property: the CP_TIMERS2 and MPMU bases.
 *
 * lt02_bootguard.hold=1 refuses the disarm, for test runs: the deadline then
 * runs to its end after the boot completed too, so a hang at any point of the
 * run still lands in TWRP and the run measures the whole deadline.
 *
 * This binds the PMIC base page (0x30 on the power I2C bus) by itself until
 * the 88pm800 MFD driver runs on this board; then it moves to its regmap.
 */

#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/err.h>
#include <linux/i2c.h>
#include <linux/io.h>
#include <linux/module.h>
#include <linux/moduleparam.h>
#include <linux/mutex.h>
#include <linux/notifier.h>
#include <linux/of.h>
#include <linux/reboot.h>
#include <linux/string.h>

#define PM800_POWER_PAGE	0x31	/* the power page, next to the base page */
#define PM800_BUCK1_VL0		0x3c	/* four BUCK1 levels, vendor dvfs-pxa988.c:236 */
#define PM800_RECOVERY_REG	0xef
#define PM800_RECOVERY		BIT(0)
#define PM800_CHARGER_SERVER	BIT(1)
#define PM800_USER_DATA3	0xea	/* the boot reason, kernel/sys.c:408 */
#define PM800_BOOT_FULL_RESET	0x20	/* "recovery", 88pm80x.h:285 */
#define PM800_BOOT_INTENDED	0x80	/* any other restart, 88pm80x.h:287 */
/* "reco" as the vendor packs the first four bytes of "recovery" (reset.c:353) */
#define RTC_BR0_RECOVERY	0x7265636f

/* The watchdog: vendor cp_load/watchdog.h, regs-mpmu.h:50, reset.c:345-380 */
#define TMR_WMER		0x64	/* bit 0 counts, bit 1 resets on match */
#define TMR_WMR			0x68
#define TMR_WSR			0x70
#define TMR_WCR			0x98	/* writing 1 clears the counter */
#define TMR_WFAR		0x9c
#define TMR_WSAR		0xa0
#define WDT_COUNT		BIT(0)
#define WDT_RESET		BIT(1)
#define WDT_HZ			256
#define WDT_WINDOW		60	/* s, under the 255 s the match can count */
#define WDT_KICK		20	/* s between clears, a third of the window */
#define DEADLINE_MAX		3600
#define MPMU_WDTPCR		0x200
#define MPMU_APRR		0x1020
#define MPMU_APRR_WDTR		BIT(4)

static unsigned int deadline;
module_param(deadline, uint, 0444);
MODULE_PARM_DESC(deadline, "seconds (1-3600) the boot gets before the watchdog resets into the recovery; 0: none");
static bool hold;
module_param(hold, bool, 0444);
MODULE_PARM_DESC(hold, "1: refuse the disarm, the deadline runs to its end (test runs)");
static void __iomem *wdt, *mpmu;
static bool deadline_running;		/* under bootguard_lock */
static unsigned long deadline_end;	/* jiffies */
static struct timer_list deadline_timer;

static struct i2c_client *bootguard_client;
static void __iomem *rtc_br0;
static u32 rtc_br0_saved;	/* RTC_BR0 before arming, put back on disarm */
static u8 reason_saved;		/* 0xEA before arming, put back on disarm */
static DEFINE_MUTEX(bootguard_lock);
static int bootguard_armed;

/*
 * RTC_BR0 to val. A write does not read back at once (a single write and read
 * failed on 6.6, stage D4); the vendor writes until it does (reset.c:358),
 * here for up to 100 ms.
 */
static int bootguard_rtc(u32 val)
{
	int i;

	for (i = 0; i < 1000; i++) {
		writel(val, rtc_br0);
		udelay(100);
		if (readl(rtc_br0) == val)
			return 0;
	}
	pr_err("lt02_bootguard: RTC_BR0 reads 0x%08x after writing 0x%08x for 100 ms\n",
	       readl(rtc_br0), val);
	return -EIO;
}

static int bootguard_update(u8 clear, u8 set)
{
	int val, ret;

	val = i2c_smbus_read_byte_data(bootguard_client, PM800_RECOVERY_REG);
	if (val < 0)
		return val;
	ret = i2c_smbus_write_byte_data(bootguard_client, PM800_RECOVERY_REG,
					(val & ~clear) | set);
	if (ret)
		return ret;
	val = i2c_smbus_read_byte_data(bootguard_client, PM800_RECOVERY_REG);
	if (val < 0)
		return val;
	if ((val & (clear | set)) != set)
		return -EIO;
	return val;
}

/* PMIC register reg to val, read back */
static int bootguard_write(u8 reg, u8 val)
{
	int ret;

	ret = i2c_smbus_write_byte_data(bootguard_client, reg, val);
	if (ret)
		return ret;
	ret = i2c_smbus_read_byte_data(bootguard_client, reg);
	if (ret < 0)
		return ret;
	return ret == val ? 0 : -EIO;
}

/*
 * With the lock held: the three markers on, or off. ef_extra is set in 0xEF
 * either way; off writes reason_off to 0xEA (-1: the value saved when arming)
 * and puts RTC_BR0 back. Returns 0xEF after the update, or a negative error.
 */
static int bootguard_markers(bool on, u8 ef_extra, int reason_off)
{
	int ef, ret;

	if (on && !bootguard_armed) {
		ret = i2c_smbus_read_byte_data(bootguard_client, PM800_USER_DATA3);
		if (ret < 0)
			return ret;
		reason_saved = ret;
		rtc_br0_saved = readl(rtc_br0);
	}
	ef = bootguard_update(on ? 0 : PM800_RECOVERY, (on ? PM800_RECOVERY : 0) | ef_extra);
	if (ef < 0)
		return ef;
	ret = bootguard_write(PM800_USER_DATA3, on ? PM800_BOOT_FULL_RESET :
			      reason_off < 0 ? reason_saved : reason_off);
	if (ret)
		return ret;
	ret = bootguard_rtc(on ? RTC_BR0_RECOVERY : rtc_br0_saved);
	if (ret)
		return ret;
	bootguard_armed = on;
	return ef;
}

/* The three markers as they are now, for the log */
static void bootguard_report(const char *what)
{
	pr_info("lt02_bootguard: %s (PMIC 0xEF=0x%02x 0xEA=0x%02x, RTC_BR0=0x%08x)\n", what,
		i2c_smbus_read_byte_data(bootguard_client, PM800_RECOVERY_REG),
		i2c_smbus_read_byte_data(bootguard_client, PM800_USER_DATA3), readl(rtc_br0));
}

/* Every watchdog register write takes the two-word key first */
static void bootguard_wdt_write(u32 off, u32 val)
{
	writel(0xbaba, wdt + TMR_WFAR);
	writel(0xeb10, wdt + TMR_WSAR);
	writel(val, wdt + off);
}

/*
 * Clears the counter while the deadline is more than a window away; then
 * matches on the time left and stops, so the reset lands on the deadline.
 */
static void bootguard_deadline_tick(struct timer_list *t)
{
	long left = (long)(deadline_end - jiffies);

	bootguard_wdt_write(TMR_WCR, 1);
	if (left > WDT_WINDOW * HZ) {
		/*
		 * A dated line in the log ramoops leaves for TWRP: a hang between
		 * two of them is placed to 20 s even when nothing else logs
		 */
		pr_info("lt02_bootguard: alive, %ld s to the deadline\n", left / HZ);
		mod_timer(&deadline_timer, jiffies + WDT_KICK * HZ);
		return;
	}
	left = max(left, (long)HZ);
	bootguard_wdt_write(TMR_WMR, left * WDT_HZ / HZ);
	pr_info("lt02_bootguard: boot deadline: %ld s left, the watchdog resets then unless the boot disarms\n",
		left / HZ);
}

/* Maps the watchdog before arming, so a missing property fails the probe clean */
static int bootguard_deadline_map(struct device *dev)
{
	u32 regs[2];
	int ret;

	if (deadline > DEADLINE_MAX)
		return dev_err_probe(dev, -EINVAL, "deadline %u s over the %u s allowed\n",
				     deadline, DEADLINE_MAX);
	ret = of_property_read_u32_array(dev->of_node, "samsung,watchdog", regs, 2);
	if (ret)
		return dev_err_probe(dev, ret, "deadline asked, no samsung,watchdog property\n");
	wdt = devm_ioremap(dev, regs[0], 0x100);
	if (!wdt)
		return dev_err_probe(dev, -ENOMEM, "cannot map the watchdog at 0x%08x\n", regs[0]);
	mpmu = devm_ioremap(dev, regs[1], 0x2000);
	if (!mpmu)
		return dev_err_probe(dev, -ENOMEM, "cannot map the MPMU at 0x%08x\n", regs[1]);
	return 0;
}

/* The sequence of the vendor do_wdt_reset() with a long match */
static void bootguard_deadline_start(void)
{
	mutex_lock(&bootguard_lock);
	deadline_end = jiffies + deadline * HZ;
	writel(0x7, mpmu + MPMU_WDTPCR);	/* reset and enable its clock */
	readl(mpmu + MPMU_WDTPCR);
	writel(0x3, mpmu + MPMU_WDTPCR);
	readl(mpmu + MPMU_WDTPCR);
	writel(readl(mpmu + MPMU_APRR) | MPMU_APRR_WDTR, mpmu + MPMU_APRR);
	bootguard_wdt_write(TMR_WMER, 0);
	bootguard_wdt_write(TMR_WMR, min(deadline, WDT_WINDOW) * WDT_HZ);
	bootguard_wdt_write(TMR_WSR, 0);
	bootguard_wdt_write(TMR_WCR, 1);
	bootguard_wdt_write(TMR_WMER, WDT_COUNT | WDT_RESET);
	deadline_running = true;
	if (deadline > WDT_WINDOW)
		mod_timer(&deadline_timer, jiffies + WDT_KICK * HZ);
	mutex_unlock(&bootguard_lock);
	pr_info("lt02_bootguard: boot deadline %u s: the watchdog resets into the recovery unless the boot disarms\n",
		deadline);
}

/* With the lock held */
static void bootguard_deadline_stop(void)
{
	if (!deadline_running)
		return;
	timer_shutdown_sync(&deadline_timer);
	bootguard_wdt_write(TMR_WMER, 0);
	deadline_running = false;
	pr_info("lt02_bootguard: boot deadline stopped %u s after it started\n",
		deadline - (unsigned int)(max((long)(deadline_end - jiffies), 0L) / HZ));
}

static int bootguard_set(int on)
{
	int val;

	if (!bootguard_client)
		return -ENODEV;
	mutex_lock(&bootguard_lock);
	val = bootguard_markers(on, 0, -1);
	if (val >= 0)
		bootguard_report(on ? "armed" : "disarmed");
	if (val >= 0 && !on)
		bootguard_deadline_stop();
	mutex_unlock(&bootguard_lock);
	if (val < 0) {
		pr_err("lt02_bootguard: %s failed: %d\n", on ? "arming" : "disarming", val);
		return val;
	}
	return 0;
}

static int armed_set(const char *buf, const struct kernel_param *kp)
{
	int on, ret;

	ret = kstrtoint(buf, 0, &on);
	if (ret)
		return ret;
	if (on != 0 && on != 1)
		return -EINVAL;
	if (!on && hold) {
		pr_info("lt02_bootguard: disarm refused: lt02_bootguard.hold=1 keeps the guard and its deadline\n");
		return -EPERM;
	}
	return bootguard_set(on);
}

static int armed_get(char *buf, const struct kernel_param *kp)
{
	return sysfs_emit(buf, "%d\n", bootguard_armed);
}

static const struct kernel_param_ops armed_ops = {
	.set = armed_set,
	.get = armed_get,
};
module_param_cb(armed, &armed_ops, NULL, 0644);
MODULE_PARM_DESC(armed, "1: the next reset boots the recovery partition");

static int bootguard_reboot(struct notifier_block *nb, unsigned long code, void *data)
{
	const char *cmd = data;
	bool recovery = cmd && (!strcmp(cmd, "recovery") || !strcmp(cmd, "bootloader"));
	bool unfinished;
	char what[80];
	int val;

	mutex_lock(&bootguard_lock);
	unfinished = bootguard_armed && code == SYS_RESTART && !recovery;
	val = bootguard_markers(recovery || unfinished,
				code != SYS_POWER_OFF ? PM800_CHARGER_SERVER : 0,
				code == SYS_RESTART ? PM800_BOOT_INTENDED : -1);
	if (val >= 0) {
		snprintf(what, sizeof(what), "reboot (%s)%s", cmd ? cmd : "",
			 unfinished ? " before the boot completed: to the recovery" : "");
		bootguard_report(what);
	}
	mutex_unlock(&bootguard_lock);
	if (val < 0)
		pr_err("lt02_bootguard: reboot (%s): recovery markers update failed: %d\n",
		       cmd ? cmd : "", val);
	return NOTIFY_DONE;
}

static struct notifier_block bootguard_reboot_nb = {
	.notifier_call = bootguard_reboot,
};

/*
 * Bring-up report, read only: the BUCK1 (core) voltage of each DVC level the
 * bootloader left, in mV as the vendor decodes it (dvfs-pxa988.c:244). With the
 * AP DVC level that arch/arm/mach-mmp/pxa988.c prints, this is the core voltage
 * the CPU runs at before any driver touches it.
 */
static void bootguard_report_vcore(struct i2c_client *client)
{
	struct i2c_client *power;
	int mv[4], i, val;

	power = i2c_new_dummy_device(client->adapter, PM800_POWER_PAGE);
	if (IS_ERR(power)) {
		pr_err("lt02_bootguard: no PMIC power page: %ld\n", PTR_ERR(power));
		return;
	}
	for (i = 0; i < 4; i++) {
		val = i2c_smbus_read_byte_data(power, PM800_BUCK1_VL0 + i);
		mv[i] = val < 0 ? val : ((val & 0x7f) * 125 + 6000 + 9) / 10;
	}
	i2c_unregister_device(power);
	pr_info("lt02_bootguard: BUCK1 levels %d %d %d %d mV\n", mv[0], mv[1], mv[2], mv[3]);
}

static int bootguard_probe(struct i2c_client *client)
{
	struct clk *clk;
	u32 addr;
	int ret;

	bootguard_report_vcore(client);

	clk = devm_clk_get_enabled(&client->dev, NULL);
	if (IS_ERR(clk))
		return dev_err_probe(&client->dev, PTR_ERR(clk), "no RTC clock\n");

	ret = of_property_read_u32(client->dev.of_node, "samsung,rtc-br0", &addr);
	if (ret)
		return dev_err_probe(&client->dev, ret, "no samsung,rtc-br0 property\n");
	rtc_br0 = devm_ioremap(&client->dev, addr, sizeof(u32));
	if (!rtc_br0)
		return dev_err_probe(&client->dev, -ENOMEM, "cannot map RTC_BR0 at 0x%08x\n", addr);

	if (deadline) {
		ret = bootguard_deadline_map(&client->dev);
		if (ret)
			return ret;
		timer_setup(&deadline_timer, bootguard_deadline_tick, 0);
	}

	bootguard_client = client;
	ret = bootguard_set(1);
	if (ret) {
		bootguard_client = NULL;
		return dev_err_probe(&client->dev, ret,
				     "not armed: a panic will boot the system again\n");
	}
	if (deadline)
		bootguard_deadline_start();
	return register_reboot_notifier(&bootguard_reboot_nb);
}

static const struct of_device_id bootguard_of_match[] = {
	{ .compatible = "samsung,lt02-bootguard" },
	{ }
};
MODULE_DEVICE_TABLE(of, bootguard_of_match);

static struct i2c_driver bootguard_driver = {
	.driver = {
		.name = "lt02_bootguard",
		.of_match_table = bootguard_of_match,
		.suppress_bind_attrs = true,
	},
	.probe = bootguard_probe,
};
module_i2c_driver(bootguard_driver);

MODULE_DESCRIPTION("SM-T210 boot guard: unfinished boots land in the recovery");
MODULE_LICENSE("GPL");
