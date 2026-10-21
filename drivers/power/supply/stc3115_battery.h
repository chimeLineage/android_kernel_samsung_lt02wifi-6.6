/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * The arithmetic of the STC3115 driver, apart from it so a host test
 * (lt02/tools/test-stc3115-algo.sh in the lt02wifi tree) builds the same code
 * and compares it with the vendor's functions: plain C, no kernel types.
 */
#ifndef STC3115_BATTERY_H
#define STC3115_BATTERY_H

#define STC3115_NTEMP		7
#define STC3115_MAX_SOC		1000	/* 0.1 % */

/* the RAM's CRC8, polynomial 0x07 (calcCRC8()) */
static inline unsigned char stc3115_crc8(const unsigned char *data, int n)
{
	int crc = 0, i, j;

	for (i = 0; i < n; i++) {
		crc ^= data[i];
		for (j = 0; j < 8; j++) {
			crc <<= 1;
			if (crc & 0x100)
				crc ^= 7;
		}
	}
	return crc & 0xff;
}

/* a register value times a factor over 4096, rounded (conv()) */
static inline int stc3115_conv(int value, int factor)
{
	int v = (value * factor) >> 11;

	return (v + 1) / 2;
}

/* y at x on a table falling from tabx[0] (interpolate()) */
static inline int stc3115_interpolate(int x, const int *tabx, const int *taby)
{
	int i, y;

	if (x >= tabx[0])
		return taby[0];
	if (x <= tabx[STC3115_NTEMP - 1])
		return taby[STC3115_NTEMP - 1];
	for (i = 1; i < STC3115_NTEMP; i++)
		if (x > tabx[i])
			break;
	y = (taby[i - 1] - taby[i]) * (x - tabx[i]) * 2 / (tabx[i - 1] - tabx[i]);
	return (y + 1) / 2 + taby[i];
}

/* the 0.1 % state of charge from the 1/512 % register, low end stretched */
static inline int stc3115_soc(int hrsoc)
{
	int soc = (hrsoc * 10 + 256) / 512;

	if (soc < 5)
		return 0;
	if (soc < 30)
		return (soc - 5) * 30 / 25;
	return soc;
}

/* the capacity derating at temp (0.1 C) on a 0.1 % value (CompensateSOC()) */
static inline int stc3115_compensate_soc_at(int value, int temp, const int *temps,
					    const int *derating)
{
	int r = stc3115_interpolate(temp / 10, temps, derating);
	int v = (value - r) * STC3115_MAX_SOC * 2 / (STC3115_MAX_SOC - r);

	v = (v + 1) / 2;
	if (v < 0)
		return 0;
	return v > STC3115_MAX_SOC ? STC3115_MAX_SOC : v;
}

/*
 * The thermistor, as the vendor's sec_battery reads it: count samples with
 * the largest and the smallest left out (sec_bat_get_adc_data(), whose
 * "else if" can keep a sample from being both), then the ADC -> temperature
 * table, ascending in ADC, searched and interpolated as in
 * sec_bat_get_temperature_by_adc(). count is at least 3.
 */
static inline int stc3115_adc_average(const int *sample, int count)
{
	int max = 0, min = 0, total = 0, i;

	for (i = 0; i < count; i++) {
		if (i != 0) {
			if (sample[i] > max)
				max = sample[i];
			else if (sample[i] < min)
				min = sample[i];
		} else {
			max = sample[i];
			min = sample[i];
		}
		total += sample[i];
	}
	return (total - max - min) / (count - 2);
}

/* adc[] ascending, temp[] in 0.1 C */
static inline int stc3115_temp_by_adc(const int *adc, const int *temp, int n, int value)
{
	int low = 0, high = n - 1, mid;

	if (adc[0] >= value)
		return temp[0];
	if (adc[n - 1] <= value)
		return temp[n - 1];
	while (low <= high) {
		mid = (low + high) / 2;
		if (adc[mid] > value)
			high = mid - 1;
		else if (adc[mid] < value)
			low = mid + 1;
		else
			return temp[mid];
	}
	return temp[high] + (temp[low] - temp[high]) * (value - adc[high]) /
	       (adc[low] - adc[high]);
}

#endif
