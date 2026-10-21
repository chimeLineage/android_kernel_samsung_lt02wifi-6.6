#!/bin/bash
# Gate test of the STC3115 driver's arithmetic, offline: builds
# drivers/power/supply/stc3115_battery.h, the header the driver includes,
# next to the vendor's own functions cut out of its source (calcCRC8, conv,
# interpolate and CompensateSOC of drivers/battery/stc3115_fuelgauge.c in the
# 17.1 kernel/samsung/lt02, with TEMPCOMP_SOC as its header sets it) and
# compares them over their whole input ranges: every register value through
# both conversion factors, every temperature through both tables, every
# state of charge at every temperature, the low end remap of STC31xx_Task()
# for every 1/512 % value, and the CRC of random RAM images and of the one
# read from the tablet on 21/10 (CRC over all 16 bytes is 0); and the battery
# thermistor as sec_battery reads it (sec_bat_get_adc_data() and the table
# search of sec_bat_get_temperature_by_adc() in drivers/battery/
# sec_battery.c, cut out the same way) over random sample sets and every
# ADC value of lt02_temp_table's range, with TWRP's 262 mV -> 27.4 C of 21/10.
# usage: lt02/tools/test-stc3115-algo.sh   (env V: the vendor kernel tree)
set -u
K=$(cd "$(dirname "$0")/../.." && pwd)
V=${V:-$HOME/Arquivo/Android/lt02wifi/src/lineage-17.1/kernel/samsung/lt02}
F=$V/drivers/battery/stc3115_fuelgauge.c
B=$V/drivers/battery/sec_battery.c
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
[ -f "$F" ] && [ -f "$B" ] || { echo "FALHA no vendor source: $F or $B"; exit 1; }

# a function of the vendor file, from its first line to the first "}" alone
corta() { awk -v f="$1" 'index($0, f) == 1 {p = 1} p {print} p && /^}$/ {exit}' "$F"; }
for f in 'static int calcCRC8(' 'static int conv(' 'static int interpolate(' 'static int CompensateSOC('; do
    corta "$f" | grep -q . || { echo "FALHA $f not found in $F"; exit 1; }
done
# sec_bat_get_adc_data() with adc_read() on an array and no lock
adcdata() { awk 'index($0, "static int sec_bat_get_adc_data(") == 1 {p = 1} p {print} p && /^}$/ {exit}' "$B" \
    | grep -v mutex_ | sed 's/adc_read(battery->pdata, adc_ch)/amostra[i]/'; }
# the table search of sec_bat_get_temperature_by_adc(), from its first "if" to the label
tabela() { awk '/if \(temp_adc_table\[0\].adc >= temp_adc\) \{/ {p = 1} p {print} /^temp_by_adc_goto:/ {exit}' "$B"; }
adcdata | grep -q 'amostra\[i\]' || { echo "FALHA sec_bat_get_adc_data not cut out of $B"; exit 1; }
tabela | grep -q '^temp_by_adc_goto:' || { echo "FALHA the temperature table search not cut out of $B"; exit 1; }
# the remap this test repeats must still be the vendor's
grep -q 'BattData.SOC = (BattData.SOC - 5) \* 30 / 25;' "$F" \
    || { echo "FALHA the vendor's low end remap changed"; exit 1; }

{
cat <<'EOF'
#include <stdio.h>
#include <stdlib.h>
#define TEMPCOMP_SOC
#define NTEMP 7
#define MAX_SOC 1000
static const int TempTable[NTEMP] = {60, 40, 25, 10, 0, -10, -20};
static struct { int CapacityDerating[NTEMP]; } BattData;
EOF
corta 'static int calcCRC8('
corta 'static int conv('
corta 'static int interpolate('
corta 'static int CompensateSOC('
cat <<'EOF'
struct sec_battery_info { int unused; };
static int amostra[16];
EOF
adcdata
cat <<'EOF'
typedef struct { int adc; int temperature; } sec_bat_adc_table_data_t;
static int vendor_temp(const sec_bat_adc_table_data_t *temp_adc_table, int temp_adc_table_size,
		       int temp_adc)
{
	int temp = 0, low = 0, high = 0, mid = 0;
EOF
tabela
cat <<'EOF'
	return temp;
}
#include "stc3115_battery.h"

static int vendor_soc(int hrsoc)
{
	int soc = (hrsoc * 10 + 256) / 512;

	if (soc < 5)
		soc = 0;
	else if (soc < 30)
		soc = (soc - 5) * 30 / 25;
	return soc;
}

static int falhas;
#define EQ(what, a, b, fmt, ...) do { if ((a) != (b)) { if (falhas++ < 10) \
	printf("FALHA %s: %d != %d at " fmt "\n", what, (a), (b), __VA_ARGS__); } } while (0)

int main(void)
{
	static const int vm[NTEMP] = { 85, 90, 100, 160, 320, 440, 840 };
	static const int der[NTEMP] = { 0, 0, 0, 10, 20, 50, 80 };
	unsigned char tablet[16] = { 0xa9, 0x53, 0x00, 0x9e, 0x66, 0x03, 0x9d, 0x01,
				     0x4f, 0x49, 0x00, 0x00, 0x00, 0x00, 0x00, 0x45 };
	unsigned char ram[16];
	int i, j, v, t;

	for (i = 0; i < NTEMP; i++)
		BattData.CapacityDerating[i] = der[i];

	EQ("crc of the tablet's RAM", stc3115_crc8(tablet, 16), 0, "%s", "21/10");
	srand(21);
	for (i = 0; i < 100000; i++) {
		for (j = 0; j < 16; j++)
			ram[j] = rand() & 0xff;
		EQ("crc", stc3115_crc8(ram, 15), calcCRC8(ram, 15), "image %d", i);
	}
	printf("ok    crc8: the tablet's RAM and 100000 random images\n");

	for (v = -8192; v < 8192; v++) {
		EQ("conv voltage", stc3115_conv(v, 9011), conv(v, 9011), "%d", v);
		EQ("conv current", stc3115_conv(v, 2408), conv(v, 2408), "%d", v);
	}
	printf("ok    conv: every 14-bit value, voltage and current factors\n");

	for (t = -60; t <= 90; t++) {
		EQ("interpolate vm", stc3115_interpolate(t, TempTable, vm),
		   interpolate(t, NTEMP, TempTable, vm), "%d C", t);
		EQ("interpolate derating", stc3115_interpolate(t, TempTable, der),
		   interpolate(t, NTEMP, TempTable, der), "%d C", t);
	}
	printf("ok    interpolate: -60 to 90 C, both tables\n");

	for (v = 0; v <= 1000; v++)
		for (t = -400; t <= 800; t += 5)
			EQ("compensate", stc3115_compensate_soc_at(v, t, TempTable, der),
			   CompensateSOC(v, t), "soc %d", v);
	printf("ok    compensate: every 0.1 %% from 0 to 100 %%, -40 to 80 C\n");

	for (v = 0; v <= 51200; v++)
		EQ("soc remap", stc3115_soc(v), vendor_soc(v), "hrsoc %d", v);
	printf("ok    soc: every 1/512 %% value\n");

	{
		/* lt02_temp_table, board-lt02-battery.c:52 */
		static const sec_bat_adc_table_data_t lt02[] = {
			{64, 700}, {69, 670}, {82, 640}, {87, 620}, {93, 600}, {97, 580},
			{108, 550}, {123, 500}, {146, 440}, {157, 420}, {169, 400},
			{233, 300}, {343, 200}, {498, 100}, {692, 20}, {753, 0},
			{819, -20}, {875, -40}, {930, -50}, {1010, -70} };
		int n = sizeof(lt02) / sizeof(lt02[0]), adc[32], tmp[32], k;
		struct sec_battery_info b;

		for (k = 0; k < n; k++) {
			adc[k] = lt02[k].adc;
			tmp[k] = lt02[k].temperature;
		}
		EQ("TWRP 262 mV", stc3115_temp_by_adc(adc, tmp, n, 262), 274, "%s", "21/10");
		for (v = 0; v <= 1100; v++)
			EQ("thermistor table", stc3115_temp_by_adc(adc, tmp, n, v),
			   vendor_temp(lt02, n, v), "%d mV", v);
		for (i = 0; i < 200000; i++) {
			for (k = 0; k < 5; k++)
				amostra[k] = rand() % 1400;
			EQ("adc average", stc3115_adc_average(amostra, 5),
			   sec_bat_get_adc_data(&b, 0, 5), "set %d", i);
		}
		/* a sample both largest and smallest so far: the vendor's else if */
		amostra[0] = 5; amostra[1] = 9; amostra[2] = 1; amostra[3] = 9; amostra[4] = 1;
		EQ("adc average ties", stc3115_adc_average(amostra, 5),
		   sec_bat_get_adc_data(&b, 0, 5), "%s", "ties");
		printf("ok    thermistor: 262 mV -> 27.4 C, every mV 0-1100, 200000 sample sets\n");
	}

	printf(falhas ? "test-stc3115-algo: %d failed\n" : "test-stc3115-algo: all passed\n", falhas);
	return falhas != 0;
}
EOF
} > "$T/t.c"
cc -Wall -Wno-unused-function -I "$K/drivers/power/supply" -o "$T/t" "$T/t.c" || { echo "FALHA build"; exit 1; }
"$T/t"
