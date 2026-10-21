// SPDX-License-Identifier: GPL-2.0-only
/*
 * ueventmon: prints the kernel's uevents for N seconds, one line each
 * ("ACTION@DEVPATH SUBSYSTEM=..."), for what keeps waking an Android that
 * tries to suspend (the NETLINK wakeup source, 21/10). Android has no
 * udevadm. Reads NETLINK_KOBJECT_UEVENT group 1 with a receive timeout.
 *
 * usage: ueventmon SECONDS    (exit 1 on a socket failure)
 *
 * No libc, raw ARM EABI system calls, like regread.c:
 * clang --target=armv7a-linux-gnueabihf -marm -O2 -ffreestanding
 *       -fno-stack-protector -nostdlib -static -fuse-ld=lld -o ueventmon ueventmon.c
 */

#define NR_exit		1
#define NR_write	4
#define NR_time		13
#define NR_socket	281
#define NR_bind		282
#define NR_recv		291
#define NR_setsockopt	294
#define AF_NETLINK	16
#define SOCK_DGRAM	2
#define NETLINK_KOBJECT_UEVENT	15
#define SOL_SOCKET	1
#define SO_RCVTIMEO	20

struct sockaddr_nl {
	unsigned short nl_family, nl_pad;
	unsigned int nl_pid, nl_groups;
};

struct timeval {
	long tv_sec, tv_usec;
};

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

static long sys(long nr, long a, long b, long c)
{
	return sys6(nr, a, b, c, 0, 0, 0);
}

static unsigned int slen(const char *s)
{
	unsigned int n = 0;

	while (s[n])
		n++;
	return n;
}

static void out(const char *s, unsigned int n)
{
	sys(NR_write, 1, (long)s, n);
}

static void fail(const char *what)
{
	sys(NR_write, 2, (long)"ueventmon: ", 11);
	sys(NR_write, 2, (long)what, slen(what));
	sys(NR_write, 2, (long)"\n", 1);
	sys(NR_exit, 1, 0, 0);
}

static int starts(const char *s, const char *p)
{
	while (*p)
		if (*s++ != *p++)
			return 0;
	return 1;
}

static char buf[8192];

void ueventmon_main(long *sp)
{
	long argc = sp[0];
	char **argv = (char **)(sp + 1);
	struct sockaddr_nl addr = { AF_NETLINK, 0, 0, 1 };
	struct timeval tv = { 1, 0 };
	long fd, n, secs = 0, end;
	const char *a;
	long i;

	if (argc != 2)
		fail("usage: ueventmon SECONDS");
	for (a = argv[1]; *a; a++) {
		if (*a < '0' || *a > '9')
			fail("SECONDS is not a number");
		secs = secs * 10 + (*a - '0');
	}
	fd = sys(NR_socket, AF_NETLINK, SOCK_DGRAM, NETLINK_KOBJECT_UEVENT);
	if (fd < 0)
		fail("socket failed");
	if (sys(NR_bind, fd, (long)&addr, sizeof(addr)) < 0)
		fail("bind failed (root?)");
	sys6(NR_setsockopt, fd, SOL_SOCKET, SO_RCVTIMEO, (long)&tv, sizeof(tv), 0);
	end = sys(NR_time, 0, 0, 0) + secs;
	while (sys(NR_time, 0, 0, 0) < end) {
		n = sys6(NR_recv, fd, (long)buf, sizeof(buf) - 1, 0, 0, 0);
		if (n <= 0)
			continue;
		buf[n] = 0;
		/* the header "ACTION@DEVPATH", then NUL separated KEY=VALUE */
		out(buf, slen(buf));
		for (i = slen(buf) + 1; i < n; i += slen(buf + i) + 1) {
			if (starts(buf + i, "SUBSYSTEM=") || starts(buf + i, "DEVNAME=") ||
			    starts(buf + i, "DRIVER=") || starts(buf + i, "USB_STATE=") ||
			    starts(buf + i, "POWER_SUPPLY_NAME=")) {
				out(" ", 1);
				out(buf + i, slen(buf + i));
			}
		}
		out("\n", 1);
	}
	sys(NR_exit, 0, 0, 0);
}

/* The kernel enters with sp at argc, argv[]: hand it to C as is */
__attribute__((naked)) void _start(void)
{
	__asm__ volatile("mov r0, sp\n\tb ueventmon_main");
}
