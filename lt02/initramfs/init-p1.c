// SPDX-License-Identifier: GPL-2.0-only
/*
 * Stage P1 init for the SM-T210 (lt02wifi) 6.6 bring-up, the first step to postmarketOS: init-d8.c (register
 * dump, eMMC report, USB serial, watchdog, the heartbeat loop, reboot to the recovery at 300 s) run from the
 * boot.img ramdisk instead of a built-in initramfs. The Sbl loads the whole ramdisk at 0x01100000 but passes
 * "initrd=0x01100000,1m"; CONFIG_CMDLINE_INITRD_SIZE replaces that size (lt02/p1.config). lt02/build.sh puts a
 * 4 MiB filler in the archive and /p1-end after it, so /p1-end exists only if the whole ramdisk was unpacked;
 * this init says which, and copies the kernel's lines about the initrd from /dev/kmsg to the USB serial.
 *
 * No libc: raw ARM EABI system calls, built with -ffreestanding -nostdlib.
 */

#define NR_write		4
#define NR_open			5
#define NR_read			3
#define NR_close		6
#define NR_mount		21
#define NR_reboot		88
#define NR_mknod		14
#define NR_munmap		91
#define NR_mmap2		192
#define NR_clone		120
#define NR_kill			37
#define NR_wait4		114
#define NR_exit			1
#define SIGCHLD			17
#define SIGKILL			9
#define NR_uname		122
/* time64 calls: the time32 ones need CONFIG_COMPAT_32BIT_TIME */
#define NR_clock_gettime64	403
#define NR_clock_nanosleep64	407

#define O_RDONLY		0
#define O_WRONLY		1
#define O_RDWR			2
#define O_SYNC			04010000
#define O_NOCTTY		0400
#define O_NONBLOCK		04000
#define CLOCK_MONOTONIC		1

struct kernel_timespec {
	long long tv_sec;
	long long tv_nsec;
};

struct utsname {
	char sysname[65];
	char nodename[65];
	char release[65];
	char version[65];
	char machine[65];
	char domainname[65];
};

static long sys4(long nr, long a, long b, long c, long d)
{
	register long r0 __asm__("r0") = a;
	register long r1 __asm__("r1") = b;
	register long r2 __asm__("r2") = c;
	register long r3 __asm__("r3") = d;
	register long r7 __asm__("r7") = nr;

	__asm__ volatile("svc #0"
			 : "+r"(r0)
			 : "r"(r1), "r"(r2), "r"(r3), "r"(r7)
			 : "memory");
	return r0;
}

static long sys(long nr, long a, long b, long c)
{
	return sys4(nr, a, b, c, 0);
}

static unsigned int len(const char *s)
{
	unsigned int n = 0;

	while (s[n])
		n++;
	return n;
}

/* Appends s to buf at *pos, never past cap - 1. */
static void put(char *buf, unsigned int *pos, unsigned int cap, const char *s)
{
	while (*s && *pos < cap - 1)
		buf[(*pos)++] = *s++;
}

static void put_uint(char *buf, unsigned int *pos, unsigned int cap,
		     unsigned long v)
{
	char tmp[12];
	int i = 0;

	do {
		tmp[i++] = (char)('0' + v % 10);
		v /= 10;
	} while (v);
	while (i && *pos < cap - 1)
		buf[(*pos)++] = tmp[--i];
}

static long usb = -1;	/* /dev/ttyGS0 once the gadget is up */

static void emit(long kmsg, long cons, const char *line)
{
	unsigned int n = len(line);

	if (kmsg >= 0)
		sys(NR_write, kmsg, (long)line, n);
	if (cons >= 0)
		sys(NR_write, cons, (long)line, n);
	if (usb >= 0)
		sys(NR_write, usb, (long)line, n);
}

#define LINUX_REBOOT_MAGIC1	0xfee1dead
#define LINUX_REBOOT_MAGIC2	672274793
#define LINUX_REBOOT_CMD_RESTART2	0xa1b2c3d4
#define PROT_RW			3
#define MAP_SHARED		1
#define S_IFCHR			0020000

#define TIMERS1_PHYS		0xd4014000	/* lt02/HARDWARE.md */
#define GICD_PHYS		0xd1dff000
#define FB_PHYS			0x17000000	/* the panel scans it */
#define FB_STRIDE		4096
#define BEAT_X			900
#define BEAT_W			96
#define BEAT_H			48
#define BEAT_MS			60000	/* the heartbeat runs this long, then stops */
/* The watchdog: vendor addr-map.h, regs-mpmu.h:50 and cp_load/watchdog.h */
#define MPMU_PHYS		0xd4050000
#define MPMU_WDTPCR		0x200
#define MPMU_APRR		0x1020
#define MPMU_APRR_WDTR		0x10
#define CP_TIMERS2_PHYS		0xd4080000
#define TMR_WMER		0x64	/* bit 0 counts, bit 1 resets on match */
#define TMR_WMR			0x68
#define TMR_WVR			0x6c
#define TMR_WSR			0x70
#define TMR_WCR			0x98	/* writing 1 clears the counter */
#define TMR_WFAR		0x9c
#define TMR_WSAR		0xa0
#define WDT_COUNT		1
#define WDT_RESET		2
#define WDT_S			25	/* seconds without a clear before the reset */
/* arch/arm/mach-mmp/regs-timers.h */
#define TMR_TN_MM_0_0		0x04
#define TMR_SR0			0x34
#define TMR_IER0		0x40
#define TMR_CER			0x84
#define TMR_CVWR0		0xa4
#define TMR_CVWR1		0xa8
/* GIC distributor, SPI 0-31 = interrupts 32-63; the APB timer is SPI 13 */
#define GICD_ISENABLER1		0x104
#define GICD_ISPENDR1		0x204
#define GICD_ISACTIVER1		0x304
#define TIMER_SPI_BIT		(1u << 13)

static long sys6(long nr, long a, long b, long c, long d, long e, long f)
{
	register long r0 __asm__("r0") = a;
	register long r1 __asm__("r1") = b;
	register long r2 __asm__("r2") = c;
	register long r3 __asm__("r3") = d;
	register long r4 __asm__("r4") = e;
	register long r5 __asm__("r5") = f;
	register long r7 __asm__("r7") = nr;

	__asm__ volatile("svc #0"
			 : "+r"(r0)
			 : "r"(r1), "r"(r2), "r"(r3), "r"(r4), "r"(r5), "r"(r7)
			 : "memory");
	return r0;
}

/* The low n hex digits of v */
static void put_hexn(char *buf, unsigned int *pos, unsigned int cap, unsigned long v, int n)
{
	static const char digits[] = "0123456789abcdef";
	int shift;

	for (shift = 4 * (n - 1); shift >= 0; shift -= 4)
		if (*pos < cap - 1)
			buf[(*pos)++] = digits[(v >> shift) & 0xf];
}

static void put_hex(char *buf, unsigned int *pos, unsigned int cap, unsigned long v)
{
	put_hexn(buf, pos, cap, v, 8);
}

static unsigned long rd(volatile unsigned char *base, unsigned int off)
{
	return *(volatile unsigned long *)(base + off);
}

/* The counters are read through CVWR: request a capture, then read it back */
static unsigned long count(volatile unsigned char *base, unsigned int cvwr)
{
	unsigned long v = 0;
	int i;

	*(volatile unsigned long *)(base + cvwr) = 1;
	for (i = 0; i < 3; i++)
		v = rd(base, cvwr);
	return v;
}

/* The child: no system call after the mapping, only stores to the framebuffer */
static void heartbeat(long mem)
{
	static const unsigned long colours[] = {
		0xff0000ff, 0xff00ff00, 0xffff0000, 0xff00ffff, 0xffffff00, 0xffff00ff,
	};
	volatile unsigned long *fb;
	unsigned long v = 0, c;
	int x, y;
	long n;

	n = sys6(NR_mmap2, 0, FB_STRIDE * BEAT_H, PROT_RW, MAP_SHARED, mem, FB_PHYS >> 12);
	if (n > -4096L && n < 0)
		for (;;)
			;
	fb = (volatile unsigned long *)n;
	for (;;) {
		c = colours[(v >> 22) % 6];
		for (y = 0; y < BEAT_H; y++)
			for (x = BEAT_X; x < BEAT_X + BEAT_W; x++)
				fb[y * (FB_STRIDE / 4) + x] = c;
		v += 1 << 14;
	}
}

static void say(long kmsg, long cons, const char *a)
{
	emit(kmsg, cons, a);
}

static void wr(volatile unsigned char *base, unsigned int off, unsigned long v)
{
	*(volatile unsigned long *)(base + off) = v;
}

static unsigned long now_ms(void)
{
	struct kernel_timespec t;

	if (sys(NR_clock_gettime64, CLOCK_MONOTONIC, (long)&t, 0))
		return 0;
	return (unsigned long)t.tv_sec * 1000 + (unsigned long)t.tv_nsec / 1000000;
}

/* n / d by shift and subtract: the Cortex-A9 has no divide instruction, no libgcc here */
static unsigned long udiv(unsigned long n, unsigned long d)
{
	unsigned long q = 0;
	int bit;

	for (bit = 31; bit >= 0; bit--)
		if ((n >> bit) >= d) {
			n -= d << bit;
			q |= 1ul << bit;
		}
	return q;
}

/* Every watchdog register write takes the two-word key first */
static void wdt_wr(volatile unsigned char *wdt, unsigned int off, unsigned long v)
{
	wr(wdt, TMR_WFAR, 0xbaba);
	wr(wdt, TMR_WSAR, 0xeb10);
	wr(wdt, off, v);
}

/* The counter, read until two reads agree (the vendor reads it twice) */
static unsigned long wdt_count(volatile unsigned char *wdt)
{
	unsigned long a, b = rd(wdt, TMR_WVR);

	do {
		a = b;
		b = rd(wdt, TMR_WVR);
	} while (a != b);
	return b;
}

/*
 * Measures the counter's rate and arms the reset; returns the mapping to clear
 * it through, or 0 (and says why) when it stays unarmed.
 */
static volatile unsigned char *wdt_arm(long kmsg, long cons, long mem)
{
	volatile unsigned char *mpmu, *wdt;
	unsigned long t0, t1, c0, c1, rate, match;
	char line[160];
	unsigned int pos;
	long n;

	n = sys6(NR_mmap2, 0, 8192, PROT_RW, MAP_SHARED, mem, MPMU_PHYS >> 12);
	mpmu = n > -4096L && n < 0 ? 0 : (volatile unsigned char *)n;
	n = sys6(NR_mmap2, 0, 4096, PROT_RW, MAP_SHARED, mem, CP_TIMERS2_PHYS >> 12);
	wdt = n > -4096L && n < 0 ? 0 : (volatile unsigned char *)n;
	if (!mpmu || !wdt) {
		say(kmsg, cons, "lt02-p1: watchdog not armed: cannot map MPMU or CP_TIMERS2\n");
		return 0;
	}
	/* reset and enable its clock, as the vendor restart does (reset.c:345) */
	wr(mpmu, MPMU_WDTPCR, 0x7);
	rd(mpmu, MPMU_WDTPCR);
	wr(mpmu, MPMU_WDTPCR, 0x3);
	rd(mpmu, MPMU_WDTPCR);
	wr(mpmu, MPMU_APRR, rd(mpmu, MPMU_APRR) | MPMU_APRR_WDTR);
	wdt_wr(wdt, TMR_WMER, WDT_COUNT);
	wdt_wr(wdt, TMR_WCR, 1);
	t0 = now_ms();
	c0 = wdt_count(wdt);
	do
		t1 = now_ms();
	while (t1 - t0 < 250);
	c1 = wdt_count(wdt);
	rate = udiv(((c1 - c0) & 0xffff) * 1000, t1 - t0);
	pos = 0;
	put(line, &pos, sizeof(line), "lt02-p1: watchdog counts ");
	put_uint(line, &pos, sizeof(line), rate);
	put(line, &pos, sizeof(line), " ticks/s");
	if (!rate) {
		wdt_wr(wdt, TMR_WMER, 0);
		put(line, &pos, sizeof(line), ", not armed\n");
		line[pos] = '\0';
		say(kmsg, cons, line);
		return 0;
	}
	match = rate * WDT_S > 0xffff ? 0xffff : rate * WDT_S;
	wdt_wr(wdt, TMR_WMR, match);
	wdt_wr(wdt, TMR_WSR, 0);
	wdt_wr(wdt, TMR_WCR, 1);
	wdt_wr(wdt, TMR_WMER, WDT_COUNT | WDT_RESET);
	put(line, &pos, sizeof(line), ", armed: reset after ");
	put_uint(line, &pos, sizeof(line), udiv(match * 1000, rate));
	put(line, &pos, sizeof(line), " ms without a clear\n");
	line[pos] = '\0';
	say(kmsg, cons, line);
	return wdt;
}

/* A sysfs file into buf, without the trailing newline; its length, or -1 */
static long read_file(const char *path, char *buf, unsigned int cap)
{
	long fd, n;

	fd = sys(NR_open, (long)path, O_RDONLY, 0);
	if (fd < 0)
		return -1;
	n = sys(NR_read, fd, (long)buf, cap - 1);
	sys(NR_close, fd, 0, 0);
	if (n < 0)
		return -1;
	while (n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == '\r'))
		n--;
	buf[n] = '\0';
	return n;
}

/* The value of KEY= in a uevent file's text, or 0 */
static const char *uevent_value(const char *text, const char *key)
{
	const char *line = text, *k;

	while (*line) {
		for (k = key; *k && *line == *k; k++, line++)
			;
		if (!*k && *line == '=')
			return line + 1;
		while (*line && *line != '\n')
			line++;
		if (*line)
			line++;
	}
	return 0;
}

/* Appends one value of a uevent text, up to its newline */
static void put_line_of(char *buf, unsigned int *pos, unsigned int cap, const char *v)
{
	while (*v && *v != '\n' && *pos < cap - 1)
		buf[(*pos)++] = *v++;
}

/* The eMMC as the kernel sees it, read only, after the host has probed it */
static void storage(long kmsg, long cons)
{
	static const char *const chip[] = { "name", "fwrev", "manfid", "oemid", "date" };
	char line[200], path[64], val[600];
	const char *name;
	unsigned int pos, i, p;
	unsigned long t0;

	if (sys6(NR_mount, (long)"sysfs", (long)"/sys", (long)"sysfs", 0, 0, 0) != 0) {
		say(kmsg, cons, "lt02-p1: cannot mount sysfs, no eMMC report\n");
		return;
	}
	t0 = now_ms();
	while (read_file("/sys/block/mmcblk0/size", val, sizeof(val)) < 0) {
		if (now_ms() - t0 > 10000) {
			say(kmsg, cons, "lt02-p1: no mmcblk0 after 10 s\n");
			return;
		}
	}
	pos = 0;
	put(line, &pos, sizeof(line), "lt02-p1: emmc sectors=");
	put(line, &pos, sizeof(line), val);
	for (i = 0; i < sizeof(chip) / sizeof(chip[0]); i++) {
		put(line, &pos, sizeof(line), " ");
		put(line, &pos, sizeof(line), chip[i]);
		put(line, &pos, sizeof(line), "=");
		p = 0;
		put(path, &p, sizeof(path), "/sys/block/mmcblk0/device/");
		put(path, &p, sizeof(path), chip[i]);
		path[p] = '\0';
		put(line, &pos, sizeof(line), read_file(path, val, sizeof(val)) < 0 ? "?" : val);
	}
	put(line, &pos, sizeof(line), "\n");
	line[pos] = '\0';
	say(kmsg, cons, line);
	for (i = 1; i < 100; i++) {
		p = 0;
		put(path, &p, sizeof(path), "/sys/class/block/mmcblk0p");
		put_uint(path, &p, sizeof(path), i);
		put(path, &p, sizeof(path), "/uevent");
		path[p] = '\0';
		if (read_file(path, val, sizeof(val)) < 0)
			break;
		name = uevent_value(val, "PARTNAME");
		pos = 0;
		put(line, &pos, sizeof(line), "lt02-p1: part ");
		put_uint(line, &pos, sizeof(line), i);
		put(line, &pos, sizeof(line), " ");
		if (name)
			put_line_of(line, &pos, sizeof(line), name);
		else
			put(line, &pos, sizeof(line), "-");
		put(line, &pos, sizeof(line), " ");
		p -= sizeof("uevent") - 1;
		put(path, &p, sizeof(path), "size");
		path[p] = '\0';
		put(line, &pos, sizeof(line), read_file(path, val, sizeof(val)) < 0 ? "?" : val);
		put(line, &pos, sizeof(line), "\n");
		line[pos] = '\0';
		say(kmsg, cons, line);
	}
	pos = 0;
	put(line, &pos, sizeof(line), "lt02-p1: ");
	put_uint(line, &pos, sizeof(line), i - 1);
	put(line, &pos, sizeof(line), " partitions\n");
	line[pos] = '\0';
	say(kmsg, cons, line);
}

/* Waits up to 10 s for the serial gadget's tty; from then on every line goes there too */
static void usb_serial(long kmsg, long cons)
{
	unsigned long t0 = now_ms();
	long fd;

	for (;;) {
		fd = sys(NR_open, (long)"/dev/ttyGS0", O_WRONLY | O_NOCTTY | O_NONBLOCK, 0);
		if (fd >= 0)
			break;
		if (now_ms() - t0 > 10000) {
			say(kmsg, cons, "lt02-p1: no /dev/ttyGS0 after 10 s\n");
			return;
		}
	}
	usb = fd;
	say(kmsg, cons, "lt02-p1: USB serial up, lines also on /dev/ttyGS0\n");
}

struct reg {
	const char *name;
	unsigned long addr;
	unsigned long size;	/* bytes; 4 for a single register */
};

#define R(n, a)		{ n, a, 4 },
#define B(n, a, s)	{ n, a, s },
static const struct reg regs[] = {
#include "regs-d4.h"
};
#undef R
#undef B

/*
 * The dump child: one kernel log line per 32-bit register, blocks named
 * NAME+OFFSET (three hex digits, like lt02/tools/regs-twrp.sh), then a count
 * on the console too. A bus error ends the child here and nothing else.
 */
static void dump(long kmsg, long cons, long mem)
{
	char line[120];
	unsigned int pos, i;
	unsigned long off, addr, n = 0;
	long map;

	for (i = 0; i < sizeof(regs) / sizeof(regs[0]); i++) {
		for (off = 0; off < regs[i].size; off += 4) {
			addr = regs[i].addr + off;
			map = sys6(NR_mmap2, 0, 4096, PROT_RW, MAP_SHARED, mem, (long)(addr >> 12));
			pos = 0;
			put(line, &pos, sizeof(line), "lt02-p1: reg ");
			put(line, &pos, sizeof(line), regs[i].name);
			if (regs[i].size != 4) {
				put(line, &pos, sizeof(line), "+");
				put_hexn(line, &pos, sizeof(line), off, 3);
			}
			put(line, &pos, sizeof(line), " 0x");
			put_hex(line, &pos, sizeof(line), addr);
			if (map < 0 && map > -4096L) {
				put(line, &pos, sizeof(line), " mmap2 failed\n");
				line[pos] = '\0';
				emit(kmsg, -1, line);
				continue;
			}
			put(line, &pos, sizeof(line), " 0x");
			put_hex(line, &pos, sizeof(line),
				*(volatile unsigned long *)(map + (long)(addr & 0xfff)));
			put(line, &pos, sizeof(line), "\n");
			line[pos] = '\0';
			emit(kmsg, -1, line);
			sys(NR_munmap, map, 4096, 0);
			n++;
		}
	}
	pos = 0;
	put(line, &pos, sizeof(line), "lt02-p1: dumped ");
	put_uint(line, &pos, sizeof(line), n);
	put(line, &pos, sizeof(line), " registers\n");
	line[pos] = '\0';
	say(kmsg, cons, line);
	sys(NR_exit, 0, 0, 0);
}

/* Whether the archive arrived whole (lt02/build.sh puts /p1-end after the filler), and the kernel's own lines
 * about the initrd ("Trying to unpack", "junk", "Freeing initrd memory") from /dev/kmsg, so the PC on the USB
 * serial sees them too. */
static int has(const char *s, long n, const char *w)
{
	long i, j;

	for (i = 0; i < n; i++) {
		for (j = 0; w[j] && i + j < n && s[i + j] == w[j]; j++)
			;
		if (!w[j])
			return 1;
	}
	return 0;
}

static void ramdisk_report(long kmsg, long cons)
{
	char rec[400], val[24], line[240];
	unsigned int pos = 0;
	long fd, n, i, k;

	n = read_file("/p1-end", val, sizeof(val));
	put(line, &pos, sizeof(line), n > 0 ? "lt02-p1: ramdisk WHOLE, /p1-end says filler of " :
					      "lt02-p1: ramdisk CUT, no /p1-end\n");
	if (n > 0) {
		put(line, &pos, sizeof(line), val);
		put(line, &pos, sizeof(line), " bytes\n");
	}
	line[pos] = '\0';
	say(kmsg, cons, line);

	fd = sys(NR_open, (long)"/dev/kmsg", O_RDONLY | O_NONBLOCK, 0);
	if (fd < 0)
		return;
	for (k = 0; k < 4000; k++) {
		n = sys(NR_read, fd, (long)rec, sizeof(rec) - 1);
		if (n == -32)	/* EPIPE: a record was overwritten, the next read goes on */
			continue;
		if (n <= 0)
			break;
		rec[n] = '\0';
		for (i = 0; i < n && rec[i] != ';'; i++)
			;
		/* our own lines go to /dev/kmsg too: skip them, or each pass would read them back */
		if (i >= n || has(rec + i, n - i, "lt02-p1") ||
		    !(has(rec + i, n - i, "nitrd") || has(rec + i, n - i, "nitramfs") ||
		      has(rec + i, n - i, "Kernel command line")))
			continue;
		pos = 0;
		put(line, &pos, sizeof(line), "lt02-p1: kmsg");
		put(line, &pos, sizeof(line), rec + i + 1);
		if (line[pos - 1] != '\n' && pos < sizeof(line) - 1)
			line[pos++] = '\n';
		line[pos] = '\0';
		say(kmsg, cons, line);
	}
	sys(NR_close, fd, 0, 0);
}

void _start(void)
{
	struct kernel_timespec now;
	char line[240];
	unsigned int pos;
	long kmsg, cons, mem, n;
	volatile unsigned char *tmr = 0, *gicd = 0;
	unsigned long lines = 0, ms = 0;
	volatile unsigned long spin;
	volatile unsigned char *wdt = 0;
	long beat = 0;
	int status = 0;
	int chunk;

	n = sys6(NR_mount, (long)"devtmpfs", (long)"/dev", (long)"devtmpfs", 0, 0, 0);
	kmsg = sys(NR_open, (long)"/dev/kmsg", O_WRONLY, 0);
	cons = sys(NR_open, (long)"/dev/console", O_WRONLY, 0);
	say(kmsg, cons, "lt02-p1: init alive, register dump, eMMC report, USB serial, watchdog, then the D3 loop with the heartbeat for 60 s only\n");
	if (n != 0)
		say(kmsg, cons, "lt02-p1: devtmpfs mount failed, no USB serial\n");

	n = sys(NR_mknod, (long)"/dev/mem", S_IFCHR | 0600, (1 << 8) | 1);
	mem = sys(NR_open, (long)"/dev/mem", O_RDWR | O_SYNC, 0);
	if (mem >= 0) {
		n = sys6(NR_mmap2, 0, 4096, PROT_RW, MAP_SHARED, mem, TIMERS1_PHYS >> 12);
		if (n > -4096L && n < 0)
			n = 0;
		tmr = (volatile unsigned char *)n;
		n = sys6(NR_mmap2, 0, 4096, PROT_RW, MAP_SHARED, mem, GICD_PHYS >> 12);
		if (n > -4096L && n < 0)
			n = 0;
		gicd = (volatile unsigned char *)n;
	}
	if (!tmr || !gicd)
		say(kmsg, cons, "lt02-p1: /dev/mem mapping failed, only time and count\n");
	if (mem >= 0) {
		n = sys(NR_clone, SIGCHLD, 0, 0);
		if (n == 0)
			dump(kmsg, cons, mem);
		if (n > 0 && sys4(NR_wait4, n, (long)&status, 0, 0) == n && status != 0) {
			pos = 0;
			put(line, &pos, sizeof(line), "lt02-p1: dump child ended with status 0x");
			put_hex(line, &pos, sizeof(line), (unsigned long)status);
			put(line, &pos, sizeof(line), " (a signal in the low bits: a register faulted)\n");
			line[pos] = '\0';
			say(kmsg, cons, line);
		} else if (n <= 0) {
			say(kmsg, cons, "lt02-p1: fork failed, no register dump\n");
		}
		storage(kmsg, cons);
		usb_serial(kmsg, cons);
		ramdisk_report(kmsg, cons);
		wdt = wdt_arm(kmsg, cons, mem);
		beat = sys(NR_clone, SIGCHLD, 0, 0);
		if (beat == 0)
			heartbeat(mem);
		say(kmsg, cons, beat > 0 ? "lt02-p1: heartbeat child running\n"
					: "lt02-p1: fork failed, no heartbeat\n");
	}

	while (ms < 300000 && lines < 400) {
		if (beat > 0 && ms >= BEAT_MS) {
			sys(NR_kill, beat, SIGKILL, 0);
			sys4(NR_wait4, beat, (long)&status, 0, 0);
			beat = 0;
			say(kmsg, cons, "lt02-p1: heartbeat stopped, no memory traffic from now on\n");
		}
		for (chunk = 0; chunk < 12; chunk++) {
			for (spin = 0; spin < 10000000; spin++)
				;
			if (wdt)
				wdt_wr(wdt, TMR_WCR, 1);
		}
		lines++;
		ms = 0;
		if (sys(NR_clock_gettime64, CLOCK_MONOTONIC, (long)&now, 0) == 0)
			ms = (unsigned long)now.tv_sec * 1000 + (unsigned long)now.tv_nsec / 1000000;
		pos = 0;
		put(line, &pos, sizeof(line), "lt02-p1: #");
		put_uint(line, &pos, sizeof(line), lines);
		put(line, &pos, sizeof(line), beat > 0 ? " hb=1" : " hb=0");
		put(line, &pos, sizeof(line), " t=");
		put_uint(line, &pos, sizeof(line), ms);
		put(line, &pos, sizeof(line), "ms");
		if (tmr && gicd) {
			put(line, &pos, sizeof(line), " t0=");
			put_hex(line, &pos, sizeof(line), count(tmr, TMR_CVWR0));
			put(line, &pos, sizeof(line), " m0=");
			put_hex(line, &pos, sizeof(line), rd(tmr, TMR_TN_MM_0_0));
			put(line, &pos, sizeof(line), " cer=");
			put_uint(line, &pos, sizeof(line), rd(tmr, TMR_CER));
			put(line, &pos, sizeof(line), " ier=");
			put_uint(line, &pos, sizeof(line), rd(tmr, TMR_IER0));
			put(line, &pos, sizeof(line), " sr=");
			put_uint(line, &pos, sizeof(line), rd(tmr, TMR_SR0));
			put(line, &pos, sizeof(line), " t1=");
			put_hex(line, &pos, sizeof(line), count(tmr, TMR_CVWR1));
			put(line, &pos, sizeof(line), " gic e/p/a=");
			put_uint(line, &pos, sizeof(line), !!(rd(gicd, GICD_ISENABLER1) & TIMER_SPI_BIT));
			put(line, &pos, sizeof(line), "/");
			put_uint(line, &pos, sizeof(line), !!(rd(gicd, GICD_ISPENDR1) & TIMER_SPI_BIT));
			put(line, &pos, sizeof(line), "/");
			put_uint(line, &pos, sizeof(line), !!(rd(gicd, GICD_ISACTIVER1) & TIMER_SPI_BIT));
		}
		put(line, &pos, sizeof(line), "\n");
		line[pos] = '\0';
		say(kmsg, cons, line);
	}

	say(kmsg, cons, "lt02-p1: reboot recovery now\n");
	n = sys4(NR_reboot, LINUX_REBOOT_MAGIC1, LINUX_REBOOT_MAGIC2,
		 LINUX_REBOOT_CMD_RESTART2, (long)"recovery");
	for (;;)
		say(kmsg, cons, "lt02-p1: reboot returned\n");
}
