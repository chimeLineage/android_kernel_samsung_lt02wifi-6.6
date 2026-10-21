// SPDX-License-Identifier: GPL-2.0-only
/*
 * The GPADC page of the Marvell 88PM800 PMIC, its third I2C address, as the
 * Samsung Galaxy Tab 3 7.0 (SM-T210) uses it: GPADC1 reads the battery
 * thermistor through a 31 uA bias current, GPADC0 the RF thermistor. A cell
 * of the 88pm800 MFD, on its GPADC page regmap.
 *
 * Set up as the vendor 3.4 does (device_gpadc_init(), drivers/mfd/88pm800.c):
 * the measurement state machine on, VBAT, the RF temperature and GPADC0 and 1
 * in its automatic rounds, the GPADC1 bias out and 31 uA on it; the MFD does
 * the first of these, the SM-T210's additions are here. A channel
 * gives the state machine's last sample, 12 bits of 1.4 V (pm80x_read_
 * temperature()). The bootloader leaves GPADC1 out of the rounds and without
 * bias, and its register keeps whatever sample was taken last (read on 21/10:
 * 262 mV left by the vendor kernel in TWRP, no longer moving).
 */
#include <linux/iio/iio.h>
#include <linux/mfd/88pm80x.h>
#include <linux/mod_devicetable.h>
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/regmap.h>

/* from include/linux/mfd/88pm80x.h: MEAS_EN1/2, MISC_CONFIG2, GP_BIAS_ENA1, GPADCn_MEAS1 */
#define PM800_GPADC_BIAS2		0x0c
#define PM800_GPADC_BIAS_31UA		0x06
/* GP_BIAS_ENA1 bit 5 (the vendor's PM800_GPADC_GP_BIAS_OUT1) */
#define PM800_GPADC_GP_BIAS_OUT1_EN	BIT(5)
#define PM800_GPADC_GP_BIAS_EN_ALL	(PM800_GPADC_GP_BIAS_EN0 | PM800_GPADC_GP_BIAS_EN1 | \
					 PM800_GPADC_GP_BIAS_EN2 | PM800_GPADC_GP_BIAS_EN3)

struct pm800_gpadc {
	struct regmap *map;
};

/* each channel's bit in MEAS_EN2, by its index */
static const unsigned int pm800_gpadc_meas_en[] = { PM800_MEAS_GP0_EN, PM800_MEAS_GP1_EN };

static int pm800_gpadc_read_raw(struct iio_dev *indio_dev,
				struct iio_chan_spec const *chan,
				int *val, int *val2, long mask)
{
	struct pm800_gpadc *gpadc = iio_priv(indio_dev);
	unsigned int fsm, meas;
	u8 buf[2];
	int ret;

	switch (mask) {
	case IIO_CHAN_INFO_RAW:
		/*
		 * The register keeps the last sample after its channel leaves the
		 * rounds: a temperature from then, with nothing to say so
		 */
		ret = regmap_read(gpadc->map, PM800_GPADC_MISC_CONFIG2, &fsm);
		if (!ret)
			ret = regmap_read(gpadc->map, PM800_GPADC_MEAS_EN2, &meas);
		if (ret)
			return ret;
		if (!(fsm & PM800_GPADC_MISC_GPFSM_EN) ||
		    !(meas & pm800_gpadc_meas_en[chan->channel])) {
			dev_err_ratelimited(&indio_dev->dev,
					    "GPADC%d out of the rounds (MISC_CONFIG2 %#x, MEAS_EN2 %#x)\n",
					    chan->channel, fsm, meas);
			return -EIO;
		}
		ret = regmap_bulk_read(gpadc->map, chan->address, buf, sizeof(buf));
		if (ret)
			return ret;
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

static int pm800_gpadc_hw_init(struct regmap *map)
{
	int ret;

	ret = regmap_update_bits(map, PM800_GPADC_MISC_CONFIG2,
				 PM800_GPADC_MISC_GPFSM_EN, PM800_GPADC_MISC_GPFSM_EN);
	if (!ret)
		ret = regmap_update_bits(map, PM800_GPADC_MEAS_EN1,
					 PM800_MEAS_EN1_VBAT, PM800_MEAS_EN1_VBAT);
	if (!ret)
		ret = regmap_update_bits(map, PM800_GPADC_MEAS_EN2,
					 PM800_MEAS_EN2_RFTMP | PM800_MEAS_GP0_EN | PM800_MEAS_GP1_EN,
					 PM800_MEAS_EN2_RFTMP | PM800_MEAS_GP0_EN | PM800_MEAS_GP1_EN);
	/* batt_det is 0 on the SM-T210: all four bias enables, and GPADC1's out */
	if (!ret)
		ret = regmap_update_bits(map, PM800_GP_BIAS_ENA1,
					 PM800_GPADC_GP_BIAS_EN_ALL | PM800_GPADC_GP_BIAS_OUT1_EN,
					 PM800_GPADC_GP_BIAS_EN_ALL | PM800_GPADC_GP_BIAS_OUT1_EN);
	if (!ret)
		ret = regmap_write(map, PM800_GPADC_BIAS2, PM800_GPADC_BIAS_31UA);
	return ret;
}

static int pm800_gpadc_probe(struct platform_device *pdev)
{
	struct pm80x_chip *chip = dev_get_drvdata(pdev->dev.parent);
	struct iio_dev *indio_dev;
	struct pm800_gpadc *gpadc;
	int ret;

	if (!chip || !chip->subchip || !chip->subchip->regmap_gpadc)
		return dev_err_probe(&pdev->dev, -ENODEV, "no 88pm800 GPADC page\n");

	indio_dev = devm_iio_device_alloc(&pdev->dev, sizeof(*gpadc));
	if (!indio_dev)
		return -ENOMEM;
	gpadc = iio_priv(indio_dev);
	gpadc->map = chip->subchip->regmap_gpadc;

	ret = pm800_gpadc_hw_init(gpadc->map);
	if (ret)
		return dev_err_probe(&pdev->dev, ret, "GPADC set up failed\n");

	indio_dev->name = "88pm800-gpadc";
	indio_dev->info = &pm800_gpadc_info;
	indio_dev->modes = INDIO_DIRECT_MODE;
	indio_dev->channels = pm800_gpadc_channels;
	indio_dev->num_channels = ARRAY_SIZE(pm800_gpadc_channels);

	return devm_iio_device_register(&pdev->dev, indio_dev);
}

static const struct of_device_id pm800_gpadc_of_match[] = {
	{ .compatible = "marvell,88pm800-gpadc" },
	{ }
};
MODULE_DEVICE_TABLE(of, pm800_gpadc_of_match);

static struct platform_driver pm800_gpadc_driver = {
	.driver = {
		.name = "88pm800-gpadc",
		.of_match_table = pm800_gpadc_of_match,
	},
	.probe = pm800_gpadc_probe,
};
module_platform_driver(pm800_gpadc_driver);

MODULE_DESCRIPTION("Marvell 88PM800 GPADC page");
MODULE_LICENSE("GPL");
