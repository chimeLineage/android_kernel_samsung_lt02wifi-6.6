#!/bin/bash
# Gate test of the VX5B3D backlight curve, offline: builds
# drivers/video/backlight/vx5b3d_bl.h, the header the driver includes, for the
# host and checks it against the vendor's formula (lt02_update_brightness(),
# lcd_tc35876x_boeot_wsvga_mipi.c of the 3.4, backlight_table[2]) worked out
# by hand at its breakpoints and in between: 0 is off, 1 to 19 give the dim
# level, 20, 195 and 255 land on 2, 135 and 235 (times 8 for the 0x7f8 PWM
# period), the curve never falls as the level rises, never passes the period,
# and a level above 255 is held at 255.
# usage: lt02/tools/test-vx5b3d-curve.sh
set -u
K=$(cd "$(dirname "$0")/../.." && pwd)
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
cat > "$T/t.c" <<'EOF'
#include <stdio.h>
#include "vx5b3d_bl.h"

static int falhas;

static void eq(unsigned int b, unsigned int want, const char *why)
{
	unsigned int got = vx5b3d_duty(b);

	if (got == want) {
		printf("ok    %u -> %u (%s)\n", b, got, why);
	} else {
		printf("FALHA %u -> %u, want %u (%s)\n", b, got, want, why);
		falhas++;
	}
}

int main(void)
{
	unsigned int b, prev = 0;

	eq(0, 0, "off");
	eq(1, 8, "dim");
	eq(19, 8, "dim, the vendor's DIM_BRIGHTNESS_LEVEL");
	eq(20, 16, "low 2 x 8");
	/* (100 - 20) * 133 / 175 + 2 = 62 */
	eq(100, 62 * 8, "low line");
	eq(194, (174 * 133 / 175 + 2) * 8, "end of the low line");
	eq(195, 135 * 8, "mid 135 x 8, the vendor's default");
	/* (225 - 195) * 100 / 60 + 135 = 185 */
	eq(225, 185 * 8, "high line");
	eq(255, 235 * 8, "max 235 x 8");
	eq(256, 235 * 8, "held at 255");
	eq(4096, 235 * 8, "held at 255");
	for (b = 0; b <= VX5B3D_MAX_BRIGHTNESS; b++) {
		unsigned int d = vx5b3d_duty(b);

		if (d < prev || d > VX5B3D_PWM_PERIOD) {
			printf("FALHA %u -> %u after %u (falls, or over the period)\n", b, d, prev);
			falhas++;
		}
		prev = d;
	}
	printf(falhas ? "test-vx5b3d-curve: %d failed\n" : "test-vx5b3d-curve: all passed\n", falhas);
	return falhas != 0;
}
EOF
cc -Wall -Wextra -Werror -I "$K/drivers/video/backlight" -o "$T/t" "$T/t.c" || { echo "FALHA build"; exit 1; }
"$T/t"
