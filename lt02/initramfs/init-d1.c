// SPDX-License-Identifier: GPL-2.0-only
/*
 * Stage D1 init for the SM-T210 (lt02wifi) 6.6 bring-up.
 *
 * The bootloader booted this kernel directly. The init proves the way back
 * without the buttons: it prints the kernel release and the boot guard state
 * (drivers/misc/lt02_bootguard.c), counts 30 s on the panel so the screen can
 * be read, then reboots with "recovery". That goes through the boot guard's
 * reboot notifier (PMIC 0xEF bit 0) and the watchdog restart
 * (arch/arm/mach-mmp/pxa988.c), so the tablet has to come back in TWRP. If
 * the reboot call returns, the error stays on the panel.
 *
 * No libc: raw ARM EABI system calls, built with -ffreestanding -nostdlib.
 */

#define NR_write		4
#define NR_open			5
#define NR_read			3
#define NR_close		6
#define NR_mount		21
#define NR_reboot		88
#define NR_uname		122
/* time64 calls: the time32 ones need CONFIG_COMPAT_32BIT_TIME */
#define NR_clock_gettime64	403
#define NR_clock_nanosleep64	407

#define O_RDONLY		0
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

#define LINUX_REBOOT_MAGIC1	0xfee1dead
#define LINUX_REBOOT_MAGIC2	672274793
#define LINUX_REBOOT_CMD_RESTART2	0xa1b2c3d4
#define WAIT_S			30

static void put_int(char *buf, unsigned int *pos, unsigned int cap, long v)
{
	if (v < 0) {
		put(buf, pos, cap, "-");
		v = -v;
	}
	put_uint(buf, pos, cap, (unsigned long)v);
}

/* "lt02-d1: " + a + b, one line to the RAM console and the panel */
static void say(long kmsg, long cons, const char *a, const char *b)
{
	char line[200];
	unsigned int pos = 0;

	put(line, &pos, sizeof(line), "lt02-d1: ");
	put(line, &pos, sizeof(line), a);
	put(line, &pos, sizeof(line), b);
	put(line, &pos, sizeof(line), "\n");
	line[pos] = '\0';
	emit(kmsg, cons, line);
}

void _start(void)
{
	static struct utsname uts;
	struct kernel_timespec two = { 2, 0 };
	char armed[16], num[40];
	unsigned int pos;
	long kmsg, cons, fd, n, r;
	int left;

	kmsg = sys(NR_open, (long)"/dev/kmsg", O_WRONLY, 0);
	cons = sys(NR_open, (long)"/dev/console", O_WRONLY, 0);
	say(kmsg, cons, "init alive, kernel ",
	    sys(NR_uname, (long)&uts, 0, 0) == 0 ? uts.release : "(uname failed)");

	r = sys4(NR_mount, (long)"sysfs", (long)"/sys", (long)"sysfs", 0);
	pos = 0;
	put_int(num, &pos, sizeof(num), r);
	num[pos] = '\0';
	if (r != 0)
		say(kmsg, cons, "mount sysfs failed: ", num);
	fd = sys(NR_open, (long)"/sys/module/lt02_bootguard/parameters/armed", O_RDONLY, 0);
	if (fd < 0) {
		say(kmsg, cons, "NO boot guard: a reset boots this kernel again", "");
	} else {
		n = sys(NR_read, fd, (long)armed, sizeof(armed) - 1);
		sys(NR_close, fd, 0, 0);
		armed[n > 0 ? n : 0] = '\0';
		if (n > 0 && armed[n - 1] == '\n')
			armed[n - 1] = '\0';
		say(kmsg, cons, "boot guard armed=", armed);
	}

	for (left = WAIT_S; left > 0; left -= 2) {
		pos = 0;
		put_uint(num, &pos, sizeof(num), (unsigned long)left);
		put(num, &pos, sizeof(num), " s");
		num[pos] = '\0';
		say(kmsg, cons, "reboot recovery in ", num);
		sys4(NR_clock_nanosleep64, CLOCK_MONOTONIC, 0, (long)&two, 0);
	}

	say(kmsg, cons, "reboot recovery now", "");
	r = sys4(NR_reboot, LINUX_REBOOT_MAGIC1, LINUX_REBOOT_MAGIC2,
		 LINUX_REBOOT_CMD_RESTART2, (long)"recovery");
	pos = 0;
	put_int(num, &pos, sizeof(num), r);
	num[pos] = '\0';
	for (;;) {
		say(kmsg, cons, "reboot returned ", num);
		sys4(NR_clock_nanosleep64, CLOCK_MONOTONIC, 0, (long)&two, 0);
	}
}
