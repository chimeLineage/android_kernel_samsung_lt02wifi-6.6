// SPDX-License-Identifier: GPL-2.0-only
/*
 * SM-T210 (lt02wifi) boot guard: a boot that does not finish lands in TWRP.
 *
 * The Samsung bootloader ("Sbl(1.0.0)") boots the recovery partition when bit
 * 0 of register 0xEF of the 88PM800 PMIC is set. The vendor 3.4 kernel sets
 * it in its reboot notifier for "reboot recovery" and clears it otherwise
 * (arch/arm/mach-mmp/board-lt02.c:3008). "reco" in RTC_BR0, which the vendor
 * reset path also writes, does not decide it: with "reco" there and the bit
 * clear, the tablet booted Android (tested on the tablet, 2026-10-20).
 *
 * The bit is armed at probe, so any reset after that (a panic with panic=N,
 * the watchdog, a long press of the power key) boots TWRP. Userspace disarms
 * it once the boot is good through /sys/module/lt02_bootguard/parameters/armed,
 * the interface the tablet's Lineage 17.1 userspace already uses on the
 * vendor kernel. A reboot keeps the vendor semantics: "recovery" and
 * "bootloader" set the bit, anything else clears it, and bit 1 (the vendor's
 * "charger server" flag) is set on every reboot that is not a power off.
 *
 * This binds the PMIC base page (0x30 on the power I2C bus) by itself until
 * the 88pm800 MFD driver runs on this board; then it moves to its regmap.
 */

#include <linux/err.h>
#include <linux/i2c.h>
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

static struct i2c_client *bootguard_client;
static DEFINE_MUTEX(bootguard_lock);
static int bootguard_armed;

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

static int bootguard_set(int on)
{
	int val;

	if (!bootguard_client)
		return -ENODEV;
	mutex_lock(&bootguard_lock);
	val = bootguard_update(on ? 0 : PM800_RECOVERY, on ? PM800_RECOVERY : 0);
	if (val >= 0)
		bootguard_armed = on;
	mutex_unlock(&bootguard_lock);
	if (val < 0) {
		pr_err("lt02_bootguard: %s failed: %d\n", on ? "arming" : "disarming", val);
		return val;
	}
	pr_info("lt02_bootguard: %s (PMIC 0xEF=0x%02x)\n", on ? "armed" : "disarmed", val);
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
	u8 set = recovery ? PM800_RECOVERY : 0;
	int val;

	if (code != SYS_POWER_OFF)
		set |= PM800_CHARGER_SERVER;
	mutex_lock(&bootguard_lock);
	val = bootguard_update(recovery ? 0 : PM800_RECOVERY, set);
	mutex_unlock(&bootguard_lock);
	if (val < 0)
		pr_err("lt02_bootguard: reboot (%s): PMIC 0xEF update failed: %d\n",
		       cmd ? cmd : "", val);
	else
		pr_info("lt02_bootguard: reboot (%s): PMIC 0xEF=0x%02x\n", cmd ? cmd : "", val);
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
	int ret;

	bootguard_report_vcore(client);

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
