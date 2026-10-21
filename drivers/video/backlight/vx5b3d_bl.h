/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * The brightness curve of the VX5B3D backlight on the Samsung SM-T210, apart
 * from the driver so a host test (lt02/tools/test-vx5b3d-curve.sh in the
 * lt02wifi tree) builds the same code: plain C, no kernel types.
 *
 * The vendor 3.4 (lt02_update_brightness(), lcd_tc35876x_boeot_wsvga_mipi.c)
 * maps the 0-255 level through two straight lines, 255 -> 235, 195 -> 135,
 * 20 -> 2 (backlight_table[2], panel_id=2 from the Sbl), and 1 to 19 to 1
 * (its third line, from 19 to 20, only ever gets 19), then multiplies by
 * 8000/1000 for the 5.9 kHz PWM whose period, 0x7f8 bridge clocks, it sets
 * for the 48.19 MHz LVDS clock.
 */
#ifndef VX5B3D_BL_H
#define VX5B3D_BL_H

#define VX5B3D_MAX_BRIGHTNESS	255
#define VX5B3D_PWM_PERIOD	0x7f8

static inline unsigned int vx5b3d_duty(unsigned int brightness)
{
	unsigned int level;

	if (brightness > VX5B3D_MAX_BRIGHTNESS)
		brightness = VX5B3D_MAX_BRIGHTNESS;

	if (brightness >= 195)
		level = (brightness - 195) * (235 - 135) / (255 - 195) + 135;
	else if (brightness >= 20)
		level = (brightness - 20) * (135 - 2) / (195 - 20) + 2;
	else if (brightness > 0)
		level = 1;
	else
		level = 0;

	return level * 8000 / 1000;
}

#endif
