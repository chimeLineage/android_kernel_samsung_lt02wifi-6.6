// SPDX-License-Identifier: GPL-2.0-only
/*
 * Prints what a running kernel reports about a framebuffer device: the
 * physical start and size, line length, resolution, pan offsets and the
 * channel layout, plus the matching simple-framebuffer "format" string.
 * Read-only: FBIOGET_FSCREENINFO and FBIOGET_VSCREENINFO only.
 *
 * usage: fbinfo [device]        default /dev/graphics/fb0, then /dev/fb0
 *
 * No libc (raw ARM EABI system calls), so the same binary runs on any
 * Android version the SM-T210 boots. Exit status 1 when the device cannot
 * be opened or queried, 3 when no simple-framebuffer format fits.
 */

#include "fbformat.h"

#define NR_exit		1
#define NR_write	4
#define NR_open		5
#define NR_ioctl	54

#define O_RDONLY	0
#define FBIOGET_VSCREENINFO	0x4600
#define FBIOGET_FSCREENINFO	0x4602

/* include/uapi/linux/fb.h, 32-bit ARM layout */
struct fb_fix_screeninfo {
	char id[16];
	unsigned long smem_start;
	unsigned int smem_len;
	unsigned int type, type_aux, visual;
	unsigned short xpanstep, ypanstep, ywrapstep;
	unsigned int line_length;
	unsigned long mmio_start;
	unsigned int mmio_len, accel;
	unsigned short capabilities;
	unsigned short reserved[2];
};

struct fb_bitfield {
	unsigned int offset, length, msb_right;
};

struct fb_var_screeninfo {
	unsigned int xres, yres, xres_virtual, yres_virtual;
	unsigned int xoffset, yoffset, bits_per_pixel, grayscale;
	struct fb_bitfield red, green, blue, transp;
	unsigned int rest[20];	/* nonstd ... colorspace, reserved[4] */
};

/* the ioctls copy the kernel's structs whole: the sizes must match */
_Static_assert(sizeof(struct fb_fix_screeninfo) == 68, "fb_fix_screeninfo");
_Static_assert(sizeof(struct fb_var_screeninfo) == 160, "fb_var_screeninfo");

static long sys(long nr, long a, long b, long c)
{
	register long r0 __asm__("r0") = a;
	register long r1 __asm__("r1") = b;
	register long r2 __asm__("r2") = c;
	register long r7 __asm__("r7") = nr;

	__asm__ volatile("svc #0"
			 : "+r"(r0)
			 : "r"(r1), "r"(r2), "r"(r7)
			 : "memory");
	return r0;
}

static char out[1024];
static unsigned int pos;

static void put(const char *s)
{
	while (*s && pos < sizeof(out) - 1)
		out[pos++] = *s++;
}

/*
 * Constant divisors only: the Cortex-A9 has no divide instruction in ARM
 * state and there is no libgcc to provide __aeabi_uidiv.
 */
static void put_num(unsigned long v, unsigned int base)
{
	char tmp[12];
	int i = 0;

	if (base == 16)
		put("0x");
	do {
		if (base == 16) {
			tmp[i++] = "0123456789abcdef"[v & 0xf];
			v >>= 4;
		} else {
			tmp[i++] = (char)('0' + v % 10);
			v /= 10;
		}
	} while (v);
	while (i && pos < sizeof(out) - 1)
		out[pos++] = tmp[--i];
}

static void field(const char *name, unsigned long v, unsigned int base)
{
	put(name);
	put(" ");
	put_num(v, base);
	put("\n");
}

static struct fbformat_bits bits(const char *name, struct fb_bitfield b)
{
	struct fbformat_bits f = { b.offset, b.length };

	put(name);
	put(" ");
	put_num(b.offset, 10);
	put("/");
	put_num(b.length, 10);
	if (b.msb_right)
		put(" msb_right");
	put("\n");
	return f;
}

static void __attribute__((noreturn)) flush_and_exit(int status)
{
	sys(NR_write, 1, (long)out, pos);
	sys(NR_exit, status, 0, 0);
	for (;;)
		;
}

void __attribute__((noreturn)) fbinfo_main(int argc, char **argv)
{
	static struct fb_fix_screeninfo fix;
	static struct fb_var_screeninfo var;
	const char *dev = argc > 1 ? argv[1] : "/dev/graphics/fb0";
	struct fbformat_bits r, g, b, t;
	const char *name;
	char id[17];
	unsigned int i;
	long fd = sys(NR_open, (long)dev, O_RDONLY, 0);

	if (fd < 0 && argc <= 1) {
		dev = "/dev/fb0";
		fd = sys(NR_open, (long)dev, O_RDONLY, 0);
	}
	put("device ");
	put(dev);
	put("\n");
	if (fd < 0) {
		put("error: open failed, errno ");
		put_num((unsigned long)-fd, 10);
		put("\n");
		flush_and_exit(1);
	}
	if (sys(NR_ioctl, fd, FBIOGET_FSCREENINFO, (long)&fix) < 0 ||
	    sys(NR_ioctl, fd, FBIOGET_VSCREENINFO, (long)&var) < 0) {
		put("error: FBIOGET_*SCREENINFO failed\n");
		flush_and_exit(1);
	}
	for (i = 0; i < 16 && fix.id[i]; i++)
		id[i] = fix.id[i];
	id[i] = '\0';
	put("id ");
	put(id);
	put("\n");
	field("smem_start", fix.smem_start, 16);
	field("smem_len", fix.smem_len, 10);
	field("line_length", fix.line_length, 10);
	field("xres", var.xres, 10);
	field("yres", var.yres, 10);
	field("xres_virtual", var.xres_virtual, 10);
	field("yres_virtual", var.yres_virtual, 10);
	field("xoffset", var.xoffset, 10);
	field("yoffset", var.yoffset, 10);
	field("bits_per_pixel", var.bits_per_pixel, 10);
	r = bits("red", var.red);
	g = bits("green", var.green);
	b = bits("blue", var.blue);
	t = bits("transp", var.transp);
	name = fbformat_name(var.bits_per_pixel, r, g, b, t);
	put("simplefb_format ");
	put(name ? name : "none");
	put("\n");
	flush_and_exit(name ? 0 : 3);
}

/* The kernel enters with sp at argc, argv[] after it. */
__asm__(".text\n"
	".global _start\n"
	"_start:\n"
	"	ldr r0, [sp]\n"
	"	add r1, sp, #4\n"
	"	bl fbinfo_main\n");
