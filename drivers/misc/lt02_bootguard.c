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
 * puts 0xEA and RTC_BR0 back as they were. A reboot keeps the vendor
 * semantics: "recovery" and "bootloader" arm the three, a restart disarms them
 * with 0xEA at "intended reset", a power off puts them back, and bit 1 of 0xEF
 * (the vendor's "charger server" flag) is set on every reboot that is not a
 * power off. The RTC_BR0 address comes from the samsung,rtc-br0 property.
 *
 * The bootloader leaves the RTC's APB clock off (APBC_RTC 0x2, dumped by stage
 * D4), and RTC_BR0 then reads 0 whatever is written. Until the PXA988 clock
 * driver can be referenced with a clocks property, the guard turns on what the
 * vendor's "rtc" APBC clock turns on (APB and function clocks, and its rtc_pe
 * gate, bit 7: clock-pxa988.c:3302; APBC_RTC 0x83 on 3.4), at the address of
 * the samsung,rtc-clock property.
 *
 * This binds the PMIC base page (0x30 on the power I2C bus) by itself until
 * the 88pm800 MFD driver runs on this board; then it moves to its regmap.
 */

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
/* APBC_APBCLK | APBC_FNCLK (regs-apbc.h:156) and rtc_pe (clock-pxa988.c:3302) */
#define APBC_RTC_ON		0x83
#define RTC_BR0_RECOVERY	0x7265636f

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

static int bootguard_set(int on)
{
	int val;

	if (!bootguard_client)
		return -ENODEV;
	mutex_lock(&bootguard_lock);
	val = bootguard_markers(on, 0, -1);
	if (val >= 0)
		bootguard_report(on ? "armed" : "disarmed");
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
	char what[48];
	int val;

	mutex_lock(&bootguard_lock);
	val = bootguard_markers(recovery, code != SYS_POWER_OFF ? PM800_CHARGER_SERVER : 0,
				code == SYS_RESTART ? PM800_BOOT_INTENDED : -1);
	if (val >= 0) {
		snprintf(what, sizeof(what), "reboot (%s)", cmd ? cmd : "");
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
	void __iomem *clk;
	u32 addr, val;
	int ret;

	bootguard_report_vcore(client);

	ret = of_property_read_u32(client->dev.of_node, "samsung,rtc-clock", &addr);
	if (ret)
		return dev_err_probe(&client->dev, ret, "no samsung,rtc-clock property\n");
	clk = devm_ioremap(&client->dev, addr, sizeof(u32));
	if (!clk)
		return dev_err_probe(&client->dev, -ENOMEM, "cannot map APBC_RTC at 0x%08x\n", addr);
	val = readl(clk);
	if ((val & APBC_RTC_ON) != APBC_RTC_ON) {
		writel(val | APBC_RTC_ON, clk);
		pr_info("lt02_bootguard: RTC clock 0x%x -> 0x%x\n", val, readl(clk));
	}

	ret = of_property_read_u32(client->dev.of_node, "samsung,rtc-br0", &addr);
	if (ret)
		return dev_err_probe(&client->dev, ret, "no samsung,rtc-br0 property\n");
	rtc_br0 = devm_ioremap(&client->dev, addr, sizeof(u32));
	if (!rtc_br0)
		return dev_err_probe(&client->dev, -ENOMEM, "cannot map RTC_BR0 at 0x%08x\n", addr);

	bootguard_client = client;
	ret = bootguard_set(1);
	if (ret) {
		bootguard_client = NULL;
		return dev_err_probe(&client->dev, ret,
				     "not armed: a panic will boot the system again\n");
	}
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
