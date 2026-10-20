// SPDX-License-Identifier: GPL-2.0-only
/*
 * regread: prints the 32-bit value at each physical address given, read
 * through /dev/mem, one "0xADDRESS 0xVALUE" line each. For TWRP on the
 * SM-T210, whose busybox devmem passes the mmap offset as a signed 32-bit
 * off_t and fails with EINVAL on every address at or above 0x80000000 (all the
 * SoC registers): mmap2 takes the offset in pages. "0xADDRESS=0xVALUE" writes
 * the value first and prints what reads back; "sleep=MS" waits. The arguments
 * run in order, each with its own mapping.
 *
 * usage: regread 0xADDRESS[=0xVALUE]|sleep=MS...
 *        (exit 1 on the first argument it cannot parse, map or read)
 *
 * No libc, raw ARM EABI system calls, like the stage inits:
 * clang --target=armv7a-linux-gnueabihf -marm -O2 -ffreestanding
 *       -fno-stack-protector -nostdlib -static -fuse-ld=lld -o regread regread.c
 */

#define NR_exit		1
#define NR_write	4
#define NR_open		5
#define NR_munmap	91
#define NR_nanosleep	162
#define NR_mmap2	192
#define O_RDWR		2
#define O_SYNC		04010000
#define PROT_RW		3
#define MAP_SHARED	1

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

static void out(const char *s)
{
	unsigned int n = 0;

	while (s[n])
		n++;
	sys(NR_write, 1, (long)s, n);
}

static void hex(char *buf, unsigned long v)
{
	static const char digits[] = "0123456789abcdef";
	int i;

	buf[0] = '0';
	buf[1] = 'x';
	for (i = 0; i < 8; i++)
		buf[2 + i] = digits[(v >> (28 - 4 * i)) & 0xf];
}

/* "0x" and 1 to 8 hex digits up to the end or '='; returns past them, or 0 */
static const char *parse_hex(const char *s, unsigned long *v)
{
	int n = 0;

	if (s[0] != '0' || s[1] != 'x')
		return 0;
	*v = 0;
	for (s += 2; *s && *s != '='; s++, n++) {
		if (n == 8)
			return 0;
		if (*s >= '0' && *s <= '9')
			*v = *v << 4 | (unsigned long)(*s - '0');
		else if (*s >= 'a' && *s <= 'f')
			*v = *v << 4 | (unsigned long)(*s - 'a' + 10);
		else
			return 0;
	}
	return n ? s : 0;
}

/* Decimal digits to the end; -1 when there are none or anything else */
static long parse_dec(const char *s)
{
	long v = 0;

	if (!*s)
		return -1;
	for (; *s; s++) {
		if (*s < '0' || *s > '9' || v > 100000)
			return -1;
		v = v * 10 + (*s - '0');
	}
	return v;
}

static void fail(const char *what, const char *arg)
{
	out("regread: ");
	out(what);
	out(arg);
	out("\n");
	sys(NR_exit, 1, 0, 0);
}

void regread_main(long *sp)
{
	long argc = sp[0];
	char **argv = (char **)(sp + 1);
	char line[] = "0x00000000 0x00000000\n";
	unsigned long addr, val, w;
	long mem, map, i, ms;
	long ts[2];
	const char *end;

	mem = sys(NR_open, (long)"/dev/mem", O_RDWR | O_SYNC, 0);
	if (mem < 0)
		fail("cannot open ", "/dev/mem");
	for (i = 1; i < argc; i++) {
		end = argv[i];
		if (end[0] == 's' && end[1] == 'l' && end[2] == 'e' && end[3] == 'e' &&
		    end[4] == 'p' && end[5] == '=') {
			ms = parse_dec(end + 6);
			if (ms < 0)
				fail("not sleep=MS: ", argv[i]);
			ts[0] = ms / 1000;
			ts[1] = (ms % 1000) * 1000000;
			sys(NR_nanosleep, (long)ts, 0, 0);
			continue;
		}
		end = parse_hex(argv[i], &addr);
		if (!end || (addr & 3) || (*end == '=' && !parse_hex(end + 1, &w)) ||
		    (*end == '=' && *parse_hex(end + 1, &w)))
			fail("not an aligned 0xADDRESS[=0xVALUE]: ", argv[i]);
		map = sys6(NR_mmap2, 0, 4096, PROT_RW, MAP_SHARED, mem, (long)(addr >> 12));
		if (map < 0 && map > -4096L)
			fail("mmap2 failed: ", argv[i]);
		if (*end == '=')
			*(volatile unsigned long *)(map + (long)(addr & 0xfff)) = w;
		val = *(volatile unsigned long *)(map + (long)(addr & 0xfff));
		sys(NR_munmap, map, 4096, 0);
		hex(line, addr);
		hex(line + 11, val);
		out(line);
	}
	sys(NR_exit, 0, 0, 0);
}

/* The kernel enters with sp at argc, argv[]: hand it to C as is */
__attribute__((naked)) void _start(void)
{
	__asm__ volatile("mov r0, sp\n\tb regread_main");
}
