// SPDX-License-Identifier: GPL-2.0-only
/*
 * STMicroelectronics STC3115 fuel gauge, as on the Samsung Galaxy Tab 3 7.0
 * (SM-T210).
 *
 * The chip estimates the state of charge itself (coulomb counter and voltage
 * model, "mixed mode"); the host loads the battery's parameters and runs ST's
 * GasGauge algorithm on top of it: averaging, temperature compensation, the
 * end-of-charge 100 % sync and the adaptive gains. This is that algorithm as
 * the vendor 3.4 runs it (drivers/battery/stc3115_fuelgauge.c, ST version
 * 2.00a, STC31xx_Task() and what it calls), minus Samsung's battery glue.
 *
 * The chip keeps running on the battery across reboots and keeps 16 bytes of
 * RAM, where the algorithm saves its state with a CRC. The vendor kernel,
 * which still boots on this tablet (TWRP), restores the state of charge from
 * that RAM when it finds it running, so this driver writes it in the same
 * layout: a test word, the 1/512 % state of charge, the two gains, the
 * percentage, the algorithm state ('I'nit, 'R'unning) and the CRC8.
 *
 * The algorithm runs on the chip's own temperature, as the vendor's does
 * (ForceExternalTemperature = 0). The battery temperature it reports, and the
 * health, come from the battery thermistor when the DT gives its ADC channel
 * and table, as the vendor's sec_battery reads it (the 88PM800's GPADC1 on the
 * SM-T210): the chip's sensor read 30 C while the thermistor read 27.4 C.
 */
#include <linux/delay.h>
#include <linux/devm-helpers.h>
#include <linux/i2c.h>
#include <linux/iio/consumer.h>
#include <linux/mod_devicetable.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/power_supply.h>
#include <linux/property.h>
#include <linux/workqueue.h>

#include "stc3115_battery.h"

#define STC3115_REG_MODE		0x00
#define STC3115_REG_CTRL		0x01
#define STC3115_REG_SOC			0x02
#define STC3115_REG_OCV			0x0d
#define STC3115_REG_CC_CNF		0x0f
#define STC3115_REG_VM_CNF		0x11
#define STC3115_REG_ALARM_SOC		0x13
#define STC3115_REG_ALARM_VOLTAGE	0x14
#define STC3115_REG_CURRENT_THRES	0x15
#define STC3115_REG_ID			0x18
#define STC3115_REG_CC_ADJ_HIGH		0x0b
#define STC3115_REG_VM_ADJ_HIGH		0x0c
#define STC3115_REG_RAM			0x20
#define STC3115_REG_OCVTAB		0x30

#define STC3115_ID			0x13
#define STC3115_ID_2			0x14

/* REG_MODE */
#define STC3115_VMODE			BIT(0)
#define STC3115_CLR_VM_ADJ		BIT(1)
#define STC3115_CLR_CC_ADJ		BIT(2)
#define STC3115_GG_RUN			BIT(4)
#define STC3115_MODE_RUN_MIXED		0x18	/* GG_RUN, alarm, mixed mode */
#define STC3115_MODE_RUN_VOLTAGE	0x19	/* GG_RUN, alarm, voltage mode */
#define STC3115_MODE_FORCE_CC		0x38
#define STC3115_MODE_FORCE_VM		0x58
#define STC3115_MODE_STOP		0x01	/* GG_RUN=0 while parameters change */
/* REG_CTRL: clear PORDET and BATFAIL, release ALM, reset the counter */
#define STC3115_CTRL_CLEAR		0x03

/* status word: REG_MODE in the low byte, REG_CTRL in the high one */
#define STC3115_ST_RUN			0x0010
#define STC3115_ST_GGVM			0x0400
#define STC3115_ST_BATFAIL		0x0800
#define STC3115_ST_RST			0x1800	/* BATFAIL | PORDET */

#define STC3115_RAM_SIZE		16
#define STC3115_OCVTAB_SIZE		16
#define STC3115_RAM_TSTWORD		0x53a9
#define STC3115_GG_INIT			'I'
#define STC3115_GG_RUNNING		'R'

/* the vendor's constants (stc3115_fuelgauge.h) */
#define VOLTAGE_FACTOR		9011	/* 2.20 mV LSB, x4096 */
#define CURRENT_FACTOR_X_R	24084	/* 5.88 uV LSB over Rsense in mOhm, x4096 */
#define MAX_SOC			STC3115_MAX_SOC
#define MAX_HRSOC		51200	/* 1/512 % */
#define VCOUNT			4	/* conversions before the first values */
#define AVGFILTER		4
#define BATT_CHG_VOLTAGE	4100	/* mV, at least at the end of a charge */
#define BATT_MIN_VOLTAGE	3300	/* mV, nearly empty */
#define APP_MIN_VOLTAGE		3350	/* mV, the application's cut-off */
#define CHG_MIN_CURRENT		200	/* mA */
#define CHG_END_CURRENT		20	/* mA */
#define APP_MIN_CURRENT		(-5)	/* mA */
#define TEMP_MIN_ADJ		(-5)	/* C, no gain adjustment below */
#define DELTA_TEMP		30	/* 0.1 C, voltage mode recompensation */
#define POLL_INTERVAL		msecs_to_jiffies(10000)
/*
 * Battery health from the temperature, 0.1 C, with the vendor's hysteresis
 * (temp_*_threshold_normal and temp_*_recovery_normal, board-lt02-battery.c)
 */
#define TEMP_OVERHEAT		600
#define TEMP_OVERHEAT_RECOVERY	420
#define TEMP_COLD		(-50)
#define TEMP_COLD_RECOVERY	0
/* sec_battery's adc_check_count, and the most table points taken */
#define THERM_SAMPLES		5
#define THERM_MAX_POINTS	32

#define NTEMP			STC3115_NTEMP
/* 60 C down to -20 C, the order of the vendor's tables */
static const int temp_table[NTEMP] = { 60, 40, 25, 10, 0, -10, -20 };
/* VM_CNF in % of the nominal value at those temperatures (VMTEMPTABLE) */
static const int vm_temp_table[NTEMP] = { 85, 90, 100, 160, 320, 440, 840 };

enum batt_state {
	BATT_LOWBATT = -2,
	BATT_DISCHARG = -1,
	BATT_IDLE = 0,
	BATT_FULCHARG = 1,
	BATT_ENDCHARG = 2,
	BATT_CHARGING = 3,
};

struct stc3115 {
	struct i2c_client *client;
	struct power_supply *psy;
	struct delayed_work work;
	struct mutex lock;

	/* battery data, from the DT */
	bool vmode;
	bool adaptive;
	int alm_soc;		/* % */
	int alm_vbat;		/* mV */
	int cc_cnf;
	int vm_cnf;
	int cnom;		/* mAh */
	int relax_current;	/* mA */
	int current_factor;
	int cap_derating[NTEMP];	/* 0.1 %, at temp_table */
	s8 ocv_offset[STC3115_OCVTAB_SIZE];
	struct iio_channel *therm;	/* NULL: the chip's temperature */
	int therm_adc[THERM_MAX_POINTS];
	int therm_temp[THERM_MAX_POINTS];
	int therm_points;
	int therm_adc_now;
	int therm_err;		/* the last read of it failed: TEMP and HEALTH say so */

	u8 ram[STC3115_RAM_SIZE];

	/* the last registers read */
	u8 id;
	int status;
	bool vm_active;
	int hrsoc;
	int conv_counter;
	int current_ma;
	int voltage;
	int temperature;	/* 0.1 C */
	int cc_adj;
	int vm_adj;
	int ocv;

	/* the algorithm */
	int soc;		/* 0.1 % */
	enum batt_state batt_state;
	bool last_vm;
	int last_soc;		/* 1/512 % */
	int last_temperature;
	int avg_voltage, avg_current, avg_temperature, avg_soc;
	int acc_voltage, acc_current, acc_temperature, acc_soc;
	int low_voltage_count;
	int health;
	bool online;
	bool valid;

	/* what the power supply reports */
	int rep_soc;		/* 0.1 % */
	int rep_voltage;
	int rep_current;
	int rep_temperature;
	int rep_ocv;
};

/* RAM layout of the vendor driver, little endian */
#define RAM_TSTWORD	0
#define RAM_HRSOC	2
#define RAM_CC_CNF	4
#define RAM_VM_CNF	6
#define RAM_SOC		8
#define RAM_GG_STATUS	9

static int ram_get16(struct stc3115 *gg, int at)
{
	return (s16)(gg->ram[at] | gg->ram[at + 1] << 8);
}

static void ram_put16(struct stc3115 *gg, int at, int v)
{
	gg->ram[at] = v & 0xff;
	gg->ram[at + 1] = (v >> 8) & 0xff;
}

static int stc3115_write_byte(struct stc3115 *gg, u8 reg, u8 val)
{
	return i2c_smbus_write_byte_data(gg->client, reg, val);
}

static int stc3115_write_word(struct stc3115 *gg, u8 reg, u16 val)
{
	return i2c_smbus_write_word_data(gg->client, reg, val);
}

static int stc3115_read(struct stc3115 *gg, u8 reg, int len, u8 *buf)
{
	int ret = i2c_smbus_read_i2c_block_data(gg->client, reg, len, buf);

	if (ret < 0)
		return ret;
	return ret == len ? 0 : -EIO;
}

static int stc3115_write_block(struct stc3115 *gg, u8 reg, int len, const u8 *buf)
{
	return i2c_smbus_write_i2c_block_data(gg->client, reg, len, buf);
}

static int stc3115_write_ram(struct stc3115 *gg)
{
	gg->ram[STC3115_RAM_SIZE - 1] = stc3115_crc8(gg->ram, STC3115_RAM_SIZE - 1);
	return stc3115_write_block(gg, STC3115_REG_RAM, STC3115_RAM_SIZE, gg->ram);
}

static bool stc3115_ram_valid(struct stc3115 *gg)
{
	return ram_get16(gg, RAM_TSTWORD) == (s16)STC3115_RAM_TSTWORD &&
	       stc3115_crc8(gg->ram, STC3115_RAM_SIZE) == 0;
}

static void stc3115_init_ram(struct stc3115 *gg)
{
	memset(gg->ram, 0, sizeof(gg->ram));
	ram_put16(gg, RAM_TSTWORD, STC3115_RAM_TSTWORD);
	ram_put16(gg, RAM_CC_CNF, gg->cc_cnf);
	ram_put16(gg, RAM_VM_CNF, gg->vm_cnf);
}

/* REG_MODE | REG_CTRL << 8 without bit 15, or an error */
static int stc3115_status(struct stc3115 *gg)
{
	int ret;

	ret = i2c_smbus_read_byte_data(gg->client, STC3115_REG_ID);
	if (ret < 0)
		return ret;
	gg->id = ret;
	if (gg->id != STC3115_ID && gg->id != STC3115_ID_2)
		return -ENODEV;
	ret = i2c_smbus_read_word_data(gg->client, STC3115_REG_MODE);
	if (ret < 0)
		return ret;
	return ret & 0x7fff;
}

static int stc3115_set_param(struct stc3115 *gg)
{
	int cc = ram_get16(gg, RAM_CC_CNF), vm = ram_get16(gg, RAM_VM_CNF);
	int ret;

	ret = stc3115_write_byte(gg, STC3115_REG_MODE, STC3115_MODE_STOP);
	if (!ret)
		ret = stc3115_write_block(gg, STC3115_REG_OCVTAB, STC3115_OCVTAB_SIZE,
					  (const u8 *)gg->ocv_offset);
	if (!ret && gg->alm_soc)
		ret = stc3115_write_byte(gg, STC3115_REG_ALARM_SOC, gg->alm_soc * 2);
	if (!ret && gg->alm_vbat)
		ret = stc3115_write_byte(gg, STC3115_REG_ALARM_VOLTAGE,
					 (gg->alm_vbat << 9) / VOLTAGE_FACTOR);
	if (!ret && gg->relax_current)
		ret = stc3115_write_byte(gg, STC3115_REG_CURRENT_THRES,
					 (gg->relax_current << 9) / gg->current_factor);
	if (!ret && cc)
		ret = stc3115_write_word(gg, STC3115_REG_CC_CNF, cc);
	if (!ret && vm)
		ret = stc3115_write_word(gg, STC3115_REG_VM_CNF, vm);
	if (!ret)
		ret = stc3115_write_byte(gg, STC3115_REG_CTRL, STC3115_CTRL_CLEAR);
	if (!ret)
		ret = stc3115_write_byte(gg, STC3115_REG_MODE, gg->vmode ?
					 STC3115_MODE_RUN_VOLTAGE : STC3115_MODE_RUN_MIXED);
	return ret;
}

/* A new battery or a chip reset: start from the measured OCV */
static int stc3115_startup(struct stc3115 *gg)
{
	int ocv, ret;

	ret = stc3115_status(gg);
	if (ret < 0)
		return ret;
	ocv = i2c_smbus_read_word_data(gg->client, STC3115_REG_OCV);
	if (ocv < 0)
		return ocv;
	ret = stc3115_set_param(gg);
	if (!ret)
		ret = stc3115_write_word(gg, STC3115_REG_OCV, ocv);
	return ret;
}

/* After a reboot: the parameters again, and the saved state of charge */
static int stc3115_restore(struct stc3115 *gg)
{
	int ret;

	ret = stc3115_status(gg);
	if (ret < 0)
		return ret;
	ret = stc3115_set_param(gg);
	if (!ret && gg->ram[RAM_GG_STATUS] == STC3115_GG_RUNNING)
		ret = stc3115_write_word(gg, STC3115_REG_SOC, gg->ram[RAM_SOC] * 512);
	return ret;
}

static int stc3115_reset_adj(struct stc3115 *gg)
{
	int mode, ret;

	if (gg->id == STC3115_ID) {
		ret = stc3115_write_byte(gg, STC3115_REG_CC_ADJ_HIGH, 0);
		if (!ret)
			ret = stc3115_write_byte(gg, STC3115_REG_VM_ADJ_HIGH, 0);
		return ret;
	}
	mode = i2c_smbus_read_byte_data(gg->client, STC3115_REG_MODE);
	if (mode < 0)
		return mode;
	return stc3115_write_byte(gg, STC3115_REG_MODE,
				  mode | STC3115_CLR_CC_ADJ | STC3115_CLR_VM_ADJ);
}

/* the temperature compensated VM_CNF, in the chip and in the RAM */
static int stc3115_compensate_vm(struct stc3115 *gg, int temp)
{
	int vm = gg->vm_cnf * stc3115_interpolate(temp / 10, temp_table, vm_temp_table) / 100;
	int ret;

	ram_put16(gg, RAM_VM_CNF, vm);
	ret = stc3115_write_byte(gg, STC3115_REG_MODE, (gg->status & 0xff) & ~STC3115_GG_RUN);
	/* the vendor reads the ID between stopping the gauge and the write */
	if (!ret)
		ret = i2c_smbus_read_byte_data(gg->client, STC3115_REG_ID) < 0 ? -EIO : 0;
	if (!ret)
		ret = stc3115_write_word(gg, STC3115_REG_VM_CNF, vm);
	if (ret)
		return ret;
	if (gg->vmode)
		return stc3115_write_byte(gg, STC3115_REG_MODE, STC3115_MODE_RUN_VOLTAGE);
	ret = stc3115_write_byte(gg, STC3115_REG_MODE, STC3115_MODE_RUN_MIXED);
	if (!ret)
		ret = stc3115_write_byte(gg, STC3115_REG_MODE, gg->vm_active ?
					 STC3115_MODE_FORCE_VM : STC3115_MODE_FORCE_CC);
	return ret;
}

/* the capacity derating at a temperature, on a 0.1 % value */
static int stc3115_compensate_soc(struct stc3115 *gg, int value, int temp)
{
	return stc3115_compensate_soc_at(value, temp, temp_table, gg->cap_derating);
}

static int stc3115_read_battery(struct stc3115 *gg)
{
	u8 d[15];
	int v, ret;

	ret = stc3115_status(gg);
	if (ret < 0)
		return ret;
	gg->status = ret;
	gg->vm_active = gg->status & STC3115_ST_GGVM;

	ret = stc3115_read(gg, STC3115_REG_MODE, sizeof(d), d);
	if (ret)
		return ret;
	gg->hrsoc = d[2] | d[3] << 8;
	gg->conv_counter = d[4] | d[5] << 8;
	v = (d[6] | d[7] << 8) & 0x3fff;
	gg->current_ma = stc3115_conv(v >= 0x2000 ? v - 0x4000 : v, gg->current_factor);
	v = (d[8] | d[9] << 8) & 0x0fff;
	gg->voltage = stc3115_conv(v >= 0x0800 ? v - 0x1000 : v, VOLTAGE_FACTOR);
	gg->temperature = (s8)d[10] * 10;
	gg->cc_adj = (s8)d[11];
	gg->vm_adj = (s8)d[12];
	v = (d[13] | d[14] << 8) & 0x3fff;
	gg->ocv = (stc3115_conv(v >= 0x2000 ? v - 0x4000 : v, VOLTAGE_FACTOR) + 2) / 4;
	return 0;
}

static int stc3115_update_param(struct stc3115 *gg)
{
	int adj = clamp(gg->cc_adj, -20, 20);
	int cc, vm;

	if (gg->vm_active == gg->last_vm)
		return 0;
	gg->last_vm = gg->vm_active;
	/* switched to CC mode: correct both gains by what CC measured */
	if (gg->vm_active || (adj >= -2 && adj <= 2))
		return 0;
	if (gg->avg_temperature / 10 > TEMP_MIN_ADJ) {
		cc = ram_get16(gg, RAM_CC_CNF);
		vm = ram_get16(gg, RAM_VM_CNF);
		if (gg->last_soc < gg->hrsoc) {
			vm -= vm * adj / 200;
			cc -= cc * adj / 200;
			gg->cnom -= gg->cnom * adj / 200;
		} else {
			vm += vm * adj / 200;
			cc += cc * adj / 200;
			gg->cnom += gg->cnom * adj / 200;
		}
		ram_put16(gg, RAM_CC_CNF, cc);
		ram_put16(gg, RAM_VM_CNF, vm);
	}
	gg->last_soc = gg->hrsoc;
	return stc3115_reset_adj(gg);
}

/* mixed mode: the charge state machine, and the 100 % at the end of a charge */
static int stc3115_mm_fsm(struct stc3115 *gg)
{
	int ret = 0;

	switch (gg->batt_state) {
	case BATT_CHARGING:
		if (gg->avg_current < CHG_MIN_CURRENT)
			gg->batt_state = BATT_ENDCHARG;
		break;
	case BATT_ENDCHARG:
		if (gg->current_ma > CHG_MIN_CURRENT)
			gg->batt_state = BATT_CHARGING;
		else if (gg->avg_current < CHG_END_CURRENT)
			gg->batt_state = BATT_IDLE;
		else if (gg->current_ma > CHG_END_CURRENT && gg->voltage > BATT_CHG_VOLTAGE)
			gg->batt_state = BATT_FULCHARG;
		break;
	case BATT_FULCHARG:
		if (gg->current_ma > CHG_MIN_CURRENT) {
			gg->batt_state = BATT_CHARGING;
		} else if (gg->avg_current < CHG_END_CURRENT) {
			if (gg->avg_voltage > BATT_CHG_VOLTAGE) {
				ret = stc3115_write_word(gg, STC3115_REG_SOC, MAX_HRSOC);
				if (!ret)
					ret = stc3115_reset_adj(gg);
				gg->soc = MAX_SOC;
				gg->last_soc = MAX_HRSOC;
			}
			gg->batt_state = BATT_IDLE;
		}
		break;
	case BATT_IDLE:
		if (gg->current_ma > CHG_END_CURRENT)
			gg->batt_state = BATT_CHARGING;
		else if (gg->current_ma < APP_MIN_CURRENT)
			gg->batt_state = BATT_DISCHARG;
		break;
	case BATT_DISCHARG:
		if (gg->current_ma > APP_MIN_CURRENT)
			gg->batt_state = BATT_IDLE;
		else if (gg->avg_voltage < BATT_MIN_VOLTAGE)
			gg->batt_state = BATT_LOWBATT;
		break;
	case BATT_LOWBATT:
		if (gg->avg_voltage > BATT_MIN_VOLTAGE + 50)
			gg->batt_state = BATT_IDLE;
		break;
	default:
		gg->batt_state = BATT_IDLE;
	}
	if (!ret && gg->adaptive)
		ret = stc3115_update_param(gg);
	return ret;
}

/* voltage mode: recompensate VM_CNF when the temperature moved 3 C */
static int stc3115_vm_fsm(struct stc3115 *gg)
{
	if (abs(gg->avg_temperature - gg->last_temperature) <= DELTA_TEMP)
		return 0;
	gg->last_temperature = gg->avg_temperature;
	return stc3115_compensate_vm(gg, gg->avg_temperature);
}

static void stc3115_average(int *acc, int *avg, int value)
{
	*acc += value - *avg;
	*avg = (*acc + AVGFILTER / 2) / AVGFILTER;
}

/* sec_bat_get_adc_data() and sec_bat_get_temperature_by_adc(), in 0.1 C */
static int stc3115_read_thermistor(struct stc3115 *gg, int *temp)
{
	int sample[THERM_SAMPLES], i, ret;

	for (i = 0; i < THERM_SAMPLES; i++) {
		ret = iio_read_channel_processed(gg->therm, &sample[i]);
		if (ret < 0)
			return ret;
	}
	gg->therm_adc_now = stc3115_adc_average(sample, THERM_SAMPLES);
	*temp = stc3115_temp_by_adc(gg->therm_adc, gg->therm_temp, gg->therm_points,
				    gg->therm_adc_now);
	return 0;
}

/* sec_battery's limits, with their recovery points */
static void stc3115_update_health(struct stc3115 *gg)
{
	if (gg->rep_temperature >= TEMP_OVERHEAT)
		gg->health = POWER_SUPPLY_HEALTH_OVERHEAT;
	else if (gg->rep_temperature <= TEMP_COLD)
		gg->health = POWER_SUPPLY_HEALTH_COLD;
	else if ((gg->health == POWER_SUPPLY_HEALTH_OVERHEAT &&
		  gg->rep_temperature <= TEMP_OVERHEAT_RECOVERY) ||
		 (gg->health == POWER_SUPPLY_HEALTH_COLD &&
		  gg->rep_temperature >= TEMP_COLD_RECOVERY) ||
		 gg->health == POWER_SUPPLY_HEALTH_UNKNOWN)
		gg->health = POWER_SUPPLY_HEALTH_GOOD;
}

/* STC31xx_Task() and the vendor's STC31xx_Work() */
static int stc3115_task(struct stc3115 *gg)
{
	int batt_temp;
	int ret;

	ret = stc3115_read_battery(gg);
	if (ret)
		return ret;
	ret = stc3115_read(gg, STC3115_REG_RAM, STC3115_RAM_SIZE, gg->ram);
	if (ret)
		return ret;
	if (!stc3115_ram_valid(gg)) {
		dev_warn(&gg->client->dev, "RAM lost its state, starting it again\n");
		stc3115_init_ram(gg);
		gg->ram[RAM_GG_STATUS] = STC3115_GG_INIT;
	}

	gg->online = !(gg->status & STC3115_ST_BATFAIL);
	if (!gg->online) {
		/* no battery: what the chip still measures, nothing else */
		if (gg->conv_counter > 0) {
			gg->rep_voltage = gg->voltage;
			gg->rep_soc = (gg->hrsoc * 10 + 256) / 512;
		}
		return 0;
	}

	if (!(gg->status & STC3115_ST_RUN)) {
		dev_warn(&gg->client->dev, "gauge stopped, restoring it\n");
		ret = stc3115_restore(gg);
		if (ret)
			return ret;
		gg->ram[RAM_GG_STATUS] = STC3115_GG_INIT;
	}

	gg->soc = stc3115_soc(gg->hrsoc);

	if (gg->ram[RAM_GG_STATUS] == STC3115_GG_INIT && gg->conv_counter > VCOUNT) {
		ret = stc3115_compensate_vm(gg, gg->temperature);
		if (ret)
			return ret;
		gg->last_temperature = gg->temperature;
		gg->avg_voltage = gg->voltage;
		gg->avg_current = gg->current_ma;
		gg->avg_temperature = gg->temperature;
		gg->avg_soc = stc3115_compensate_soc(gg, gg->soc, gg->temperature);
		gg->acc_voltage = gg->avg_voltage * AVGFILTER;
		gg->acc_current = gg->avg_current * AVGFILTER;
		gg->acc_temperature = gg->avg_temperature * AVGFILTER;
		gg->acc_soc = gg->avg_soc * AVGFILTER;
		gg->last_soc = gg->hrsoc;
		gg->last_vm = gg->vm_active;
		gg->ram[RAM_GG_STATUS] = STC3115_GG_RUNNING;
	}

	if (gg->ram[RAM_GG_STATUS] != STC3115_GG_RUNNING) {
		gg->rep_soc = stc3115_compensate_soc(gg, gg->soc, 250);
		gg->rep_voltage = gg->voltage;
		gg->rep_ocv = gg->ocv;
		gg->rep_current = 0;
		gg->rep_temperature = 250;
	} else {
		gg->soc = stc3115_compensate_soc(gg, gg->soc, gg->temperature);
		if (gg->avg_voltage < APP_MIN_VOLTAGE && gg->soc < MAX_SOC / 10)
			gg->soc = 0;
		else if (gg->avg_voltage < APP_MIN_VOLTAGE + 200)
			gg->soc = max(gg->soc * (gg->avg_voltage - APP_MIN_VOLTAGE) / 200, 0);

		stc3115_average(&gg->acc_voltage, &gg->avg_voltage, gg->voltage);
		stc3115_average(&gg->acc_current, &gg->avg_current, gg->current_ma);
		stc3115_average(&gg->acc_temperature, &gg->avg_temperature, gg->temperature);
		stc3115_average(&gg->acc_soc, &gg->avg_soc, gg->soc);

		ret = gg->vmode ? stc3115_vm_fsm(gg) : stc3115_mm_fsm(gg);
		if (ret)
			return ret;

		/* the vendor's late full compensation */
		if (gg->batt_state > BATT_IDLE && gg->soc >= 990 && gg->soc < 995 &&
		    gg->avg_current > 220) {
			gg->soc = 990;
			ret = stc3115_write_word(gg, STC3115_REG_SOC, 50688);
			if (ret)
				return ret;
		}

		gg->rep_soc = gg->soc;
		gg->rep_voltage = gg->voltage;
		gg->rep_current = gg->vmode ? 0 : gg->current_ma;
		gg->rep_temperature = gg->temperature;
		gg->rep_ocv = gg->ocv;
	}

	ram_put16(gg, RAM_HRSOC, gg->hrsoc);
	gg->ram[RAM_SOC] = (gg->soc + 5) / 10;
	ret = stc3115_write_ram(gg);
	if (ret)
		return ret;

	/*
	 * The thermistor only reports: the gauge above runs on the chip's own
	 * temperature, and goes on when the thermistor fails, which TEMP and
	 * HEALTH then return instead of another sensor's value
	 */
	if (gg->therm) {
		gg->therm_err = stc3115_read_thermistor(gg, &batt_temp);
		if (gg->therm_err)
			dev_err_ratelimited(&gg->client->dev, "battery thermistor read failed: %d\n",
					    gg->therm_err);
		else
			gg->rep_temperature = batt_temp;
	}
	if (!gg->therm_err)
		stc3115_update_health(gg);

	/* STC31xx_Work(): no 0 % below 1 % until the voltage agrees, 4 times */
	if (gg->rep_soc < 10) {
		if (gg->rep_voltage < 3400)
			gg->low_voltage_count++;
		else
			gg->low_voltage_count = 0;
		if (gg->low_voltage_count <= 3)
			gg->rep_soc = 10;
	}
	gg->valid = true;
	return 0;
}

/* What a change of tells userspace at once, not at its next periodic read */
struct stc3115_seen {
	int soc;	/* % */
	int temp;	/* C */
	int health;
	int therm_err;
	bool online;
};

static void stc3115_seen(struct stc3115 *gg, struct stc3115_seen *seen)
{
	seen->soc = gg->rep_soc / 10;
	seen->temp = gg->rep_temperature / 10;
	seen->health = gg->health;
	seen->therm_err = gg->therm_err;
	seen->online = gg->online;
}

static void stc3115_work(struct work_struct *work)
{
	struct stc3115 *gg = container_of(to_delayed_work(work), struct stc3115, work);
	struct stc3115_seen before, after;
	int ret;

	mutex_lock(&gg->lock);
	stc3115_seen(gg, &before);
	ret = stc3115_task(gg);
	stc3115_seen(gg, &after);
	mutex_unlock(&gg->lock);
	if (ret)
		dev_err_ratelimited(&gg->client->dev, "gauge update failed: %d\n", ret);
	else if (memcmp(&before, &after, sizeof(before)))
		power_supply_changed(gg->psy);
	queue_delayed_work(system_freezable_wq, &gg->work, POLL_INTERVAL);
}

static int stc3115_get_status(struct stc3115 *gg)
{
	union power_supply_propval val;

	if (!power_supply_get_property_from_supplier(gg->psy,
						     POWER_SUPPLY_PROP_STATUS, &val) &&
	    val.intval != POWER_SUPPLY_STATUS_UNKNOWN &&
	    val.intval != POWER_SUPPLY_STATUS_DISCHARGING)
		return val.intval;
	if (gg->rep_current > CHG_END_CURRENT)
		return POWER_SUPPLY_STATUS_CHARGING;
	return POWER_SUPPLY_STATUS_DISCHARGING;
}

static int stc3115_get_property(struct power_supply *psy,
				enum power_supply_property psp,
				union power_supply_propval *val)
{
	struct stc3115 *gg = power_supply_get_drvdata(psy);
	int ret = 0;

	mutex_lock(&gg->lock);
	if (!gg->valid && psp != POWER_SUPPLY_PROP_PRESENT &&
	    psp != POWER_SUPPLY_PROP_TECHNOLOGY) {
		/* before the first round: what a uevent skips, not a failure */
		ret = -ENODATA;
		goto out;
	}
	switch (psp) {
	case POWER_SUPPLY_PROP_STATUS:
		val->intval = stc3115_get_status(gg);
		break;
	case POWER_SUPPLY_PROP_PRESENT:
		val->intval = gg->online;
		break;
	case POWER_SUPPLY_PROP_HEALTH:
		if (gg->online && gg->therm_err)
			ret = gg->therm_err;
		else
			val->intval = gg->online ? gg->health : POWER_SUPPLY_HEALTH_UNKNOWN;
		break;
	case POWER_SUPPLY_PROP_TECHNOLOGY:
		val->intval = POWER_SUPPLY_TECHNOLOGY_LION;
		break;
	case POWER_SUPPLY_PROP_CAPACITY:
		val->intval = clamp((gg->rep_soc + 5) / 10, 0, 100);
		break;
	case POWER_SUPPLY_PROP_VOLTAGE_NOW:
		val->intval = gg->rep_voltage * 1000;
		break;
	case POWER_SUPPLY_PROP_VOLTAGE_OCV:
		val->intval = gg->rep_ocv * 1000;
		break;
	case POWER_SUPPLY_PROP_CURRENT_NOW:
		val->intval = gg->rep_current * 1000;
		break;
	case POWER_SUPPLY_PROP_CURRENT_AVG:
		val->intval = gg->avg_current * 1000;
		break;
	case POWER_SUPPLY_PROP_TEMP:
		if (gg->therm_err)
			ret = gg->therm_err;
		else
			val->intval = gg->rep_temperature;
		break;
	case POWER_SUPPLY_PROP_CHARGE_FULL_DESIGN:
		val->intval = gg->cnom * 1000;
		break;
	default:
		ret = -EINVAL;
	}
out:
	mutex_unlock(&gg->lock);
	return ret;
}

static const enum power_supply_property stc3115_props[] = {
	POWER_SUPPLY_PROP_STATUS,
	POWER_SUPPLY_PROP_PRESENT,
	POWER_SUPPLY_PROP_HEALTH,
	POWER_SUPPLY_PROP_TECHNOLOGY,
	POWER_SUPPLY_PROP_CAPACITY,
	POWER_SUPPLY_PROP_VOLTAGE_NOW,
	POWER_SUPPLY_PROP_VOLTAGE_OCV,
	POWER_SUPPLY_PROP_CURRENT_NOW,
	POWER_SUPPLY_PROP_CURRENT_AVG,
	POWER_SUPPLY_PROP_TEMP,
	POWER_SUPPLY_PROP_CHARGE_FULL_DESIGN,
};

static const struct power_supply_desc stc3115_desc = {
	.name		= "battery",
	.type		= POWER_SUPPLY_TYPE_BATTERY,
	.properties	= stc3115_props,
	.num_properties	= ARRAY_SIZE(stc3115_props),
	.get_property	= stc3115_get_property,
};

/* the thermistor's ADC channel and its <ADC 0.1C> table, both or neither */
static int stc3115_parse_thermistor(struct stc3115 *gg)
{
	struct device *dev = &gg->client->dev;
	u32 table[2 * THERM_MAX_POINTS];
	int n, i, ret;

	gg->therm = devm_iio_channel_get(dev, "temp");
	if (IS_ERR(gg->therm)) {
		ret = PTR_ERR(gg->therm);
		gg->therm = NULL;
		if (ret == -ENODEV && !device_property_present(dev, "st,thermistor-table"))
			return 0;
		return dev_err_probe(dev, ret, "no thermistor channel \"temp\"\n");
	}
	n = device_property_count_u32(dev, "st,thermistor-table");
	if (n < 4 || n % 2 || n > ARRAY_SIZE(table))
		return dev_err_probe(dev, -EINVAL,
				     "st,thermistor-table needs 2 to %d <ADC 0.1C> pairs\n",
				     THERM_MAX_POINTS);
	ret = device_property_read_u32_array(dev, "st,thermistor-table", table, n);
	if (ret)
		return dev_err_probe(dev, ret, "st,thermistor-table read failed\n");
	gg->therm_points = n / 2;
	for (i = 0; i < gg->therm_points; i++) {
		gg->therm_adc[i] = table[2 * i];
		gg->therm_temp[i] = (s32)table[2 * i + 1];
		if (i && gg->therm_adc[i] <= gg->therm_adc[i - 1])
			return dev_err_probe(dev, -EINVAL,
					     "st,thermistor-table ADC not rising at point %d\n", i);
	}
	return 0;
}

static int stc3115_parse_dt(struct stc3115 *gg)
{
	struct device *dev = &gg->client->dev;
	u32 rsense, v;
	int ret;

	gg->vmode = device_property_read_bool(dev, "st,voltage-mode");
	gg->adaptive = device_property_read_bool(dev, "st,adaptive");
	ret = device_property_read_u32(dev, "shunt-resistor-micro-ohms", &rsense);
	if (ret || rsense < 1000)
		return dev_err_probe(dev, -EINVAL, "no shunt-resistor-micro-ohms\n");
	gg->current_factor = CURRENT_FACTOR_X_R / (rsense / 1000);

	ret = device_property_read_u32(dev, "st,cc-cnf", &v);
	if (ret)
		return dev_err_probe(dev, ret, "no st,cc-cnf\n");
	gg->cc_cnf = v;
	ret = device_property_read_u32(dev, "st,vm-cnf", &v);
	if (ret)
		return dev_err_probe(dev, ret, "no st,vm-cnf\n");
	gg->vm_cnf = v;
	ret = device_property_read_u32(dev, "st,capacity-mah", &v);
	if (ret)
		return dev_err_probe(dev, ret, "no st,capacity-mah\n");
	gg->cnom = v;
	if (!device_property_read_u32(dev, "st,alarm-soc-percent", &v))
		gg->alm_soc = v;
	if (!device_property_read_u32(dev, "st,alarm-voltage-mv", &v))
		gg->alm_vbat = v;
	if (!device_property_read_u32(dev, "st,relax-current-ma", &v))
		gg->relax_current = v;

	ret = device_property_read_u8_array(dev, "st,ocv-offsets", (u8 *)gg->ocv_offset,
					    STC3115_OCVTAB_SIZE);
	if (ret)
		return dev_err_probe(dev, ret, "no 16 st,ocv-offsets\n");
	ret = device_property_read_u32_array(dev, "st,capacity-derating", (u32 *)gg->cap_derating,
					     NTEMP);
	if (ret)
		return dev_err_probe(dev, ret, "no 7 st,capacity-derating\n");
	return stc3115_parse_thermistor(gg);
}

/* STC31xx_Init() */
static int stc3115_hw_init(struct stc3115 *gg)
{
	struct device *dev = &gg->client->dev;
	const char *path;
	int status, ret;

	status = stc3115_status(gg);
	if (status < 0)
		return dev_err_probe(dev, status, "no STC3115 answers\n");
	ret = stc3115_read(gg, STC3115_REG_RAM, STC3115_RAM_SIZE, gg->ram);
	if (ret)
		return dev_err_probe(dev, ret, "RAM read failed\n");

	if (!stc3115_ram_valid(gg)) {
		stc3115_init_ram(gg);
		path = "RAM invalid, startup";
		ret = stc3115_startup(gg);
	} else {
		if (!gg->adaptive && ram_get16(gg, RAM_CC_CNF) != gg->cc_cnf) {
			/*
			 * Without the adaptive gains the characterisation's CC_cnf
			 * holds: what an adaptive run left goes back (on 21/10 it
			 * walked from 870 to 339 in a few hours here, clamped -9 %
			 * at every mode change). VM_cnf is the temperature
			 * compensation of the nominal one, redone at every start.
			 */
			dev_warn(dev, "CC_cnf back to the characterisation: %d -> %d\n",
				 ram_get16(gg, RAM_CC_CNF), gg->cc_cnf);
			ram_put16(gg, RAM_CC_CNF, gg->cc_cnf);
		}
		if (status & STC3115_ST_RST) {
			path = "chip reset, startup";
			ret = stc3115_startup(gg);
		} else {
			path = gg->ram[RAM_GG_STATUS] == STC3115_GG_RUNNING ?
			       "restore, state of charge from the RAM" : "restore";
			ret = stc3115_restore(gg);
		}
	}
	if (ret)
		return dev_err_probe(dev, ret, "%s failed\n", path);

	gg->ram[RAM_GG_STATUS] = STC3115_GG_INIT;
	ret = stc3115_write_ram(gg);
	if (ret)
		return dev_err_probe(dev, ret, "RAM write failed\n");
	gg->batt_state = BATT_IDLE;
	dev_info(dev, "id %#x, status %#06x, %s; RAM state of charge %d %%, CC %d VM %d; temperature from %s\n",
		 gg->id, status, path, gg->ram[RAM_SOC], ram_get16(gg, RAM_CC_CNF),
		 ram_get16(gg, RAM_VM_CNF), gg->therm ? "the thermistor" : "the chip");
	return 0;
}

static int stc3115_probe(struct i2c_client *client)
{
	struct power_supply_config cfg = {};
	struct stc3115 *gg;
	int ret;

	if (!i2c_check_functionality(client->adapter, I2C_FUNC_SMBUS_BYTE_DATA |
				     I2C_FUNC_SMBUS_WORD_DATA | I2C_FUNC_SMBUS_I2C_BLOCK))
		return -EOPNOTSUPP;

	gg = devm_kzalloc(&client->dev, sizeof(*gg), GFP_KERNEL);
	if (!gg)
		return -ENOMEM;
	gg->client = client;
	mutex_init(&gg->lock);

	ret = stc3115_parse_dt(gg);
	if (ret)
		return ret;
	ret = stc3115_hw_init(gg);
	if (ret)
		return ret;

	cfg.drv_data = gg;
	cfg.of_node = client->dev.of_node;
	gg->psy = devm_power_supply_register(&client->dev, &stc3115_desc, &cfg);
	if (IS_ERR(gg->psy))
		return dev_err_probe(&client->dev, PTR_ERR(gg->psy), "power supply register failed\n");

	ret = devm_delayed_work_autocancel(&client->dev, &gg->work, stc3115_work);
	if (ret)
		return ret;
	queue_delayed_work(system_freezable_wq, &gg->work, 0);
	return 0;
}

static const struct of_device_id stc3115_of_match[] = {
	{ .compatible = "st,stc3115" },
	{ }
};
MODULE_DEVICE_TABLE(of, stc3115_of_match);

static struct i2c_driver stc3115_driver = {
	.driver = {
		.name = "stc3115",
		.of_match_table = stc3115_of_match,
	},
	.probe = stc3115_probe,
};
module_i2c_driver(stc3115_driver);

MODULE_DESCRIPTION("STMicroelectronics STC3115 fuel gauge");
MODULE_LICENSE("GPL");
