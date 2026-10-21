// SPDX-License-Identifier: GPL-2.0-only
/*
 * The GPADC page of the Marvell 88PM800 PMIC, its third I2C address, as the
 * Samsung Galaxy Tab 3 7.0 (SM-T210) uses it: GPADC1 reads the battery
 * thermistor through a 31 uA bias current, GPADC0 the RF thermistor.
 *
 * Set up as the vendor 3.4 does (device_gpadc_init(), drivers/mfd/88pm800.c):
 * the measurement state machine on, VBAT, the RF temperature and GPADC0 and 1
 * in its automatic rounds, the GPADC1 bias out and 31 uA on it. A channel
 * gives the state machine's last sample, 12 bits of 1.4 V (pm80x_read_
 * temperature()). The bootloader leaves GPADC1 out of the rounds and without
 * bias, and its register keeps whatever sample was taken last (read on 21/10:
 * 262 mV left by the vendor kernel in TWRP, no longer moving).
 *
 * Only this address is touched: the base page belongs to other drivers.
 */
#include <linux/i2c.h>
#include <linux/iio/iio.h>
#include <linux/mod_devicetable.h>
#include <linux/module.h>

#define PM800_GPADC_MEAS_EN1		0x01
#define PM800_MEAS_EN1_VBAT		BIT(2)
#define PM800_GPADC_MEAS_EN2		0x02
#define PM800_MEAS_EN2_RFTMP		BIT(0)
#define PM800_MEAS_GP0_EN		BIT(2)
#define PM800_MEAS_GP1_EN		BIT(3)
#define PM800_GPADC_MISC_CONFIG2	0x06
#define PM800_GPADC_MISC_GPFSM_EN	BIT(0)
#define PM800_GPADC_BIAS2		0x0c
#define PM800_GPADC_BIAS_31UA		0x06
#define PM800_GP_BIAS_ENA1		0x14
#define PM800_GP_BIAS_EN_ALL		0x0f	/* EN0..EN3 */
#define PM800_GP_BIAS_OUT1		BIT(5)
#define PM800_GPADC0_MEAS1		0x54
#define PM800_GPADC1_MEAS1		0x56

struct pm800_gpadc {
	struct i2c_client *client;
};

static int pm800_gpadc_update(struct i2c_client *client, u8 reg, u8 mask, u8 val)
{
	int ret = i2c_smbus_read_byte_data(client, reg);

	if (ret < 0)
		return ret;
	return i2c_smbus_write_byte_data(client, reg, (ret & ~mask) | (val & mask));
}

static int pm800_gpadc_read_raw(struct iio_dev *indio_dev,
				struct iio_chan_spec const *chan,
				int *val, int *val2, long mask)
{
	struct pm800_gpadc *gpadc = iio_priv(indio_dev);
	u8 buf[2];
	int ret;

	switch (mask) {
	case IIO_CHAN_INFO_RAW:
		ret = i2c_smbus_read_i2c_block_data(gpadc->client, chan->address,
						    sizeof(buf), buf);
		if (ret < 0)
			return ret;
		if (ret != sizeof(buf))
			return -EIO;
		*val = buf[0] << 4 | (buf[1] & 0x0f);
		return IIO_VAL_INT;
	case IIO_CHAN_INFO_SCALE:
		/* 1.4 V over 12 bits, in mV */
		*val = 1400;
		*val2 = 12;
		return IIO_VAL_FRACTIONAL_LOG2;
	}
	return -EINVAL;
}

#define PM800_GPADC_CHANNEL(_index, _reg)				\
	{								\
		.type = IIO_VOLTAGE,					\
		.indexed = 1,						\
		.channel = (_index),					\
		.address = (_reg),					\
		.info_mask_separate = BIT(IIO_CHAN_INFO_RAW) |		\
				      BIT(IIO_CHAN_INFO_SCALE),		\
		.datasheet_name = "GPADC" #_index,			\
	}

static const struct iio_chan_spec pm800_gpadc_channels[] = {
	PM800_GPADC_CHANNEL(0, PM800_GPADC0_MEAS1),
	PM800_GPADC_CHANNEL(1, PM800_GPADC1_MEAS1),
};

static const struct iio_info pm800_gpadc_info = {
	.read_raw = pm800_gpadc_read_raw,
};

static int pm800_gpadc_hw_init(struct i2c_client *client)
{
	int ret;

	ret = pm800_gpadc_update(client, PM800_GPADC_MISC_CONFIG2,
				 PM800_GPADC_MISC_GPFSM_EN, PM800_GPADC_MISC_GPFSM_EN);
	if (!ret)
		ret = pm800_gpadc_update(client, PM800_GPADC_MEAS_EN1,
					 PM800_MEAS_EN1_VBAT, PM800_MEAS_EN1_VBAT);
	if (!ret)
		ret = pm800_gpadc_update(client, PM800_GPADC_MEAS_EN2,
					 PM800_MEAS_EN2_RFTMP | PM800_MEAS_GP0_EN | PM800_MEAS_GP1_EN,
					 PM800_MEAS_EN2_RFTMP | PM800_MEAS_GP0_EN | PM800_MEAS_GP1_EN);
	/* batt_det is 0 on the SM-T210: all four bias enables, and GPADC1's out */
	if (!ret)
		ret = pm800_gpadc_update(client, PM800_GP_BIAS_ENA1,
					 PM800_GP_BIAS_EN_ALL | PM800_GP_BIAS_OUT1,
					 PM800_GP_BIAS_EN_ALL | PM800_GP_BIAS_OUT1);
	if (!ret)
		ret = i2c_smbus_write_byte_data(client, PM800_GPADC_BIAS2,
						PM800_GPADC_BIAS_31UA);
	return ret;
}

static int pm800_gpadc_probe(struct i2c_client *client)
{
	struct iio_dev *indio_dev;
	struct pm800_gpadc *gpadc;
	int ret;

	indio_dev = devm_iio_device_alloc(&client->dev, sizeof(*gpadc));
	if (!indio_dev)
		return -ENOMEM;
	gpadc = iio_priv(indio_dev);
	gpadc->client = client;

	ret = pm800_gpadc_hw_init(client);
	if (ret)
		return dev_err_probe(&client->dev, ret, "GPADC set up failed\n");

	indio_dev->name = "88pm800-gpadc";
	indio_dev->info = &pm800_gpadc_info;
	indio_dev->modes = INDIO_DIRECT_MODE;
	indio_dev->channels = pm800_gpadc_channels;
	indio_dev->num_channels = ARRAY_SIZE(pm800_gpadc_channels);

	return devm_iio_device_register(&client->dev, indio_dev);
}

static const struct of_device_id pm800_gpadc_of_match[] = {
	{ .compatible = "marvell,88pm800-gpadc" },
	{ }
};
MODULE_DEVICE_TABLE(of, pm800_gpadc_of_match);

static struct i2c_driver pm800_gpadc_driver = {
	.driver = {
		.name = "88pm800-gpadc",
		.of_match_table = pm800_gpadc_of_match,
	},
	.probe = pm800_gpadc_probe,
};
module_i2c_driver(pm800_gpadc_driver);

MODULE_DESCRIPTION("Marvell 88PM800 GPADC page");
MODULE_LICENSE("GPL");
