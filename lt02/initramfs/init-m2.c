// SPDX-License-Identifier: GPL-2.0-only
/*
 * Stage M2 init for the SM-T210 (lt02wifi) 6.6 bring-up.
 *
 * Same program as init-m1.c, with its own tag. Proves that the kernel
 * reaches userspace and that time advances on the clock this kernel turned
 * on itself (the APB timer through the PXA988 clock driver): one line with
 * the kernel release, then one line every 2 s with the CLOCK_MONOTONIC
 * seconds, to /dev/kmsg (lands in ramoops, read back as /proc/last_kmsg by
 * the vendor kernel) and to /dev/console (the panel). It never exits: a
 * reset ends the run.
 *
 * No libc: raw ARM EABI system calls, built with -ffreestanding -nostdlib.
 */

#define NR_write		4
#define NR_open			5
#define NR_uname		122
/* time64 calls: the time32 ones need CONFIG_COMPAT_32BIT_TIME */
#define NR_clock_gettime64	403
#define NR_clock_nanosleep64	407

#define O_WRONLY		1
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

void _start(void)
{
	static struct utsname uts;
	struct kernel_timespec now, two = { 2, 0 };
	char line[160];
	unsigned int pos;
	long kmsg = sys(NR_open, (long)"/dev/kmsg", O_WRONLY, 0);
	long cons = sys(NR_open, (long)"/dev/console", O_WRONLY, 0);

	pos = 0;
	put(line, &pos, sizeof(line), "lt02-m2: init alive, kernel ");
	if (sys(NR_uname, (long)&uts, 0, 0) == 0)
		put(line, &pos, sizeof(line), uts.release);
	else
		put(line, &pos, sizeof(line), "(uname failed)");
	put(line, &pos, sizeof(line), "\n");
	line[pos] = '\0';
	emit(kmsg, cons, line);

	for (;;) {
		sys4(NR_clock_nanosleep64, CLOCK_MONOTONIC, 0, (long)&two, 0);
		pos = 0;
		put(line, &pos, sizeof(line), "lt02-m2: t=");
		if (sys(NR_clock_gettime64, CLOCK_MONOTONIC, (long)&now, 0) == 0)
			put_uint(line, &pos, sizeof(line), (unsigned long)now.tv_sec);
		else
			put(line, &pos, sizeof(line), "?");
		put(line, &pos, sizeof(line), " s\n");
		line[pos] = '\0';
		emit(kmsg, cons, line);
	}
}
