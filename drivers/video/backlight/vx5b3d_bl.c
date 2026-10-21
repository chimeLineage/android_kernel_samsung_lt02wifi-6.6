// SPDX-License-Identifier: GPL-2.0-only
/*
 * Backlight on the PWM output of the QuickLogic VX5B3D MIPI-to-LVDS bridge,
 * as on the Samsung Galaxy Tab 3 7.0 (SM-T210) from board revision 0.3, where
 * it drives the TPS61165 boost converter of the panel's LEDs. The bootloader
 * brings the bridge up and leaves it scanning; this only sets the PWM.
 *
 * The bridge takes register (CSR) accesses over I2C wrapped in MIPI generic
 * packets: control byte 0x09, data ID 0x29 (long write), vendor ID 0x05 0x01,
 * then command 0x40 with the 16-bit address and the 32-bit value, little
 * endian, or command 0x41 with the address and a length, followed by a
 * generic read request (data ID 0x24) and the read itself. Register 0x160 is
 * the PWM period and 0x164 its high time, in bridge clocks (vendor 3.4,
 * drivers/misc/tc35876x.c and mach/tc35876x.h).
 *
 * The device is named after the DT "label", "panel" on the SM-T210, where the
 * vendor's lights HAL writes /sys/class/backlight/panel/brightness.
 */
#include <linux/backlight.h>
#include <linux/delay.h>
#include <linux/i2c.h>
#include <linux/mod_devicetable.h>
#include <linux/module.h>
#include <linux/of.h>

#include "vx5b3d_bl.h"

#define VX5B3D_CTRL_GEN		0x09
#define VX5B3D_DT_LONG_WRITE	0x29
#define VX5B3D_DT_READ_REQ	0x24
#define VX5B3D_VID1		0x05
#define VX5B3D_VID2		0x01
#define VX5B3D_CSR_WRITE	0x40
#define VX5B3D_CSR_OFFSET_LEN	0x41

#define VX5B3D_PWM_PERIOD_REG	0x160
#define VX5B3D_PWM_DUTY_REG	0x164

static int vx5b3d_write(struct i2c_client *client, u16 reg, u32 val)
{
	u8 buf[11] = { VX5B3D_CTRL_GEN, VX5B3D_DT_LONG_WRITE, VX5B3D_VID1,
		       VX5B3D_VID2, VX5B3D_CSR_WRITE, reg & 0xff, reg >> 8,
		       val & 0xff, (val >> 8) & 0xff, (val >> 16) & 0xff,
		       val >> 24 };
	int ret;

	ret = i2c_master_send(client, buf, sizeof(buf));
	if (ret < 0)
		return ret;
	if (ret != sizeof(buf))
		return -EIO;
	/* the vendor waits 10 us after each CSR write */
	udelay(10);
	return 0;
}

static int vx5b3d_read(struct i2c_client *client, u16 reg, u32 *val)
{
	u8 req[9] = { VX5B3D_CTRL_GEN, VX5B3D_DT_LONG_WRITE, VX5B3D_VID1,
		      VX5B3D_VID2, VX5B3D_CSR_OFFSET_LEN, reg & 0xff, reg >> 8,
		      4, 0 };
	u8 get[4] = { VX5B3D_CTRL_GEN, VX5B3D_DT_READ_REQ, VX5B3D_VID1,
		      VX5B3D_VID2 };
	u8 rx[4];
	int ret;

	ret = i2c_master_send(client, req, sizeof(req));
	if (ret >= 0 && ret != sizeof(req))
		ret = -EIO;
	if (ret >= 0)
		ret = i2c_master_send(client, get, sizeof(get));
	if (ret >= 0 && ret != sizeof(get))
		ret = -EIO;
	if (ret >= 0)
		ret = i2c_master_recv(client, rx, sizeof(rx));
	if (ret >= 0 && ret != sizeof(rx))
		ret = -EIO;
	if (ret < 0)
		return ret;
	*val = rx[0] | rx[1] << 8 | rx[2] << 16 | (u32)rx[3] << 24;
	return 0;
}

static int vx5b3d_update_status(struct backlight_device *bl)
{
	struct i2c_client *client = bl_get_data(bl);
	int ret;

	ret = vx5b3d_write(client, VX5B3D_PWM_DUTY_REG,
			   vx5b3d_duty(backlight_get_brightness(bl)));
	if (ret)
		dev_err(&client->dev, "PWM duty write failed: %d\n", ret);
	return ret;
}

static const struct backlight_ops vx5b3d_bl_ops = {
	.options	= BL_CORE_SUSPENDRESUME,
	.update_status	= vx5b3d_update_status,
};

static int vx5b3d_probe(struct i2c_client *client)
{
	struct device *dev = &client->dev;
	struct backlight_properties props = {
		.type		= BACKLIGHT_RAW,
		.max_brightness	= VX5B3D_MAX_BRIGHTNESS,
		/* the vendor's DEFAULT_BRIGHTNESS */
		.brightness	= 195,
	};
	struct backlight_device *bl;
	const char *name = dev_name(dev);
	u32 period, duty;
	int ret;

	of_property_read_string(dev->of_node, "label", &name);

	/* what the bootloader left, for the log only */
	ret = vx5b3d_read(client, VX5B3D_PWM_PERIOD_REG, &period);
	if (!ret)
		ret = vx5b3d_read(client, VX5B3D_PWM_DUTY_REG, &duty);
	if (ret)
		dev_err(dev, "PWM registers read failed: %d\n", ret);
	else
		dev_info(dev, "PWM from the bootloader: period %#x, high %#x\n",
			 period, duty);

	/* the vendor sets the period each time it turns the backlight on */
	ret = vx5b3d_write(client, VX5B3D_PWM_PERIOD_REG, VX5B3D_PWM_PERIOD);
	if (ret)
		return dev_err_probe(dev, ret, "PWM period write failed\n");

	bl = devm_backlight_device_register(dev, name, dev, client,
					    &vx5b3d_bl_ops, &props);
	if (IS_ERR(bl))
		return dev_err_probe(dev, PTR_ERR(bl), "backlight register failed\n");

	return backlight_update_status(bl);
}

static const struct of_device_id vx5b3d_of_match[] = {
	{ .compatible = "quicklogic,vx5b3d-backlight" },
	{ }
};
MODULE_DEVICE_TABLE(of, vx5b3d_of_match);

static struct i2c_driver vx5b3d_driver = {
	.driver = {
		.name = "vx5b3d-backlight",
		.of_match_table = vx5b3d_of_match,
	},
	.probe = vx5b3d_probe,
};
module_i2c_driver(vx5b3d_driver);

MODULE_DESCRIPTION("QuickLogic VX5B3D bridge PWM backlight");
MODULE_LICENSE("GPL");
