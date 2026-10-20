// SPDX-License-Identifier: GPL-2.0-only
/*
 * Stage D2 init for the SM-T210 (lt02wifi) 6.6 bring-up: what the CPU and the
 * clock event look like when the D1 kernel freezes (at random 10 to 25 s in,
 * with or without WFI).
 *
 * It never sleeps: a busy loop prints a line about every half second with the
 * loop count, CLOCK_MONOTONIC and, read through /dev/mem, the APB timer 0
 * (count, match, enable, interrupt enable, status), the free running timer 1
 * and the GIC pending/active/enable bits of the timer interrupt (SPI 13). If the
 * lines stop, the CPU itself froze; if they go on with the time or the timer
 * stuck, the clock event is lost, and the registers say how. After 120 s of
 * CLOCK_MONOTONIC (or 400 lines) it reboots into the recovery, like D1.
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
#define NR_mmap2		192
#define NR_uname		122
/* time64 calls: the time32 ones need CONFIG_COMPAT_32BIT_TIME */
#define NR_clock_gettime64	403
#define NR_clock_nanosleep64	407

#define O_RDONLY		0
#define O_WRONLY		1
#define O_RDWR			2
#define O_SYNC			04010000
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

static void emit(long kmsg, long cons, const char *line)
{
	unsigned int n = len(line);

	if (kmsg >= 0)
		sys(NR_write, kmsg, (long)line, n);
	if (cons >= 0)
		sys(NR_write, cons, (long)line, n);
}

#define LINUX_REBOOT_MAGIC1	0xfee1dead
#define LINUX_REBOOT_MAGIC2	672274793
#define LINUX_REBOOT_CMD_RESTART2	0xa1b2c3d4
#define PROT_RW			3
#define MAP_SHARED		1
#define S_IFCHR			0020000

#define TIMERS1_PHYS		0xd4014000	/* lt02/HARDWARE.md */
#define GICD_PHYS		0xd1dff000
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

static void put_hex(char *buf, unsigned int *pos, unsigned int cap, unsigned long v)
{
	static const char digits[] = "0123456789abcdef";
	int shift;

	for (shift = 28; shift >= 0; shift -= 4)
		if (*pos < cap - 1)
			buf[(*pos)++] = digits[(v >> shift) & 0xf];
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

static void say(long kmsg, long cons, const char *a)
{
	emit(kmsg, cons, a);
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

	kmsg = sys(NR_open, (long)"/dev/kmsg", O_WRONLY, 0);
	cons = sys(NR_open, (long)"/dev/console", O_WRONLY, 0);
	say(kmsg, cons, "lt02-d2: init alive, busy loop with the timer and GIC state\n");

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
		say(kmsg, cons, "lt02-d2: /dev/mem mapping failed, only time and count\n");

	while (ms < 120000 && lines < 400) {
		for (spin = 0; spin < 60000000; spin++)
			;
		lines++;
		ms = 0;
		if (sys(NR_clock_gettime64, CLOCK_MONOTONIC, (long)&now, 0) == 0)
			ms = (unsigned long)now.tv_sec * 1000 + (unsigned long)now.tv_nsec / 1000000;
		pos = 0;
		put(line, &pos, sizeof(line), "lt02-d2: #");
		put_uint(line, &pos, sizeof(line), lines);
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

	say(kmsg, cons, "lt02-d2: reboot recovery now\n");
	n = sys4(NR_reboot, LINUX_REBOOT_MAGIC1, LINUX_REBOOT_MAGIC2,
		 LINUX_REBOOT_CMD_RESTART2, (long)"recovery");
	for (;;)
		say(kmsg, cons, "lt02-d2: reboot returned\n");
}
