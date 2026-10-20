/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Maps a framebuffer's channel layout (struct fb_var_screeninfo) to the
 * "format" string of a simple-framebuffer DT node. The table mirrors
 * SIMPLEFB_FORMATS in include/linux/platform_data/simplefb.h of the 6.6
 * tree; tools/test-fbinfo.sh checks both lists are the same.
 *
 * No libc, so fbinfo.c can stay free of any Android version's bionic.
 */
#ifndef LT02_FBFORMAT_H
#define LT02_FBFORMAT_H

struct fbformat_bits {
	unsigned int offset, length;
};

struct fbformat {
	const char *name;
	unsigned int bpp;
	struct fbformat_bits red, green, blue, transp;
};

static const struct fbformat fbformats[] = {
	{ "r5g6b5", 16, {11, 5}, {5, 6}, {0, 5}, {0, 0} },
	{ "r5g5b5a1", 16, {11, 5}, {6, 5}, {1, 5}, {0, 1} },
	{ "x1r5g5b5", 16, {10, 5}, {5, 5}, {0, 5}, {0, 0} },
	{ "a1r5g5b5", 16, {10, 5}, {5, 5}, {0, 5}, {15, 1} },
	{ "r8g8b8", 24, {16, 8}, {8, 8}, {0, 8}, {0, 0} },
	{ "x8r8g8b8", 32, {16, 8}, {8, 8}, {0, 8}, {0, 0} },
	{ "a8r8g8b8", 32, {16, 8}, {8, 8}, {0, 8}, {24, 8} },
	{ "x8b8g8r8", 32, {0, 8}, {8, 8}, {16, 8}, {0, 0} },
	{ "a8b8g8r8", 32, {0, 8}, {8, 8}, {16, 8}, {24, 8} },
	{ "x2r10g10b10", 32, {20, 10}, {10, 10}, {0, 10}, {0, 0} },
	{ "a2r10g10b10", 32, {20, 10}, {10, 10}, {0, 10}, {30, 2} },
};

static int fbformat_same(struct fbformat_bits a, struct fbformat_bits b)
{
	/* an absent channel may come with any offset */
	if (a.length == 0 && b.length == 0)
		return 1;
	return a.offset == b.offset && a.length == b.length;
}

/* Returns the simple-framebuffer name for the layout, or 0 if none fits. */
static const char *fbformat_name(unsigned int bpp, struct fbformat_bits red,
				 struct fbformat_bits green,
				 struct fbformat_bits blue,
				 struct fbformat_bits transp)
{
	unsigned int i;

	for (i = 0; i < sizeof(fbformats) / sizeof(fbformats[0]); i++) {
		const struct fbformat *f = &fbformats[i];

		if (f->bpp == bpp && fbformat_same(f->red, red) &&
		    fbformat_same(f->green, green) &&
		    fbformat_same(f->blue, blue) &&
		    fbformat_same(f->transp, transp))
			return f->name;
	}
	return 0;
}

#endif
